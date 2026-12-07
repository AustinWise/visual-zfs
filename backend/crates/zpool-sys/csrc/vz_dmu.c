#define _GNU_SOURCE
#include "vz_internal.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <sys/zfs_context.h>
#include <sys/spa.h>
#include <sys/spa_impl.h>
#include <sys/dmu.h>
#include <sys/dmu_objset.h>
#include <sys/dbuf.h>
#include <sys/dnode.h>
#include <sys/dsl_pool.h>
#include <sys/dsl_dir.h>
#include <sys/dsl_dataset.h>
#include <sys/zap.h>
#include <sys/zap_impl.h>
#include <sys/sa.h>
#include <sys/sa_impl.h>
#include <sys/bpobj.h>
#include <sys/dsl_crypt.h>
#include <sys/zfs_znode.h>
#include <sys/zfs_fuid.h>
#include <sys/zfs_sa.h>
#include <sys/zio_checksum.h>
#include <sys/zio_compress.h>

static const char *const VZ_OS_TAG = "vz_objset";

int
vz_open_objset(spa_t *spa, uint64_t objset_id, vz_os_handle_t *out,
    char *err_buf, size_t err_buf_len)
{
    memset(out, 0, sizeof (*out));
    dsl_pool_t *dp = spa_get_dsl(spa);
    if (dp == NULL || dp->dp_meta_objset == NULL) {
        vz_set_err(err_buf, err_buf_len, "pool DSL state is unavailable");
        return (EIO);
    }

    if (objset_id == DMU_META_OBJSET) {
        out->os = dp->dp_meta_objset;
        out->ds = NULL;
        out->mode = VZ_OS_MOS;
        return (0);
    }

    dsl_pool_config_enter(dp, FTAG);

    /*
     * Guard against internal $ORIGIN datasets: dmu_objset_open_impl()
     * explicitly asserts VERIFY3P(ds->ds_dir, !=, dp->dp_origin_snap->ds_dir).
     */
    if (dp->dp_origin_snap != NULL) {
        dsl_dir_t *origin_dir = dp->dp_origin_snap->ds_dir;
        if (objset_id == dp->dp_origin_snap->ds_object ||
            (origin_dir != NULL &&
             objset_id == dsl_dir_phys(origin_dir)->dd_head_dataset_obj)) {
            dsl_pool_config_exit(dp, FTAG);
            vz_set_err(err_buf, err_buf_len,
                "dataset %" PRIu64 " belongs to internal $ORIGIN and has no objset",
                objset_id);
            return (EINVAL);
        }
    }

    int err = dmu_objset_own_obj(dp, objset_id, DMU_OST_ANY,
        B_TRUE, B_FALSE, VZ_OS_TAG, &out->os);
    if (err == 0) {
        out->ds = dmu_objset_ds(out->os);
        out->mode = VZ_OS_OWNED;
        dsl_pool_config_exit(dp, FTAG);
        return (0);
    }

    /*
     * Fallback for redacted or inconsistent datasets where dmu_objset_own_obj
     * may return EACCES/EBUSY: hold the dataset directly just like zdb.c.
     */
    dsl_dataset_t *ds = NULL;
    int hold_err = dsl_dataset_hold_obj_flags(dp, objset_id,
        DS_HOLD_FLAG_NONE, VZ_OS_TAG, &ds);
    if (hold_err == 0) {
        if (dp->dp_origin_snap != NULL &&
            ds->ds_dir == dp->dp_origin_snap->ds_dir) {
            dsl_dataset_rele_flags(ds, DS_HOLD_FLAG_NONE, VZ_OS_TAG);
            dsl_pool_config_exit(dp, FTAG);
            vz_set_err(err_buf, err_buf_len,
                "dataset %" PRIu64 " belongs to internal $ORIGIN and has no objset",
                objset_id);
            return (EINVAL);
        }
        objset_t *os = NULL;
        int os_err = dmu_objset_from_ds(ds, &os);
        if (os_err == 0) {
            dsl_dataset_long_hold(ds, VZ_OS_TAG);
            dsl_pool_config_exit(dp, FTAG);
            out->os = os;
            out->ds = ds;
            out->mode = VZ_OS_HELD;
            return (0);
        }
        dsl_dataset_rele_flags(ds, DS_HOLD_FLAG_NONE, VZ_OS_TAG);
        err = os_err;
    } else {
        err = hold_err;
    }
    dsl_pool_config_exit(dp, FTAG);

    vz_set_err(err_buf, err_buf_len,
        "failed to open objset %" PRIu64 ": %s (%d)",
        objset_id, strerror(err), err);
    return (err);
}

void
vz_close_objset(vz_os_handle_t *h)
{
    if (h == NULL || h->os == NULL)
        return;

    if (h->mode == VZ_OS_OWNED) {
        dmu_objset_disown(h->os, B_FALSE, VZ_OS_TAG);
    } else if (h->mode == VZ_OS_HELD && h->ds != NULL) {
        dsl_dataset_long_rele(h->ds, VZ_OS_TAG);
        dsl_dataset_rele_flags(h->ds, DS_HOLD_FLAG_NONE, VZ_OS_TAG);
    }

    h->os = NULL;
    h->ds = NULL;
}

static boolean_t
vz_str_contains_ci(const char *haystack, const char *needle)
{
    if (needle == NULL || needle[0] == '\0')
        return (B_TRUE);
    if (haystack == NULL)
        return (B_FALSE);

    size_t nlen = strlen(needle);
    for (const char *h = haystack; *h != '\0'; h++) {
        size_t i = 0;
        while (i < nlen && h[i] != '\0' &&
            tolower((unsigned char)h[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen)
            return (B_TRUE);
    }
    return (B_FALSE);
}

static void
vz_write_objset_summary_json(FILE *fp, spa_t *spa, objset_t *os,
    uint64_t objset_id)
{
    dsl_pool_t *dp = spa_get_dsl(spa);
    dmu_objset_stats_t dds;
    memset(&dds, 0, sizeof (dds));

    dsl_pool_config_enter(dp, FTAG);
    dmu_objset_fast_stat(os, &dds);
    dsl_pool_config_exit(dp, FTAG);

    char osname[ZFS_MAX_DATASET_NAME_LEN];
    osname[0] = '\0';
    dmu_objset_name(os, osname);

    uint64_t refdbytes = 0;
    uint64_t usedobjs = BP_GET_FILL(os->os_rootbp);
    uint64_t cr_txg = dds.dds_creation_txg;
    boolean_t is_mos = (objset_id == DMU_META_OBJSET || dds.dds_type == DMU_OST_META);
    boolean_t is_snap = dmu_objset_is_snapshot(os) ? B_TRUE : B_FALSE;
    uint64_t dir_obj = 0;

    if (is_mos) {
        cr_txg = TXG_INITIAL;
        if (dp->dp_mos_dir != NULL) {
            refdbytes = dsl_dir_phys(dp->dp_mos_dir)->dd_used_bytes;
        }
    } else {
        uint64_t scratch = 0;
        dmu_objset_space(os, &refdbytes, &scratch, &usedobjs, &scratch);
        dsl_dataset_t *ds = dmu_objset_ds(os);
        if (ds != NULL) {
            dir_obj = dsl_dataset_phys(ds)->ds_dir_obj;
        }
    }

    uint64_t root_znode_obj = 0;
    boolean_t has_root_znode = B_FALSE;
    if (dds.dds_type == DMU_OST_ZFS && !os->os_encrypted) {
        if (zap_lookup(os, MASTER_NODE_OBJ, ZFS_ROOT_OBJ, 8, 1,
            &root_znode_obj) == 0) {
            has_root_znode = B_TRUE;
        }
    }

    fprintf(fp, "{\"id\":\"%" PRIu64 "\",\"name\":", objset_id);
    vz_json_write_escaped_str(fp, osname[0] != '\0' ? osname : (is_mos ? "mos" : ""));
    fputs(",\"objset_type\":", fp);
    vz_json_write_escaped_str(fp, vz_ost_name(dds.dds_type));
    fprintf(fp,
        ",\"is_mos\":%s,\"is_snapshot\":%s,\"inconsistent\":%s,\"encrypted\":%s,"
        "\"creation_txg\":\"%" PRIu64 "\",\"referenced_bytes\":\"%" PRIu64 "\","
        "\"used_objects\":\"%" PRIu64 "\",\"dir_obj\":",
        is_mos ? "true" : "false",
        is_snap ? "true" : "false",
        dds.dds_inconsistent ? "true" : "false",
        os->os_encrypted ? "true" : "false",
        cr_txg,
        refdbytes,
        usedobjs);

    if (!is_mos && dir_obj != 0)
        fprintf(fp, "\"%" PRIu64 "\"", dir_obj);
    else
        fputs("null", fp);

    fputs(",\"root_znode_obj\":", fp);
    if (has_root_znode)
        fprintf(fp, "\"%" PRIu64 "\"", root_znode_obj);
    else
        fputs("null", fp);

    if (is_mos) {
        fprintf(fp,
            ",\"mos_root_dir_obj\":\"%" PRIu64 "\","
            "\"mos_dir_obj\":\"%" PRIu64 "\","
            "\"free_dir_obj\":\"%" PRIu64 "\","
            "\"origin_snap_obj\":\"%" PRIu64 "\"",
            dp->dp_root_dir_obj,
            dp->dp_mos_dir != NULL ? dp->dp_mos_dir->dd_object : (uint64_t)0,
            dp->dp_free_dir != NULL ? dp->dp_free_dir->dd_object : (uint64_t)0,
            dp->dp_origin_snap != NULL ? dp->dp_origin_snap->ds_object : (uint64_t)0);
    } else {
        fputs(",\"mos_root_dir_obj\":null,\"mos_dir_obj\":null,"
            "\"free_dir_obj\":null,\"origin_snap_obj\":null", fp);
    }

    fputs(",\"rootbp\":", fp);
    vz_blkptr_t bp;
    vz_decode_blkptr(os->os_rootbp, &bp);
    vz_blkptr_write_json(fp, &bp);
    fputc('}', fp);
}

static void
vz_format_display_obj_id(uint64_t obj_id, char *buf, size_t len,
    boolean_t *is_special)
{
    if (obj_id == DMU_META_DNODE_OBJECT) {
        (void) snprintf(buf, len, "0");
        *is_special = B_TRUE;
    } else if (obj_id == DMU_USERUSED_OBJECT) {
        (void) snprintf(buf, len, "-1");
        *is_special = B_TRUE;
    } else if (obj_id == DMU_GROUPUSED_OBJECT) {
        (void) snprintf(buf, len, "-2");
        *is_special = B_TRUE;
    } else if (obj_id == DMU_PROJECTUSED_OBJECT) {
        (void) snprintf(buf, len, "-3");
        *is_special = B_TRUE;
    } else {
        (void) snprintf(buf, len, "%" PRIu64, obj_id);
        *is_special = B_FALSE;
    }
}

boolean_t
vz_special_object_exists(objset_t *os, uint64_t obj_id)
{
    if (obj_id == DMU_META_DNODE_OBJECT) {
        return (!BP_IS_HOLE(os->os_rootbp) && DMU_META_DNODE(os) != NULL);
    }
    if (obj_id == DMU_USERUSED_OBJECT) {
        return (DMU_USERUSED_DNODE(os) != NULL &&
            DMU_USERUSED_DNODE(os)->dn_type != DMU_OT_NONE);
    }
    if (obj_id == DMU_GROUPUSED_OBJECT) {
        return (DMU_GROUPUSED_DNODE(os) != NULL &&
            DMU_GROUPUSED_DNODE(os)->dn_type != DMU_OT_NONE);
    }
    if (obj_id == DMU_PROJECTUSED_OBJECT) {
        return (DMU_PROJECTUSED_DNODE(os) != NULL &&
            DMU_PROJECTUSED_DNODE(os)->dn_type != DMU_OT_NONE);
    }
    return (B_FALSE);
}

static boolean_t
vz_is_origin_dir_obj(spa_t *spa, uint64_t dir_obj)
{
    dsl_pool_t *dp = spa_get_dsl(spa);
    if (dp == NULL || dp->dp_origin_snap == NULL ||
        dp->dp_origin_snap->ds_dir == NULL) {
        return (B_FALSE);
    }
    return (dir_obj == dp->dp_origin_snap->ds_dir->dd_object);
}

static void
vz_write_dsl_dir_bonus_json(FILE *fp, spa_t *spa, uint64_t dir_obj,
    const void *bonus, size_t bsize)
{
    if (bonus == NULL || bsize < sizeof (dsl_dir_phys_t)) {
        fputs("null", fp);
        return;
    }
    const dsl_dir_phys_t *dd = (const dsl_dir_phys_t *)bonus;
    boolean_t head_has_objset = (dd->dd_head_dataset_obj != 0 &&
        !vz_is_origin_dir_obj(spa, dir_obj));
    fprintf(fp,
        "{"
            "\"creation_time\":\"%" PRIu64 "\","
            "\"head_dataset_obj\":\"%" PRIu64 "\","
            "\"head_has_objset\":%s,"
            "\"parent_dir_obj\":\"%" PRIu64 "\","
            "\"origin_obj\":\"%" PRIu64 "\","
            "\"child_dir_zapobj\":\"%" PRIu64 "\","
            "\"used_bytes\":\"%" PRIu64 "\","
            "\"compressed_bytes\":\"%" PRIu64 "\","
            "\"uncompressed_bytes\":\"%" PRIu64 "\","
            "\"quota\":\"%" PRIu64 "\","
            "\"reserved\":\"%" PRIu64 "\","
            "\"props_zapobj\":\"%" PRIu64 "\","
            "\"deleg_zapobj\":\"%" PRIu64 "\","
            "\"flags\":\"%" PRIu64 "\","
            "\"clones_obj\":\"%" PRIu64 "\","
            "\"used_breakdown\":{"
                "\"head\":\"%" PRIu64 "\","
                "\"snap\":\"%" PRIu64 "\","
                "\"child\":\"%" PRIu64 "\","
                "\"child_rsrv\":\"%" PRIu64 "\","
                "\"refrsrv\":\"%" PRIu64 "\""
            "}"
        "}",
        dd->dd_creation_time,
        dd->dd_head_dataset_obj,
        head_has_objset ? "true" : "false",
        dd->dd_parent_obj,
        dd->dd_origin_obj,
        dd->dd_child_dir_zapobj,
        dd->dd_used_bytes,
        dd->dd_compressed_bytes,
        dd->dd_uncompressed_bytes,
        dd->dd_quota,
        dd->dd_reserved,
        dd->dd_props_zapobj,
        dd->dd_deleg_zapobj,
        dd->dd_flags,
        dd->dd_clones,
        dd->dd_used_breakdown[DD_USED_HEAD],
        dd->dd_used_breakdown[DD_USED_SNAP],
        dd->dd_used_breakdown[DD_USED_CHILD],
        dd->dd_used_breakdown[DD_USED_CHILD_RSRV],
        dd->dd_used_breakdown[DD_USED_REFRSRV]);
}

static void
vz_write_dsl_dataset_bonus_json(FILE *fp, spa_t *spa, const void *bonus, size_t bsize)
{
    if (bonus == NULL || bsize < sizeof (dsl_dataset_phys_t)) {
        fputs("null", fp);
        return;
    }
    const dsl_dataset_phys_t *ds = (const dsl_dataset_phys_t *)bonus;
    boolean_t has_objset = (!vz_is_origin_dir_obj(spa, ds->ds_dir_obj) &&
        !BP_IS_HOLE(&ds->ds_bp));
    fprintf(fp,
        "{"
            "\"has_objset\":%s,"
            "\"dir_obj\":\"%" PRIu64 "\","
            "\"prev_snap_obj\":\"%" PRIu64 "\","
            "\"prev_snap_txg\":\"%" PRIu64 "\","
            "\"next_snap_obj\":\"%" PRIu64 "\","
            "\"snapnames_zapobj\":\"%" PRIu64 "\","
            "\"num_children\":\"%" PRIu64 "\","
            "\"userrefs_obj\":\"%" PRIu64 "\","
            "\"creation_time\":\"%" PRIu64 "\","
            "\"creation_txg\":\"%" PRIu64 "\","
            "\"deadlist_obj\":\"%" PRIu64 "\","
            "\"referenced_bytes\":\"%" PRIu64 "\","
            "\"compressed_bytes\":\"%" PRIu64 "\","
            "\"uncompressed_bytes\":\"%" PRIu64 "\","
            "\"unique_bytes\":\"%" PRIu64 "\","
            "\"fsid_guid\":\"%" PRIu64 "\","
            "\"guid\":\"%" PRIu64 "\","
            "\"guid_hex\":\"0x%016" PRIx64 "\","
            "\"flags\":\"%" PRIu64 "\","
            "\"next_clones_obj\":\"%" PRIu64 "\","
            "\"props_obj\":\"%" PRIu64 "\","
            "\"bp\":",
        has_objset ? "true" : "false",
        ds->ds_dir_obj,
        ds->ds_prev_snap_obj,
        ds->ds_prev_snap_txg,
        ds->ds_next_snap_obj,
        ds->ds_snapnames_zapobj,
        ds->ds_num_children,
        ds->ds_userrefs_obj,
        ds->ds_creation_time,
        ds->ds_creation_txg,
        ds->ds_deadlist_obj,
        ds->ds_referenced_bytes,
        ds->ds_compressed_bytes,
        ds->ds_uncompressed_bytes,
        ds->ds_unique_bytes,
        ds->ds_fsid_guid,
        ds->ds_guid,
        ds->ds_guid,
        ds->ds_flags,
        ds->ds_next_clones_obj,
        ds->ds_props_obj);

    vz_blkptr_t bp;
    vz_decode_blkptr(&ds->ds_bp, &bp);
    vz_blkptr_write_json(fp, &bp);
    fputc('}', fp);
}

static const char *
vz_dirent_type_name(uint64_t dtype)
{
    switch (dtype) {
    case 0:  return ("Not Specified");
    case 1:  return ("FIFO");
    case 2:  return ("Character Device");
    case 4:  return ("Directory");
    case 6:  return ("Block Device");
    case 8:  return ("Regular File");
    case 10: return ("Symbolic Link");
    case 12: return ("Socket");
    case 13: return ("Door");
    case 14: return ("Event Port");
    default: return ("Unknown");
    }
}

static void
vz_write_zap_stats_json(FILE *fp, objset_t *os, uint64_t obj_id,
    uint64_t *out_num_entries)
{
    if (out_num_entries != NULL)
        *out_num_entries = 0;

    zap_stats_t zs;
    memset(&zs, 0, sizeof (zs));
    if (zap_get_stats(os, obj_id, &zs) != 0) {
        fputs("null", fp);
        return;
    }

    if (out_num_entries != NULL)
        *out_num_entries = zs.zs_num_entries;

    boolean_t is_microzap = (zs.zs_ptrtbl_len == 0) ? B_TRUE : B_FALSE;
    fprintf(fp,
        "{"
            "\"is_microzap\":%s,"
            "\"block_size\":\"%" PRIu64 "\","
            "\"num_entries\":\"%" PRIu64 "\","
            "\"num_leafs\":\"%" PRIu64 "\","
            "\"num_blocks\":\"%" PRIu64 "\","
            "\"ptrtbl_len\":\"%" PRIu64 "\","
            "\"ptrtbl_zt_blk\":\"%" PRIu64 "\","
            "\"ptrtbl_zt_numblks\":\"%" PRIu64 "\","
            "\"ptrtbl_zt_shift\":\"%" PRIu64 "\","
            "\"block_type\":\"0x%" PRIx64 "\","
            "\"magic\":\"0x%" PRIx64 "\","
            "\"salt\":\"0x%" PRIx64 "\""
        "}",
        is_microzap ? "true" : "false",
        zs.zs_blocksize,
        zs.zs_num_entries,
        zs.zs_num_leafs,
        zs.zs_num_blocks,
        zs.zs_ptrtbl_len,
        zs.zs_ptrtbl_zt_blk,
        zs.zs_ptrtbl_zt_numblks,
        zs.zs_ptrtbl_zt_shift,
        zs.zs_block_type,
        zs.zs_magic,
        zs.zs_salt);
}

static boolean_t
vz_is_binary_zap_key(const char *name)
{
    if (name == NULL)
        return (B_FALSE);
    return (strcmp(name, DSL_CRYPTO_KEY_MASTER_KEY) == 0 ||
        strcmp(name, DSL_CRYPTO_KEY_HMAC_KEY) == 0 ||
        strcmp(name, DSL_CRYPTO_KEY_IV) == 0 ||
        strcmp(name, DSL_CRYPTO_KEY_MAC) == 0 ||
        strcmp(name, DMU_POOL_CHECKSUM_SALT) == 0);
}

static boolean_t
vz_is_printable_cstr(const uint8_t *buf, size_t len)
{
    if (len == 0)
        return (B_TRUE);
    /* Allow optional trailing NUL bytes; interior bytes must be printable ASCII or whitespace. */
    size_t end = len;
    while (end > 0 && buf[end - 1] == '\0')
        end--;
    for (size_t i = 0; i < end; i++) {
        uint8_t c = buf[i];
        if (c == '\0')
            return (B_FALSE);
        if (c < 0x20 && c != '\t' && c != '\n' && c != '\r')
            return (B_FALSE);
        if (c == 0x7f)
            return (B_FALSE);
    }
    return (B_TRUE);
}

static const char *
vz_sa_bswap_name(sa_bswap_type_t bswap)
{
    switch (bswap) {
    case SA_UINT64_ARRAY: return ("UINT64_ARRAY");
    case SA_UINT32_ARRAY: return ("UINT32_ARRAY");
    case SA_UINT16_ARRAY: return ("UINT16_ARRAY");
    case SA_UINT8_ARRAY:  return ("UINT8_ARRAY");
    case SA_ACL:          return ("ACL");
    default:              return ("UNKNOWN");
    }
}

static const char *
vz_mode_file_type(uint64_t mode)
{
    switch (mode & S_IFMT) {
    case S_IFREG:  return ("Regular File");
    case S_IFDIR:  return ("Directory");
    case S_IFLNK:  return ("Symbolic Link");
    case S_IFIFO:  return ("FIFO");
    case S_IFCHR:  return ("Character Device");
    case S_IFBLK:  return ("Block Device");
    case S_IFSOCK: return ("Socket");
    default:       return ("Unknown");
    }
}

static void
vz_format_posix_mode(uint64_t mode, char *out, size_t out_len)
{
    char buf[11];
    switch (mode & S_IFMT) {
    case S_IFDIR:  buf[0] = 'd'; break;
    case S_IFLNK:  buf[0] = 'l'; break;
    case S_IFCHR:  buf[0] = 'c'; break;
    case S_IFBLK:  buf[0] = 'b'; break;
    case S_IFIFO:  buf[0] = 'p'; break;
    case S_IFSOCK: buf[0] = 's'; break;
    case S_IFREG:  buf[0] = '-'; break;
    default:       buf[0] = '?'; break;
    }
    buf[1] = (mode & 0400) ? 'r' : '-';
    buf[2] = (mode & 0200) ? 'w' : '-';
    if (mode & S_ISUID)
        buf[3] = (mode & 0100) ? 's' : 'S';
    else
        buf[3] = (mode & 0100) ? 'x' : '-';

    buf[4] = (mode & 0040) ? 'r' : '-';
    buf[5] = (mode & 0020) ? 'w' : '-';
    if (mode & S_ISGID)
        buf[6] = (mode & 0010) ? 's' : 'S';
    else
        buf[6] = (mode & 0010) ? 'x' : '-';

    buf[7] = (mode & 0004) ? 'r' : '-';
    buf[8] = (mode & 0002) ? 'w' : '-';
    if (mode & S_ISVTX)
        buf[9] = (mode & 0001) ? 't' : 'T';
    else
        buf[9] = (mode & 0001) ? 'x' : '-';
    buf[10] = '\0';

    (void) snprintf(out, out_len, "%s", buf);
}

static void
vz_write_zpl_pflag_names_json(FILE *fp, uint64_t pflags)
{
    static const struct {
        uint64_t bit;
        const char *name;
    } flags[] = {
        { ZFS_XATTR,           "ZFS_XATTR" },
        { ZFS_INHERIT_ACE,     "ZFS_INHERIT_ACE" },
        { ZFS_ACL_TRIVIAL,     "ZFS_ACL_TRIVIAL" },
        { ZFS_ACL_OBJ_ACE,     "ZFS_ACL_OBJ_ACE" },
        { ZFS_ACL_PROTECTED,   "ZFS_ACL_PROTECTED" },
        { ZFS_ACL_DEFAULTED,   "ZFS_ACL_DEFAULTED" },
        { ZFS_ACL_AUTO_INHERIT,"ZFS_ACL_AUTO_INHERIT" },
        { ZFS_BONUS_SCANSTAMP, "ZFS_BONUS_SCANSTAMP" },
        { ZFS_NO_EXECS_DENIED, "ZFS_NO_EXECS_DENIED" },
        { ZFS_READONLY,        "ZFS_READONLY" },
        { ZFS_HIDDEN,          "ZFS_HIDDEN" },
        { ZFS_SYSTEM,          "ZFS_SYSTEM" },
        { ZFS_ARCHIVE,         "ZFS_ARCHIVE" },
        { ZFS_IMMUTABLE,       "ZFS_IMMUTABLE" },
        { ZFS_NOUNLINK,        "ZFS_NOUNLINK" },
        { ZFS_APPENDONLY,      "ZFS_APPENDONLY" },
        { ZFS_NODUMP,          "ZFS_NODUMP" },
        { ZFS_OPAQUE,          "ZFS_OPAQUE" },
        { ZFS_AV_QUARANTINED,  "ZFS_AV_QUARANTINED" },
        { ZFS_AV_MODIFIED,     "ZFS_AV_MODIFIED" },
        { ZFS_REPARSE,         "ZFS_REPARSE" },
        { ZFS_OFFLINE,         "ZFS_OFFLINE" },
        { ZFS_SPARSE,          "ZFS_SPARSE" },
        { ZFS_PROJINHERIT,     "ZFS_PROJINHERIT" },
        { ZFS_PROJID,          "ZFS_PROJID" },
    };

    fputc('[', fp);
    boolean_t first = B_TRUE;
    for (size_t i = 0; i < sizeof (flags) / sizeof (flags[0]); i++) {
        if ((pflags & flags[i].bit) != 0) {
            if (!first)
                fputc(',', fp);
            first = B_FALSE;
            vz_json_write_escaped_str(fp, flags[i].name);
        }
    }
    fputc(']', fp);
}

static void
vz_write_sa_timestamp_json(FILE *fp, boolean_t present, const uint64_t ts[2])
{
    if (!present) {
        fputs("null", fp);
        return;
    }
    fprintf(fp, "{\"sec\":\"%" PRIu64 "\",\"nsec\":\"%" PRIu64 "\"}",
        ts[0], ts[1]);
}

static int
vz_ensure_sa_setup(objset_t *os, sa_attr_type_t **out_table)
{
    *out_table = NULL;
    if (dmu_objset_type(os) != DMU_OST_ZFS || os->os_encrypted)
        return (ENOTSUP);

    if (os->os_sa != NULL) {
        return (sa_setup(os, 0, zfs_attr_table, ZPL_END, out_table));
    }

    uint64_t version = 0;
    uint64_t sa_attrs = 0;
    (void) zap_lookup(os, MASTER_NODE_OBJ, ZPL_VERSION_STR, 8, 1, &version);
    if (version >= ZPL_VERSION_SA) {
        int err = zap_lookup(os, MASTER_NODE_OBJ, ZFS_SA_ATTRS, 8, 1, &sa_attrs);
        if (err != 0 && err != ENOENT)
            return (err);
    }

    return (sa_setup(os, sa_attrs, zfs_attr_table, ZPL_END, out_table));
}

static void
vz_format_sa_attr_summary(const char *attr_name, sa_bswap_type_t bswap,
    const uint8_t *data, uint16_t len, char *out, size_t out_len)
{
    if (len == 0 || data == NULL) {
        (void) snprintf(out, out_len, "(empty)");
        return;
    }

    if (attr_name != NULL && strcmp(attr_name, "ZPL_MODE") == 0 && len == 8) {
        uint64_t mode = 0;
        memcpy(&mode, data, sizeof (mode));
        char perm[16];
        vz_format_posix_mode(mode, perm, sizeof (perm));
        (void) snprintf(out, out_len, "%s (0%llo)", perm, (unsigned long long)mode);
        return;
    }

    if (attr_name != NULL && strcmp(attr_name, "ZPL_FLAGS") == 0 && len == 8) {
        uint64_t pflags = 0;
        memcpy(&pflags, data, sizeof (pflags));
        (void) snprintf(out, out_len, "0x%" PRIx64, pflags);
        return;
    }

    if (attr_name != NULL && strcmp(attr_name, "ZPL_RDEV") == 0 && len == 8) {
        uint64_t rdev = 0;
        memcpy(&rdev, data, sizeof (rdev));
        (void) snprintf(out, out_len, "0x%016" PRIx64, rdev);
        return;
    }

    if (attr_name != NULL &&
        (strcmp(attr_name, "ZPL_ATIME") == 0 ||
         strcmp(attr_name, "ZPL_MTIME") == 0 ||
         strcmp(attr_name, "ZPL_CTIME") == 0 ||
         strcmp(attr_name, "ZPL_CRTIME") == 0) &&
        len == 16) {
        uint64_t ts[2];
        memcpy(ts, data, sizeof (ts));
        (void) snprintf(out, out_len, "%" PRIu64 ".%09" PRIu64 " s", ts[0], ts[1]);
        return;
    }

    if (attr_name != NULL && strcmp(attr_name, "ZPL_SYMLINK") == 0) {
        size_t copy_len = len < out_len - 1 ? len : out_len - 1;
        if (vz_is_printable_cstr(data, len)) {
            memcpy(out, data, copy_len);
            out[copy_len] = '\0';
            return;
        }
    }

    if (attr_name != NULL && strcmp(attr_name, "ZPL_DXATTR") == 0) {
        (void) snprintf(out, out_len, "packed nvlist (%u B)", (unsigned)len);
        return;
    }

    if (bswap == SA_UINT64_ARRAY && (len % 8) == 0) {
        size_t count = len / 8;
        if (count == 1) {
            uint64_t v = 0;
            memcpy(&v, data, sizeof (v));
            (void) snprintf(out, out_len, "%" PRIu64, v);
            return;
        }
        size_t pos = 0;
        pos += (size_t)snprintf(out + pos, out_len - pos, "[");
        size_t show = count > 6 ? 6 : count;
        for (size_t i = 0; i < show && pos + 2 < out_len; i++) {
            uint64_t v = 0;
            memcpy(&v, data + i * 8, sizeof (v));
            pos += (size_t)snprintf(out + pos, out_len - pos,
                "%s%" PRIu64, i > 0 ? ", " : "", v);
        }
        if (count > show && pos + 4 < out_len)
            pos += (size_t)snprintf(out + pos, out_len - pos, ", ...");
        if (pos + 2 <= out_len)
            (void) snprintf(out + pos, out_len - pos, "]");
        return;
    }

    if (bswap == SA_UINT32_ARRAY && (len % 4) == 0) {
        size_t count = len / 4;
        if (count == 1) {
            uint32_t v = 0;
            memcpy(&v, data, sizeof (v));
            (void) snprintf(out, out_len, "%" PRIu32, v);
            return;
        }
        size_t pos = 0;
        pos += (size_t)snprintf(out + pos, out_len - pos, "[");
        size_t show = count > 8 ? 8 : count;
        for (size_t i = 0; i < show && pos + 2 < out_len; i++) {
            uint32_t v = 0;
            memcpy(&v, data + i * 4, sizeof (v));
            pos += (size_t)snprintf(out + pos, out_len - pos,
                "%s%" PRIu32, i > 0 ? ", " : "", v);
        }
        if (count > show && pos + 4 < out_len)
            pos += (size_t)snprintf(out + pos, out_len - pos, ", ...");
        if (pos + 2 <= out_len)
            (void) snprintf(out + pos, out_len - pos, "]");
        return;
    }

    if (bswap == SA_UINT16_ARRAY && (len % 2) == 0) {
        size_t count = len / 2;
        if (count == 1) {
            uint16_t v = 0;
            memcpy(&v, data, sizeof (v));
            (void) snprintf(out, out_len, "%u", (unsigned)v);
            return;
        }
        size_t pos = 0;
        pos += (size_t)snprintf(out + pos, out_len - pos, "[");
        size_t show = count > 8 ? 8 : count;
        for (size_t i = 0; i < show && pos + 2 < out_len; i++) {
            uint16_t v = 0;
            memcpy(&v, data + i * 2, sizeof (v));
            pos += (size_t)snprintf(out + pos, out_len - pos,
                "%s%u", i > 0 ? ", " : "", (unsigned)v);
        }
        if (count > show && pos + 4 < out_len)
            pos += (size_t)snprintf(out + pos, out_len - pos, ", ...");
        if (pos + 2 <= out_len)
            (void) snprintf(out + pos, out_len - pos, "]");
        return;
    }

    if (bswap == SA_ACL) {
        (void) snprintf(out, out_len, "%u B (ZFS ACEs)", (unsigned)len);
        return;
    }

    if (len <= 128 && vz_is_printable_cstr(data, len)) {
        size_t trim = len;
        while (trim > 0 && data[trim - 1] == '\0')
            trim--;
        if (trim > 0) {
            size_t copy_len = trim < out_len - 1 ? trim : out_len - 1;
            memcpy(out, data, copy_len);
            out[copy_len] = '\0';
            return;
        }
    }

    (void) snprintf(out, out_len, "%u bytes", (unsigned)len);
}

static void
vz_write_sa_layout_attrs_json(FILE *fp, sa_os_t *sa, sa_idx_tab_t *idx_tab,
    const sa_hdr_phys_t *hdr, size_t buf_size, const char *location,
    boolean_t *first_entry)
{
    if (sa == NULL || idx_tab == NULL || idx_tab->sa_layout == NULL || hdr == NULL)
        return;

    sa_lot_t *lot = idx_tab->sa_layout;
    for (uint32_t i = 0; i < lot->lot_attr_count; i++) {
        sa_attr_type_t attr = lot->lot_attrs[i];
        if ((int)attr >= sa->sa_num_attrs)
            continue;

        uint32_t toc = idx_tab->sa_idx_tab[attr];
        if (!TOC_ATTR_PRESENT(toc))
            continue;

        uint32_t offset = TOC_OFF(toc);
        uint16_t reg_len = SA_REGISTERED_LEN(sa, attr);
        boolean_t is_var = (reg_len == 0) ? B_TRUE : B_FALSE;
        uint16_t attr_len = SA_ATTR_LEN(sa, idx_tab, attr, hdr);
        sa_bswap_type_t bswap = sa->sa_attr_table[attr].sa_byteswap;
        const char *name = sa->sa_attr_table[attr].sa_name;
        char fallback_name[32];
        if (name == NULL) {
            (void) snprintf(fallback_name, sizeof (fallback_name),
                "ATTR_%u", (unsigned)attr);
            name = fallback_name;
        }

        const uint8_t *data = NULL;
        uint16_t safe_len = 0;
        if ((size_t)offset <= buf_size) {
            size_t avail = buf_size - (size_t)offset;
            safe_len = (uint16_t)(attr_len <= avail ? attr_len : avail);
            data = (const uint8_t *)hdr + offset;
        }

        char summary[256];
        vz_format_sa_attr_summary(name, bswap, data, safe_len,
            summary, sizeof (summary));

        size_t hex_len = safe_len > 256 ? 256 : safe_len;
        boolean_t raw_truncated = (safe_len > hex_len) ? B_TRUE : B_FALSE;

        if (!(*first_entry))
            fputc(',', fp);
        *first_entry = B_FALSE;

        fprintf(fp, "{\"attr_num\":%u,\"name\":", (unsigned)attr);
        vz_json_write_escaped_str(fp, name);
        fputs(",\"location\":", fp);
        vz_json_write_escaped_str(fp, location);
        fprintf(fp,
            ",\"offset\":%u,\"length\":%u,\"is_variable\":%s,\"byteswap\":",
            offset,
            (unsigned)attr_len,
            is_var ? "true" : "false");
        vz_json_write_escaped_str(fp, vz_sa_bswap_name(bswap));
        fputs(",\"value_summary\":", fp);
        vz_json_write_escaped_str(fp, summary);
        fputs(",\"raw_hex\":", fp);
        vz_json_write_hex_str(fp, data, hex_len);
        fprintf(fp, ",\"raw_truncated\":%s}", raw_truncated ? "true" : "false");
    }
}

static void
vz_write_sa_bonus_json(FILE *fp, objset_t *os, uint64_t obj_id,
    const void *bonus, size_t bsize)
{
    if (os == NULL || bonus == NULL || bsize < sizeof (sa_hdr_phys_t)) {
        fputs("null", fp);
        return;
    }

    sa_attr_type_t *sa_table = NULL;
    if (vz_ensure_sa_setup(os, &sa_table) != 0 || os->os_sa == NULL ||
        sa_table == NULL) {
        fputs("null", fp);
        return;
    }

    /* Validate header magic & layout before sa_handle_get() to avoid ZFS_DEBUG asserts. */
    const sa_hdr_phys_t *raw_hdr = (const sa_hdr_phys_t *)bonus;
    uint32_t check_magic = raw_hdr->sa_magic;
    uint16_t check_layout_info = raw_hdr->sa_layout_info;
    if (check_magic != SA_MAGIC && check_magic != 0) {
        if (BSWAP_32(check_magic) != SA_MAGIC) {
            fputs("null", fp);
            return;
        }
        check_magic = BSWAP_32(check_magic);
        check_layout_info = BSWAP_16(check_layout_info);
    }

    sa_hdr_phys_t tmp_hdr;
    memset(&tmp_hdr, 0, sizeof (tmp_hdr));
    tmp_hdr.sa_magic = check_magic;
    tmp_hdr.sa_layout_info = check_layout_info;
    sa_hdr_phys_t *tmp_hdrp = &tmp_hdr;
    uint64_t check_layout_num = SA_LAYOUT_NUM(tmp_hdrp, DMU_OT_SA);

    sa_os_t *sa = os->os_sa;
    sa_lot_t search;
    memset(&search, 0, sizeof (search));
    search.lot_num = check_layout_num;

    mutex_enter(&sa->sa_lock);
    sa_lot_t *tb = avl_find(&sa->sa_layout_num_tree, &search, NULL);
    boolean_t layout_ok = (tb != NULL &&
        (SA_HDR_SIZE_MATCH_LAYOUT(tmp_hdrp, tb) || check_layout_info == 0));
    mutex_exit(&sa->sa_lock);

    if (!layout_ok) {
        fputs("null", fp);
        return;
    }

    sa_handle_t *hdl = NULL;
    if (sa_handle_get(os, obj_id, NULL, SA_HDL_PRIVATE, &hdl) != 0 ||
        hdl == NULL) {
        fputs("null", fp);
        return;
    }

    uint64_t uid = 0, gid = 0, mode = 0, fsize = 0, parent = 0, links = 0;
    uint64_t gen = 0, pflags = 0, projid = 0, xattr = 0, rdev = 0, dacl_count = 0;
    uint64_t atime[2] = {0, 0}, mtime[2] = {0, 0}, ctime_ts[2] = {0, 0}, crtime[2] = {0, 0};

    boolean_t has_uid = (sa_lookup(hdl, sa_table[ZPL_UID], &uid, sizeof (uid)) == 0);
    boolean_t has_gid = (sa_lookup(hdl, sa_table[ZPL_GID], &gid, sizeof (gid)) == 0);
    boolean_t has_mode = (sa_lookup(hdl, sa_table[ZPL_MODE], &mode, sizeof (mode)) == 0);
    boolean_t has_size = (sa_lookup(hdl, sa_table[ZPL_SIZE], &fsize, sizeof (fsize)) == 0);
    boolean_t has_parent = (sa_lookup(hdl, sa_table[ZPL_PARENT], &parent, sizeof (parent)) == 0);
    boolean_t has_links = (sa_lookup(hdl, sa_table[ZPL_LINKS], &links, sizeof (links)) == 0);
    boolean_t has_gen = (sa_lookup(hdl, sa_table[ZPL_GEN], &gen, sizeof (gen)) == 0);
    boolean_t has_pflags = (sa_lookup(hdl, sa_table[ZPL_FLAGS], &pflags, sizeof (pflags)) == 0);
    boolean_t has_atime = (sa_lookup(hdl, sa_table[ZPL_ATIME], atime, sizeof (atime)) == 0);
    boolean_t has_mtime = (sa_lookup(hdl, sa_table[ZPL_MTIME], mtime, sizeof (mtime)) == 0);
    boolean_t has_ctime = (sa_lookup(hdl, sa_table[ZPL_CTIME], ctime_ts, sizeof (ctime_ts)) == 0);
    boolean_t has_crtime = (sa_lookup(hdl, sa_table[ZPL_CRTIME], crtime, sizeof (crtime)) == 0);
    boolean_t has_projid = (sa_lookup(hdl, sa_table[ZPL_PROJID], &projid, sizeof (projid)) == 0);
    boolean_t has_xattr = (sa_lookup(hdl, sa_table[ZPL_XATTR], &xattr, sizeof (xattr)) == 0);
    boolean_t has_rdev = (sa_lookup(hdl, sa_table[ZPL_RDEV], &rdev, sizeof (rdev)) == 0);
    boolean_t has_dacl_count = (sa_lookup(hdl, sa_table[ZPL_DACL_COUNT], &dacl_count, sizeof (dacl_count)) == 0);

    /* Symlink target */
    char *symlink_target = NULL;
    int symlink_len = 0;
    if (sa_size(hdl, sa_table[ZPL_SYMLINK], &symlink_len) == 0 &&
        symlink_len > 0 && symlink_len < MAXPATHLEN * 2) {
        symlink_target = malloc((size_t)symlink_len + 1);
        if (symlink_target != NULL) {
            if (sa_lookup(hdl, sa_table[ZPL_SYMLINK], symlink_target,
                (uint32_t)symlink_len) == 0) {
                symlink_target[symlink_len] = '\0';
            } else {
                free(symlink_target);
                symlink_target = NULL;
            }
        }
    }

    /* Scanstamp */
    uint8_t scanstamp[32];
    int scanstamp_len = 0;
    boolean_t has_scanstamp = B_FALSE;
    if (sa_size(hdl, sa_table[ZPL_SCANSTAMP], &scanstamp_len) == 0 &&
        scanstamp_len > 0 && scanstamp_len <= (int)sizeof (scanstamp)) {
        if (sa_lookup(hdl, sa_table[ZPL_SCANSTAMP], scanstamp,
            (uint32_t)scanstamp_len) == 0) {
            has_scanstamp = B_TRUE;
        }
    }

    /* Inline SA xattrs (ZPL_DXATTR packed nvlist) */
    nvlist_t *sa_xattr_nvl = NULL;
    int sa_xattr_size = 0;
    if (sa_size(hdl, sa_table[ZPL_DXATTR], &sa_xattr_size) == 0 &&
        sa_xattr_size > 0 && sa_xattr_size <= (1 << 20)) {
        char *packed = malloc((size_t)sa_xattr_size);
        if (packed != NULL) {
            if (sa_lookup(hdl, sa_table[ZPL_DXATTR], packed,
                (uint32_t)sa_xattr_size) == 0) {
                (void) nvlist_unpack(packed, (size_t)sa_xattr_size,
                    &sa_xattr_nvl, 0);
            }
            free(packed);
        }
    }

    /* Resolve FUID domain strings if uid/gid carry a non-zero FUID index */
    char uid_fuid_buf[256];
    char gid_fuid_buf[256];
    boolean_t has_uid_fuid = B_FALSE;
    boolean_t has_gid_fuid = B_FALSE;
    if ((has_uid && FUID_INDEX(uid) != 0) || (has_gid && FUID_INDEX(gid) != 0)) {
        uint64_t fuid_obj = 0;
        if (zap_lookup(os, MASTER_NODE_OBJ, ZFS_FUID_TABLES, 8, 1,
            &fuid_obj) == 0 && fuid_obj != 0) {
            avl_tree_t idx_tree, domain_tree;
            zfs_fuid_avl_tree_create(&idx_tree, &domain_tree);
            (void) zfs_fuid_table_load(os, fuid_obj, &idx_tree, &domain_tree);
            if (has_uid && FUID_INDEX(uid) != 0) {
                const char *dom = zfs_fuid_idx_domain(&idx_tree,
                    (uint32_t)FUID_INDEX(uid));
                (void) snprintf(uid_fuid_buf, sizeof (uid_fuid_buf), "%s-%u",
                    dom != NULL ? dom : "unknown", (unsigned)FUID_RID(uid));
                has_uid_fuid = B_TRUE;
            }
            if (has_gid && FUID_INDEX(gid) != 0) {
                const char *dom = zfs_fuid_idx_domain(&idx_tree,
                    (uint32_t)FUID_INDEX(gid));
                (void) snprintf(gid_fuid_buf, sizeof (gid_fuid_buf), "%s-%u",
                    dom != NULL ? dom : "unknown", (unsigned)FUID_RID(gid));
                has_gid_fuid = B_TRUE;
            }
            zfs_fuid_table_destroy(&idx_tree, &domain_tree);
        }
    }

    /* Best-effort POSIX path resolution (mirrors zdb -ddddd dump_znode) */
    char path_buf[MAXPATHLEN * 2];
    path_buf[0] = '\0';
    boolean_t has_path = B_FALSE;
    boolean_t on_delete_queue = B_FALSE;
    uint64_t deleteq_obj = 0;
    if (zap_lookup(os, MASTER_NODE_OBJ, ZFS_UNLINKED_SET, 8, 1,
        &deleteq_obj) == 0) {
        int perr = zfs_obj_to_path(os, obj_id, path_buf, sizeof (path_buf));
        if (perr == 0) {
            has_path = B_TRUE;
        } else if (perr == ESTALE) {
            on_delete_queue = B_TRUE;
        }
    }

    /* Ensure any existing SA spill block is brought online for layout inspection */
    if (hdl->sa_spill == NULL) {
        int pad_sz = 0;
        (void) sa_size(hdl, sa_table[ZPL_PAD], &pad_sz);
    }

    /* Header & spill metadata */
    const sa_hdr_phys_t *bhdr = SA_GET_HDR(hdl, SA_BONUS);
    uint32_t bmagic = bhdr != NULL ? bhdr->sa_magic : 0;
    uint64_t blayout = bhdr != NULL ? SA_LAYOUT_NUM(bhdr, DMU_OT_SA) : 0;
    uint32_t bhdr_size = bhdr != NULL ? (uint32_t)SA_HDR_SIZE(bhdr) : 0;

    boolean_t has_spill_sa = (hdl->sa_spill != NULL && hdl->sa_spill_tab != NULL);
    uint32_t smagic = 0;
    uint64_t slayout = 0;
    uint32_t shdr_size = 0;
    uint64_t spill_size = 0;
    if (has_spill_sa) {
        const sa_hdr_phys_t *shdr = SA_GET_HDR(hdl, SA_SPILL);
        if (shdr != NULL) {
            smagic = shdr->sa_magic;
            slayout = SA_LAYOUT_NUM(shdr, DMU_OT_SA);
            shdr_size = (uint32_t)SA_HDR_SIZE(shdr);
            spill_size = hdl->sa_spill->db_size;
        } else {
            has_spill_sa = B_FALSE;
        }
    }

    fprintf(fp,
        "{"
            "\"magic\":\"0x%08" PRIx32 "\","
            "\"layout_num\":\"%" PRIu64 "\","
            "\"hdr_size\":%u,"
            "\"sa_master_obj\":\"%" PRIu64 "\","
            "\"sa_registry_obj\":\"%" PRIu64 "\","
            "\"sa_layouts_obj\":\"%" PRIu64 "\","
            "\"has_spill_sa\":%s,",
        bmagic,
        blayout,
        bhdr_size,
        sa->sa_master_obj,
        sa->sa_reg_attr_obj,
        sa->sa_layout_attr_obj,
        has_spill_sa ? "true" : "false");

    if (has_spill_sa) {
        fprintf(fp,
            "\"spill_magic\":\"0x%08" PRIx32 "\","
            "\"spill_layout_num\":\"%" PRIu64 "\","
            "\"spill_hdr_size\":%u,"
            "\"spill_size\":\"%" PRIu64 "\",",
            smagic, slayout, shdr_size, spill_size);
    } else {
        fputs("\"spill_magic\":null,\"spill_layout_num\":null,"
            "\"spill_hdr_size\":null,\"spill_size\":null,", fp);
    }

    fputs("\"path\":", fp);
    if (has_path)
        vz_json_write_escaped_str(fp, path_buf);
    else
        fputs("null", fp);
    fprintf(fp, ",\"on_delete_queue\":%s", on_delete_queue ? "true" : "false");

    if (has_mode) {
        char perm[16];
        vz_format_posix_mode(mode, perm, sizeof (perm));
        fprintf(fp, ",\"mode\":\"%" PRIu64 "\",\"mode_octal\":\"0%llo\",\"mode_string\":",
            mode, (unsigned long long)mode);
        vz_json_write_escaped_str(fp, perm);
        fputs(",\"file_type\":", fp);
        vz_json_write_escaped_str(fp, vz_mode_file_type(mode));
    } else {
        fputs(",\"mode\":null,\"mode_octal\":null,\"mode_string\":null,\"file_type\":null", fp);
    }

    if (has_size)
        fprintf(fp, ",\"size\":\"%" PRIu64 "\"", fsize);
    else
        fputs(",\"size\":null", fp);

    if (has_uid)
        fprintf(fp, ",\"uid\":\"%" PRIu64 "\"", uid);
    else
        fputs(",\"uid\":null", fp);

    fputs(",\"uid_fuid\":", fp);
    if (has_uid_fuid)
        vz_json_write_escaped_str(fp, uid_fuid_buf);
    else
        fputs("null", fp);

    if (has_gid)
        fprintf(fp, ",\"gid\":\"%" PRIu64 "\"", gid);
    else
        fputs(",\"gid\":null", fp);

    fputs(",\"gid_fuid\":", fp);
    if (has_gid_fuid)
        vz_json_write_escaped_str(fp, gid_fuid_buf);
    else
        fputs("null", fp);

    if (has_parent)
        fprintf(fp, ",\"parent\":\"%" PRIu64 "\"", parent);
    else
        fputs(",\"parent\":null", fp);

    if (has_links)
        fprintf(fp, ",\"links\":\"%" PRIu64 "\"", links);
    else
        fputs(",\"links\":null", fp);

    if (has_gen)
        fprintf(fp, ",\"gen\":\"%" PRIu64 "\"", gen);
    else
        fputs(",\"gen\":null", fp);

    fputs(",\"atime\":", fp);
    vz_write_sa_timestamp_json(fp, has_atime, atime);
    fputs(",\"mtime\":", fp);
    vz_write_sa_timestamp_json(fp, has_mtime, mtime);
    fputs(",\"ctime\":", fp);
    vz_write_sa_timestamp_json(fp, has_ctime, ctime_ts);
    fputs(",\"crtime\":", fp);
    vz_write_sa_timestamp_json(fp, has_crtime, crtime);

    if (has_pflags) {
        fprintf(fp, ",\"pflags\":\"%" PRIu64 "\",\"pflags_hex\":\"0x%" PRIx64 "\",\"pflag_names\":",
            pflags, pflags);
        vz_write_zpl_pflag_names_json(fp, pflags);
    } else {
        fputs(",\"pflags\":null,\"pflags_hex\":null,\"pflag_names\":[]", fp);
    }

    if (has_projid)
        fprintf(fp, ",\"projid\":\"%" PRIu64 "\"", projid);
    else
        fputs(",\"projid\":null", fp);

    if (has_xattr)
        fprintf(fp, ",\"xattr\":\"%" PRIu64 "\"", xattr);
    else
        fputs(",\"xattr\":null", fp);

    if (has_rdev)
        fprintf(fp, ",\"rdev\":\"%" PRIu64 "\",\"rdev_hex\":\"0x%016" PRIx64 "\"",
            rdev, rdev);
    else
        fputs(",\"rdev\":null,\"rdev_hex\":null", fp);

    if (has_dacl_count)
        fprintf(fp, ",\"dacl_count\":\"%" PRIu64 "\"", dacl_count);
    else
        fputs(",\"dacl_count\":null", fp);

    fputs(",\"symlink_target\":", fp);
    if (symlink_target != NULL)
        vz_json_write_escaped_str(fp, symlink_target);
    else
        fputs("null", fp);

    fputs(",\"scanstamp_hex\":", fp);
    if (has_scanstamp)
        vz_json_write_hex_str(fp, scanstamp, (size_t)scanstamp_len);
    else
        fputs("null", fp);

    fprintf(fp, ",\"sa_xattr_bytes\":%d,\"sa_xattrs\":[",
        sa_xattr_nvl != NULL ? sa_xattr_size : 0);
    if (sa_xattr_nvl != NULL) {
        nvpair_t *elem = NULL;
        boolean_t first_xa = B_TRUE;
        while ((elem = nvlist_next_nvpair(sa_xattr_nvl, elem)) != NULL) {
            if (nvpair_type(elem) != DATA_TYPE_BYTE_ARRAY)
                continue;
            uchar_t *val = NULL;
            uint_t cnt = 0;
            if (nvpair_value_byte_array(elem, &val, &cnt) != 0)
                continue;
            if (!first_xa)
                fputc(',', fp);
            first_xa = B_FALSE;

            boolean_t printable = vz_is_printable_cstr(val, cnt);
            size_t hex_len = cnt > 256 ? 256 : cnt;
            boolean_t truncated = (cnt > hex_len) ? B_TRUE : B_FALSE;

            fputs("{\"name\":", fp);
            vz_json_write_escaped_str(fp, nvpair_name(elem));
            fprintf(fp, ",\"size\":%u,\"is_printable\":%s,\"string_value\":",
                cnt, printable ? "true" : "false");
            if (printable) {
                char *s = malloc((size_t)cnt + 1);
                if (s != NULL) {
                    memcpy(s, val, cnt);
                    s[cnt] = '\0';
                    vz_json_write_escaped_str(fp, s);
                    free(s);
                } else {
                    fputs("\"\"", fp);
                }
            } else {
                fputs("null", fp);
            }
            fputs(",\"hex_value\":", fp);
            vz_json_write_hex_str(fp, val, hex_len);
            fprintf(fp, ",\"truncated\":%s}", truncated ? "true" : "false");
        }
    }

    fputs("],\"attributes\":[", fp);
    boolean_t first_attr = B_TRUE;
    vz_write_sa_layout_attrs_json(fp, sa, hdl->sa_bonus_tab, bhdr,
        hdl->sa_bonus != NULL ? hdl->sa_bonus->db_size : bsize,
        "bonus", &first_attr);
    if (has_spill_sa) {
        vz_write_sa_layout_attrs_json(fp, sa, hdl->sa_spill_tab,
            SA_GET_HDR(hdl, SA_SPILL), hdl->sa_spill->db_size,
            "spill", &first_attr);
    }
    fputs("]}", fp);

    if (sa_xattr_nvl != NULL)
        nvlist_free(sa_xattr_nvl);
    free(symlink_target);
    sa_handle_destroy(hdl);
}

static boolean_t
vz_is_mos_objdir_ref_key(const char *key)
{
    static const char *const ref_keys[] = {
        "root_dataset",
        "history",
        "config",
        "free_bpobj",
        "sync_bplist",
        "empty_bpobj",
        "features_for_read",
        "features_for_write",
        "feature_descriptions",
        "feature_enabled_txg",
        "com.delphix:vdev_zap_map",
        "com.delphix:log_spacemap_zap",
        "com.delphix:livelist",
        "livelist",
        "bptree_obj",
        "errlog_scrub",
        "errlog_last",
        "checkpoint_spacemap",
        "pool_props",
        "scan_xlate",
        "brt_zap",
        "org.openzfs:brt_zap",
        "ddt_obj",
        "vdev_zaps",
        NULL
    };
    if (key == NULL)
        return (B_FALSE);
    for (int i = 0; ref_keys[i] != NULL; i++) {
        if (strcmp(key, ref_keys[i]) == 0)
            return (B_TRUE);
    }
    return (B_FALSE);
}

static void
vz_resolve_zap_link(dmu_object_type_t type, uint64_t objset_id,
    const char *key, boolean_t key64, uint64_t integer_len,
    uint64_t num_integers, uint64_t first_val,
    boolean_t *out_has_link, uint64_t *out_objset, uint64_t *out_obj)
{
    *out_has_link = B_FALSE;
    *out_objset = 0;
    *out_obj = 0;

    if (type == DMU_OT_UNLINKED_SET && !key64 && key != NULL && key[0] != '\0') {
        char *endp = NULL;
        unsigned long long parsed = strtoull(key, &endp, 10);
        if (endp != key && *endp == '\0' && parsed > 0) {
            *out_has_link = B_TRUE;
            *out_objset = objset_id;
            *out_obj = (uint64_t)parsed;
        }
        return;
    }

    if (integer_len != 8 || num_integers != 1 || first_val == 0)
        return;

    switch (type) {
    case DMU_OT_OBJECT_DIRECTORY:
        if (!key64 && vz_is_mos_objdir_ref_key(key)) {
            *out_has_link = B_TRUE;
            *out_objset = DMU_META_OBJSET;
            *out_obj = first_val;
        }
        break;
    case DMU_OT_DSL_DIR_CHILD_MAP:
    case DMU_OT_DSL_DS_SNAP_MAP:
    case DMU_OT_DEADLIST:
    case DMU_OT_DSL_CLONES:
    case DMU_OT_NEXT_CLONES:
        *out_has_link = B_TRUE;
        *out_objset = DMU_META_OBJSET;
        *out_obj = first_val;
        break;
    case DMU_OT_MASTER_NODE:
        if (!key64 && key != NULL && (
            strcmp(key, ZFS_ROOT_OBJ) == 0 ||
            strcmp(key, ZFS_UNLINKED_SET) == 0 ||
            strcmp(key, ZFS_SA_ATTRS) == 0 ||
            strcmp(key, ZFS_FUID_TABLES) == 0 ||
            strcmp(key, ZFS_SHARES_DIR) == 0)) {
            *out_has_link = B_TRUE;
            *out_objset = objset_id;
            *out_obj = first_val;
        }
        break;
    case DMU_OT_SA_MASTER_NODE:
        if (!key64 && key != NULL && (
            strcmp(key, SA_REGISTRY) == 0 ||
            strcmp(key, SA_LAYOUTS) == 0)) {
            *out_has_link = B_TRUE;
            *out_objset = objset_id;
            *out_obj = first_val;
        }
        break;
    default:
        break;
    }
}

static void
vz_write_zpl_dir_payload_json(FILE *fp, objset_t *os, uint64_t obj_id)
{
    const uint32_t max_entries = 2000;
    uint64_t total_entries = 0;

    fputs("{\"kind\":\"zpl_dir\",\"stats\":", fp);
    vz_write_zap_stats_json(fp, os, obj_id, &total_entries);
    fputs(",\"entries\":[", fp);

    zap_cursor_t zc;
    zap_attribute_t *attrp = zap_attribute_long_alloc();
    uint32_t count = 0;
    boolean_t truncated = B_FALSE;

    if (attrp != NULL) {
        for (zap_cursor_init(&zc, os, obj_id);
            zap_cursor_retrieve(&zc, attrp) == 0;
            zap_cursor_advance(&zc)) {
            if (count >= max_entries) {
                truncated = B_TRUE;
                break;
            }
            if (count > 0)
                fputc(',', fp);
            count++;

            uint64_t raw = attrp->za_first_integer;
            uint64_t child_obj = ZFS_DIRENT_OBJ(raw);
            uint64_t dtype = ZFS_DIRENT_TYPE(raw);

            fputs("{\"name\":", fp);
            vz_json_write_escaped_str(fp, attrp->za_name);
            fprintf(fp,
                ",\"object_id\":\"%" PRIu64 "\","
                "\"dirent_type_id\":%u,\"dirent_type\":",
                child_obj, (unsigned)dtype);
            vz_json_write_escaped_str(fp, vz_dirent_type_name(dtype));
            fprintf(fp, ",\"raw_hex\":\"0x%016" PRIx64 "\"}", raw);
        }
        zap_cursor_fini(&zc);
        zap_attribute_free(attrp);
    }

    if (total_entries < count)
        total_entries = count;
    fprintf(fp, "],\"total_entries\":\"%" PRIu64 "\",\"truncated\":%s}",
        total_entries, truncated ? "true" : "false");
}

static void
vz_write_sa_attr_reg_payload_json(FILE *fp, objset_t *os, uint64_t obj_id)
{
    const uint32_t max_entries = 1000;
    uint64_t total_entries = 0;

    fputs("{\"kind\":\"sa_attr_reg\",\"stats\":", fp);
    vz_write_zap_stats_json(fp, os, obj_id, &total_entries);
    fputs(",\"entries\":[", fp);

    zap_cursor_t zc;
    zap_attribute_t *attrp = zap_attribute_alloc();
    uint32_t count = 0;
    boolean_t truncated = B_FALSE;

    if (attrp != NULL) {
        for (zap_cursor_init(&zc, os, obj_id);
            zap_cursor_retrieve(&zc, attrp) == 0;
            zap_cursor_advance(&zc)) {
            if (count >= max_entries) {
                truncated = B_TRUE;
                break;
            }
            if (count > 0)
                fputc(',', fp);
            count++;

            uint64_t val = attrp->za_num_integers > 0 ? attrp->za_first_integer : 0;
            fputs("{\"name\":", fp);
            vz_json_write_escaped_str(fp, attrp->za_name);
            fprintf(fp,
                ",\"raw_hex\":\"0x%" PRIx64 "\","
                "\"attr_num\":%u,\"length\":%u,\"byteswap\":%u}",
                val,
                (unsigned)ATTR_NUM(val),
                (unsigned)ATTR_LENGTH(val),
                (unsigned)ATTR_BSWAP(val));
        }
        zap_cursor_fini(&zc);
        zap_attribute_free(attrp);
    }

    if (total_entries < count)
        total_entries = count;
    fprintf(fp, "],\"total_entries\":\"%" PRIu64 "\",\"truncated\":%s}",
        total_entries, truncated ? "true" : "false");
}

static void
vz_write_sa_attr_layouts_payload_json(FILE *fp, objset_t *os, uint64_t obj_id)
{
    const uint32_t max_entries = 1000;
    uint64_t total_entries = 0;

    fputs("{\"kind\":\"sa_attr_layouts\",\"stats\":", fp);
    vz_write_zap_stats_json(fp, os, obj_id, &total_entries);
    fputs(",\"entries\":[", fp);

    zap_cursor_t zc;
    zap_attribute_t *attrp = zap_attribute_alloc();
    uint32_t count = 0;
    boolean_t truncated = B_FALSE;

    if (attrp != NULL) {
        for (zap_cursor_init(&zc, os, obj_id);
            zap_cursor_retrieve(&zc, attrp) == 0;
            zap_cursor_advance(&zc)) {
            if (count >= max_entries) {
                truncated = B_TRUE;
                break;
            }
            if (count > 0)
                fputc(',', fp);
            count++;

            fputs("{\"layout_id\":", fp);
            vz_json_write_escaped_str(fp, attrp->za_name);
            fputs(",\"attrs\":[", fp);

            if (attrp->za_num_integers > 0 && attrp->za_integer_length == 2) {
                size_t alloc_bytes = (size_t)attrp->za_num_integers * 2;
                uint16_t *attrs = calloc(attrp->za_num_integers, sizeof (uint16_t));
                if (attrs != NULL) {
                    if (zap_lookup(os, obj_id, attrp->za_name, 2,
                        attrp->za_num_integers, attrs) == 0) {
                        for (uint64_t i = 0; i < attrp->za_num_integers; i++) {
                            if (i > 0) fputc(',', fp);
                            fprintf(fp, "%u", (unsigned)attrs[i]);
                        }
                    }
                    free(attrs);
                }
                (void) alloc_bytes;
            }
            fputs("]}", fp);
        }
        zap_cursor_fini(&zc);
        zap_attribute_free(attrp);
    }

    if (total_entries < count)
        total_entries = count;
    fprintf(fp, "],\"total_entries\":\"%" PRIu64 "\",\"truncated\":%s}",
        total_entries, truncated ? "true" : "false");
}

static void
vz_write_zap_payload_json(FILE *fp, objset_t *os, uint64_t objset_id,
    uint64_t obj_id, dmu_object_type_t type)
{
    const uint32_t max_entries = 2000;
    const uint64_t max_array_elems = 64;
    uint64_t total_entries = 0;

    fputs("{\"kind\":\"zap\",\"stats\":", fp);
    vz_write_zap_stats_json(fp, os, obj_id, &total_entries);
    fputs(",\"entries\":[", fp);

    zap_cursor_t zc;
    zap_attribute_t *attrp = zap_attribute_long_alloc();
    uint32_t count = 0;
    boolean_t truncated = B_FALSE;

    if (attrp != NULL) {
        for (zap_cursor_init(&zc, os, obj_id);
            zap_cursor_retrieve(&zc, attrp) == 0;
            zap_cursor_advance(&zc)) {
            if (count >= max_entries) {
                truncated = B_TRUE;
                break;
            }
            if (count > 0)
                fputc(',', fp);
            count++;

            boolean_t key64 = (zc.zc_zap != NULL &&
                (zap_getflags(zc.zc_zap) & ZAP_FLAG_UINT64_KEY))
                ? B_TRUE : B_FALSE;

            char key_buf[64];
            const char *key_str = attrp->za_name;
            if (key64) {
                uint64_t k = 0;
                memcpy(&k, attrp->za_name, sizeof (k));
                (void) snprintf(key_buf, sizeof (key_buf), "0x%016" PRIx64, k);
                key_str = key_buf;
            }

            fputs("{\"key\":", fp);
            vz_json_write_escaped_str(fp, key_str);
            fprintf(fp,
                ",\"is_uint64_key\":%s,\"integer_length\":%u,"
                "\"num_integers\":\"%" PRIu64 "\"",
                key64 ? "true" : "false",
                (unsigned)attrp->za_integer_length,
                attrp->za_num_integers);

            uint64_t n = attrp->za_num_integers;
            uint64_t ilen = attrp->za_integer_length;
            boolean_t has_link = B_FALSE;
            uint64_t link_objset = 0;
            uint64_t link_obj = 0;

            if (n == 0 || ilen == 0) {
                fputs(",\"display_kind\":\"empty\",\"string_value\":null,"
                    "\"hex_value\":null,\"values\":[],\"values_truncated\":false", fp);
            } else {
                uint64_t read_n = n;
                /* Cap allocation for huge arrays (e.g., txg_log_time) while reading all when small */
                size_t total_bytes = (size_t)n * (size_t)ilen;
                void *prop = NULL;
                int lerr = ENOMEM;
                if (total_bytes <= (4U << 20)) {
                    prop = calloc(n, ilen);
                    if (prop != NULL) {
                        if (key64) {
                            lerr = zap_lookup_uint64(os, obj_id,
                                (const uint64_t *)attrp->za_name, 1,
                                ilen, n, prop);
                        } else {
                            lerr = zap_lookup(os, obj_id, attrp->za_name,
                                ilen, n, prop);
                        }
                    }
                }

                if (lerr != 0 || prop == NULL) {
                    free(prop);
                    fputs(",\"display_kind\":\"integers\",\"string_value\":null,"
                        "\"hex_value\":null,\"values\":[", fp);
                    fprintf(fp, "\"%" PRIu64 "\"", attrp->za_first_integer);
                    fprintf(fp, "],\"values_truncated\":%s",
                        n > 1 ? "true" : "false");
                } else if (ilen == 1 && !key64) {
                    const uint8_t *bytes = (const uint8_t *)prop;
                    if (vz_is_binary_zap_key(attrp->za_name) ||
                        !vz_is_printable_cstr(bytes, (size_t)n)) {
                        size_t dump_len = n > 256 ? 256 : (size_t)n;
                        fputs(",\"display_kind\":\"hex\",\"string_value\":null,"
                            "\"hex_value\":", fp);
                        vz_json_write_hex_str(fp, bytes, dump_len);
                        fprintf(fp, ",\"values\":[],\"values_truncated\":%s",
                            n > dump_len ? "true" : "false");
                    } else {
                        /* Ensure NUL termination */
                        char *s = malloc((size_t)n + 1);
                        if (s != NULL) {
                            memcpy(s, bytes, (size_t)n);
                            s[n] = '\0';
                            fputs(",\"display_kind\":\"string\",\"string_value\":", fp);
                            vz_json_write_escaped_str(fp, s);
                            free(s);
                        } else {
                            fputs(",\"display_kind\":\"string\",\"string_value\":\"\"", fp);
                        }
                        fputs(",\"hex_value\":null,\"values\":[],\"values_truncated\":false", fp);
                    }
                    free(prop);
                } else {
                    uint64_t emit_n = read_n > max_array_elems ? max_array_elems : read_n;
                    fputs(",\"display_kind\":\"integers\",\"string_value\":null,"
                        "\"hex_value\":null,\"values\":[", fp);
                    for (uint64_t i = 0; i < emit_n; i++) {
                        if (i > 0) fputc(',', fp);
                        switch (ilen) {
                        case 1:
                            fprintf(fp, "\"%u\"", (unsigned)((const uint8_t *)prop)[i]);
                            break;
                        case 2:
                            fprintf(fp, "\"%u\"", (unsigned)((const uint16_t *)prop)[i]);
                            break;
                        case 4:
                            fprintf(fp, "\"%" PRIu32 "\"", ((const uint32_t *)prop)[i]);
                            break;
                        case 8:
                            fprintf(fp, "\"%" PRIu64 "\"", ((const uint64_t *)prop)[i]);
                            break;
                        default:
                            fputs("\"0\"", fp);
                            break;
                        }
                    }
                    fprintf(fp, "],\"values_truncated\":%s",
                        read_n > emit_n ? "true" : "false");

                    if (ilen == 8 && n == 1) {
                        uint64_t first_val = ((const uint64_t *)prop)[0];
                        vz_resolve_zap_link(type, objset_id, key_str, key64,
                            ilen, n, first_val, &has_link, &link_objset, &link_obj);
                    }
                    free(prop);
                }
            }

            if (has_link) {
                fprintf(fp,
                    ",\"link_objset_id\":\"%" PRIu64 "\",\"link_obj_id\":\"%" PRIu64 "\"}",
                    link_objset, link_obj);
            } else {
                fputs(",\"link_objset_id\":null,\"link_obj_id\":null}", fp);
            }
        }
        zap_cursor_fini(&zc);
        zap_attribute_free(attrp);
    }

    if (total_entries < count)
        total_entries = count;
    fprintf(fp, "],\"total_entries\":\"%" PRIu64 "\",\"truncated\":%s}",
        total_entries, truncated ? "true" : "false");
}

static void
vz_write_packed_nvlist_payload_json(FILE *fp, objset_t *os, uint64_t obj_id,
    const dmu_object_info_t *doi, const void *bonus, size_t bsize)
{
    uint64_t nvsize = 0;
    if (bonus != NULL && bsize >= sizeof (uint64_t) &&
        (doi->doi_bonus_type == DMU_OT_PACKED_NVLIST_SIZE ||
         doi->doi_bonus_type == DMU_OT_FUID_SIZE)) {
        memcpy(&nvsize, bonus, sizeof (nvsize));
    }
    if (nvsize == 0) {
        nvsize = doi->doi_max_offset;
    }

    const uint64_t max_nvsize = 4ULL << 20;
    if (nvsize == 0 || nvsize > max_nvsize) {
        fprintf(fp,
            "{\"kind\":\"packed_nvlist\",\"packed_size\":\"%" PRIu64 "\","
            "\"error\":\"packed nvlist size %" PRIu64 " is empty or exceeds limit\","
            "\"value\":null}",
            nvsize, nvsize);
        return;
    }

    char *packed = malloc((size_t)nvsize);
    if (packed == NULL) {
        fputs("{\"kind\":\"packed_nvlist\",\"packed_size\":\"0\","
            "\"error\":\"out of memory\",\"value\":null}", fp);
        return;
    }

    int err = dmu_read(os, obj_id, 0, nvsize, packed, DMU_READ_PREFETCH);
    if (err != 0) {
        free(packed);
        fprintf(fp,
            "{\"kind\":\"packed_nvlist\",\"packed_size\":\"%" PRIu64 "\","
            "\"error\":\"dmu_read failed (%d)\",\"value\":null}",
            nvsize, err);
        return;
    }

    nvlist_t *nvl = NULL;
    err = nvlist_unpack(packed, (size_t)nvsize, &nvl, 0);
    free(packed);
    if (err != 0 || nvl == NULL) {
        fprintf(fp,
            "{\"kind\":\"packed_nvlist\",\"packed_size\":\"%" PRIu64 "\","
            "\"error\":\"nvlist_unpack failed (%d)\",\"value\":null}",
            nvsize, err);
        return;
    }

    fprintf(fp, "{\"kind\":\"packed_nvlist\",\"packed_size\":\"%" PRIu64 "\",\"error\":null,\"value\":",
        nvsize);
    vz_nvlist_write_json(fp, nvl);
    fputc('}', fp);
    nvlist_free(nvl);
}

static void
vz_write_bpobj_payload_json(FILE *fp, objset_t *os, uint64_t obj_id,
    const dmu_object_info_t *doi, const void *bonus, size_t bsize)
{
    uint64_t num_blkptrs = 0;
    uint64_t bpo_bytes = 0;
    uint64_t bpo_comp = 0;
    uint64_t bpo_uncomp = 0;
    uint64_t bpo_subobjs = 0;
    uint64_t bpo_num_subobjs = 0;
    uint64_t bpo_num_freed = 0;
    boolean_t has_hdr = B_FALSE;

    if (bonus != NULL && doi->doi_bonus_type == DMU_OT_BPOBJ_HDR &&
        bsize >= BPOBJ_SIZE_V0) {
        const bpobj_phys_t *bpop = (const bpobj_phys_t *)bonus;
        has_hdr = B_TRUE;
        num_blkptrs = bpop->bpo_num_blkptrs;
        bpo_bytes = bpop->bpo_bytes;
        if (bsize >= BPOBJ_SIZE_V1) {
            bpo_comp = bpop->bpo_comp;
            bpo_uncomp = bpop->bpo_uncomp;
        }
        if (bsize >= BPOBJ_SIZE_V2) {
            bpo_subobjs = bpop->bpo_subobjs;
            bpo_num_subobjs = bpop->bpo_num_subobjs;
        }
        if (bsize >= sizeof (*bpop)) {
            bpo_num_freed = bpop->bpo_num_freed;
        }
    } else if (doi->doi_fill_count > 0 && doi->doi_max_offset >= sizeof (blkptr_t)) {
        num_blkptrs = doi->doi_max_offset / sizeof (blkptr_t);
    }

    const uint64_t max_bps = 256;
    uint64_t read_count = num_blkptrs > max_bps ? max_bps : num_blkptrs;
    boolean_t truncated = (num_blkptrs > max_bps) ? B_TRUE : B_FALSE;

    fprintf(fp,
        "{\"kind\":\"bpobj\",\"has_header\":%s,"
        "\"total_blkptrs\":\"%" PRIu64 "\","
        "\"bytes\":\"%" PRIu64 "\",\"comp\":\"%" PRIu64 "\",\"uncomp\":\"%" PRIu64 "\","
        "\"subobjs_obj\":\"%" PRIu64 "\",\"num_subobjs\":\"%" PRIu64 "\","
        "\"num_freed\":\"%" PRIu64 "\",\"truncated\":%s,\"blkptrs\":[",
        has_hdr ? "true" : "false",
        num_blkptrs,
        bpo_bytes, bpo_comp, bpo_uncomp,
        bpo_subobjs, bpo_num_subobjs,
        bpo_num_freed,
        truncated ? "true" : "false");

    boolean_t first = B_TRUE;
    for (uint64_t i = 0; i < read_count; i++) {
        blkptr_t raw_bp;
        if (dmu_read(os, obj_id, i * sizeof (blkptr_t), sizeof (blkptr_t),
            &raw_bp, DMU_READ_NO_PREFETCH) != 0) {
            break;
        }
        if (!has_hdr && BP_IS_HOLE(&raw_bp) && BP_GET_BIRTH(&raw_bp) == 0)
            continue;
        if (!first) fputc(',', fp);
        first = B_FALSE;
        vz_blkptr_t decoded;
        vz_decode_blkptr(&raw_bp, &decoded);
        vz_blkptr_write_json(fp, &decoded);
    }

    fputs("]}", fp);
}

static void
vz_write_u64_array_payload_json(FILE *fp, objset_t *os, uint64_t obj_id,
    const dmu_object_info_t *doi, const char *kind, boolean_t trim_trailing_zeros)
{
    uint64_t total_count = doi->doi_max_offset / sizeof (uint64_t);
    const uint64_t max_elems = 512;
    uint64_t read_count = total_count > max_elems ? max_elems : total_count;
    boolean_t truncated = (total_count > max_elems) ? B_TRUE : B_FALSE;

    uint64_t *arr = NULL;
    uint64_t valid_count = 0;
    if (read_count > 0) {
        arr = calloc((size_t)read_count, sizeof (uint64_t));
        if (arr != NULL) {
            if (dmu_read(os, obj_id, 0, read_count * sizeof (uint64_t),
                arr, DMU_READ_NO_PREFETCH) == 0) {
                valid_count = read_count;
                if (trim_trailing_zeros) {
                    while (valid_count > 0 && arr[valid_count - 1] == 0)
                        valid_count--;
                }
            }
        }
    }

    fprintf(fp, "{\"kind\":");
    vz_json_write_escaped_str(fp, kind);
    fprintf(fp, ",\"total_count\":\"%" PRIu64 "\",\"truncated\":%s,\"values\":[",
        trim_trailing_zeros && !truncated ? valid_count : total_count,
        truncated ? "true" : "false");

    for (uint64_t i = 0; i < valid_count; i++) {
        if (i > 0) fputc(',', fp);
        fprintf(fp, "\"%" PRIu64 "\"", arr[i]);
    }
    fputs("],\"values_hex\":[", fp);
    for (uint64_t i = 0; i < valid_count; i++) {
        if (i > 0) fputc(',', fp);
        fprintf(fp, "\"0x%016" PRIx64 "\"", arr[i]);
    }
    fputs("]}", fp);
    free(arr);
}

static void
vz_write_raw_preview_payload_json(FILE *fp, objset_t *os, uint64_t obj_id,
    const dmu_object_info_t *doi)
{
    uint64_t total_size = doi->doi_max_offset;
    const uint64_t max_preview = 4096;
    uint64_t read_len = total_size > max_preview ? max_preview : total_size;

    uint8_t *buf = NULL;
    size_t actual_len = 0;
    if (read_len > 0 && doi->doi_fill_count > 0) {
        buf = calloc(1, (size_t)read_len);
        if (buf != NULL) {
            if (dmu_read(os, obj_id, 0, read_len, buf, DMU_READ_NO_PREFETCH) == 0) {
                actual_len = (size_t)read_len;
            }
        }
    }

    fprintf(fp,
        "{\"kind\":\"raw_preview\",\"total_size\":\"%" PRIu64 "\","
        "\"preview_len\":%zu,\"hex\":",
        total_size, actual_len);
    vz_json_write_hex_str(fp, buf, actual_len);
    fputc('}', fp);
    free(buf);
}

static void
vz_write_object_payload_json(FILE *fp, objset_t *os, uint64_t objset_id,
    uint64_t obj_id, const dmu_object_info_t *doi, boolean_t is_encrypted_data,
    const void *bonus, size_t bsize)
{
    if (is_encrypted_data) {
        fputs("{\"kind\":\"encrypted\"}", fp);
        return;
    }

    dmu_object_type_t type = doi->doi_type;

    if (type == DMU_OT_DIRECTORY_CONTENTS) {
        vz_write_zpl_dir_payload_json(fp, os, obj_id);
        return;
    }
    if (type == DMU_OT_SA_ATTR_REGISTRATION) {
        vz_write_sa_attr_reg_payload_json(fp, os, obj_id);
        return;
    }
    if (type == DMU_OT_SA_ATTR_LAYOUTS) {
        vz_write_sa_attr_layouts_payload_json(fp, os, obj_id);
        return;
    }
    if (DMU_OT_IS_VALID(type) && DMU_OT_BYTESWAP(type) == DMU_BSWAP_ZAP) {
        vz_write_zap_payload_json(fp, os, objset_id, obj_id, type);
        return;
    }
    if (type == DMU_OT_PACKED_NVLIST || type == DMU_OT_FUID) {
        vz_write_packed_nvlist_payload_json(fp, os, obj_id, doi, bonus, bsize);
        return;
    }
    if (type == DMU_OT_BPOBJ) {
        vz_write_bpobj_payload_json(fp, os, obj_id, doi, bonus, bsize);
        return;
    }
    if (type == DMU_OT_BPOBJ_SUBOBJ) {
        vz_write_u64_array_payload_json(fp, os, obj_id, doi, "bpobj_subobjs", B_TRUE);
        return;
    }
    if (type == DMU_OT_OBJECT_ARRAY) {
        vz_write_u64_array_payload_json(fp, os, obj_id, doi, "object_array", B_TRUE);
        return;
    }
    if (type == DMU_OT_UINT64_OTHER ||
        (DMU_OT_IS_VALID(type) && (type & DMU_OT_NEWTYPE) &&
         DMU_OT_BYTESWAP(type) == DMU_BSWAP_UINT64)) {
        vz_write_u64_array_payload_json(fp, os, obj_id, doi, "uint64_array", B_FALSE);
        return;
    }
    if (type == DMU_OT_PLAIN_FILE_CONTENTS ||
        type == DMU_OT_ZVOL ||
        type == DMU_OT_PLAIN_OTHER ||
        type == DMU_OT_SPA_HISTORY ||
        type == DMU_OT_ACL ||
        type == DMU_OT_OLDACL ||
        type == DMU_OT_SYSACL ||
        (DMU_OT_IS_VALID(type) && (type & DMU_OT_NEWTYPE) &&
         DMU_OT_BYTESWAP(type) == DMU_BSWAP_UINT8)) {
        vz_write_raw_preview_payload_json(fp, os, obj_id, doi);
        return;
    }

    fputs("{\"kind\":\"none\"}", fp);
}

static int
vz_write_dnode_json(FILE *fp, objset_t *os, uint64_t obj_id,
    boolean_t detailed, char *err_buf, size_t err_buf_len)
{
    dmu_object_info_t doi;
    memset(&doi, 0, sizeof (doi));
    dnode_t *dn = NULL;
    dmu_buf_t *db = NULL;
    boolean_t dnode_held = B_FALSE;
    boolean_t encrypted_bonus = B_FALSE;
    void *bonus = NULL;
    size_t bsize = 0;

    if (obj_id == DMU_META_DNODE_OBJECT) {
        if (!vz_special_object_exists(os, obj_id)) {
            vz_set_err(err_buf, err_buf_len, "meta dnode not present");
            return (ENOENT);
        }
        dn = DMU_META_DNODE(os);
        dmu_object_info_from_dnode(dn, &doi);
    } else if (obj_id == DMU_USERUSED_OBJECT ||
        obj_id == DMU_GROUPUSED_OBJECT ||
        obj_id == DMU_PROJECTUSED_OBJECT) {
        if (!vz_special_object_exists(os, obj_id)) {
            vz_set_err(err_buf, err_buf_len, "special accounting object not present");
            return (ENOENT);
        }
        if (obj_id == DMU_USERUSED_OBJECT)
            dn = DMU_USERUSED_DNODE(os);
        else if (obj_id == DMU_GROUPUSED_OBJECT)
            dn = DMU_GROUPUSED_DNODE(os);
        else
            dn = DMU_PROJECTUSED_DNODE(os);
        dmu_object_info_from_dnode(dn, &doi);
    } else {
        int err = dmu_object_info(os, obj_id, &doi);
        if (err != 0) {
            vz_set_err(err_buf, err_buf_len,
                "object %" PRIu64 " not found: %s (%d)",
                obj_id, strerror(err), err);
            return (err);
        }

        if (os->os_encrypted && DMU_OT_IS_ENCRYPTED(doi.doi_bonus_type)) {
            encrypted_bonus = B_TRUE;
            err = dnode_hold(os, obj_id, FTAG, &dn);
            if (err != 0) {
                vz_set_err(err_buf, err_buf_len,
                    "dnode_hold(%" PRIu64 ") failed: %s (%d)",
                    obj_id, strerror(err), err);
                return (err);
            }
            dnode_held = B_TRUE;
        } else if (detailed) {
            err = dmu_bonus_hold(os, obj_id, FTAG, &db);
            if (err != 0) {
                vz_set_err(err_buf, err_buf_len,
                    "dmu_bonus_hold(%" PRIu64 ") failed: %s (%d)",
                    obj_id, strerror(err), err);
                return (err);
            }
            bonus = db->db_data;
            bsize = db->db_size;
            dn = DB_DNODE((dmu_buf_impl_t *)db);
        } else {
            err = dnode_hold(os, obj_id, FTAG, &dn);
            if (err != 0) {
                vz_set_err(err_buf, err_buf_len,
                    "dnode_hold(%" PRIu64 ") failed: %s (%d)",
                    obj_id, strerror(err), err);
                return (err);
            }
            dnode_held = B_TRUE;
        }
    }

    char display_id[32];
    boolean_t is_special = B_FALSE;
    vz_format_display_obj_id(obj_id, display_id, sizeof (display_id), &is_special);

    dnode_phys_t *dnp = dn->dn_phys;
    uint8_t dn_flags = dnp != NULL ? dnp->dn_flags : 0;
    uint8_t indblkshift = dnp != NULL ? dnp->dn_indblkshift : dn->dn_indblkshift;
    uint8_t extra_slots = dnp != NULL ? dnp->dn_extra_slots : 0;
    uint64_t max_blkid = dnp != NULL ? dnp->dn_maxblkid : dn->dn_maxblkid;
    uint64_t dn_used = dnp != NULL ? dnp->dn_used : 0;
    uint8_t nblkptr = dnp != NULL ? dnp->dn_nblkptr : doi.doi_nblkptr;
    boolean_t has_spill = (dn_flags & DNODE_FLAG_SPILL_BLKPTR) ? B_TRUE : B_FALSE;

    uint64_t dsize = doi.doi_physical_blocks_512 << 9;
    double percent_full = 0.0;
    if (doi.doi_max_offset > 0) {
        percent_full = 100.0 * (double)doi.doi_fill_count *
            (double)doi.doi_data_block_size /
            (double)(obj_id == 0 ? DNODES_PER_BLOCK : 1) /
            (double)doi.doi_max_offset;
        if (!isfinite(percent_full))
            percent_full = 0.0;
    }

    uint64_t min_birth = 0;
    uint64_t max_birth = 0;
    if (dnp != NULL) {
        for (uint8_t i = 0; i < nblkptr && i < 3; i++) {
            const blkptr_t *bp = &dnp->dn_blkptr[i];
            if (!BP_IS_HOLE(bp)) {
                uint64_t b = BP_GET_LOGICAL_BIRTH(bp);
                if (b > 0) {
                    if (min_birth == 0 || b < min_birth)
                        min_birth = b;
                    if (b > max_birth)
                        max_birth = b;
                }
            }
        }
        if (has_spill) {
            const blkptr_t *sbp = DN_SPILL_BLKPTR(dnp);
            if (!BP_IS_HOLE(sbp)) {
                uint64_t b = BP_GET_LOGICAL_BIRTH(sbp);
                if (b > 0) {
                    if (min_birth == 0 || b < min_birth)
                        min_birth = b;
                    if (b > max_birth)
                        max_birth = b;
                }
            }
        }
    }

    const char *type_name = vz_ot_name(doi.doi_type);
    const char *bonus_type_name = vz_ot_name(doi.doi_bonus_type);
    const char *cksum_name = vz_checksum_name(doi.doi_checksum);
    const char *comp_name = vz_compress_name(doi.doi_compress);
    const char *eff_cksum_name = (doi.doi_checksum == ZIO_CHECKSUM_INHERIT)
        ? vz_checksum_name((uint8_t)os->os_checksum)
        : cksum_name;
    const char *eff_comp_name = (doi.doi_compress == ZIO_COMPRESS_INHERIT)
        ? vz_compress_name((uint8_t)os->os_compress)
        : comp_name;

    boolean_t is_metadata = DMU_OT_IS_VALID(doi.doi_type) &&
        DMU_OT_IS_METADATA(doi.doi_type);
    boolean_t is_encrypted_data = os->os_encrypted &&
        DMU_OT_IS_VALID(doi.doi_type) && DMU_OT_IS_ENCRYPTED(doi.doi_type);

    fprintf(fp, "{\"id\":\"%" PRIu64 "\",\"display_id\":", obj_id);
    vz_json_write_escaped_str(fp, display_id);
    fprintf(fp, ",\"is_special\":%s,\"type_id\":%u,\"type_name\":",
        is_special ? "true" : "false", (unsigned)doi.doi_type);
    vz_json_write_escaped_str(fp, type_name);

    fprintf(fp,
        ",\"is_metadata\":%s,\"is_encrypted\":%s,"
        "\"bonus_type_id\":%u,\"bonus_type_name\":",
        is_metadata ? "true" : "false",
        is_encrypted_data ? "true" : "false",
        (unsigned)doi.doi_bonus_type);
    vz_json_write_escaped_str(fp, bonus_type_name);

    fprintf(fp,
        ",\"bonus_size\":\"%" PRIu64 "\","
        "\"indirection\":%u,\"indblkshift\":%u,"
        "\"metadata_block_size\":\"%" PRIu32 "\","
        "\"data_block_size\":\"%" PRIu32 "\","
        "\"dnode_size\":\"%" PRIu64 "\",\"extra_slots\":%u,"
        "\"dsize\":\"%" PRIu64 "\",\"used_bytes\":\"%" PRIu64 "\","
        "\"lsize\":\"%" PRIu64 "\",\"fill_count\":\"%" PRIu64 "\","
        "\"percent_full\":%.2f,"
        "\"checksum_id\":%u,\"checksum_name\":",
        doi.doi_bonus_size,
        (unsigned)doi.doi_indirection,
        (unsigned)indblkshift,
        doi.doi_metadata_block_size,
        doi.doi_data_block_size,
        doi.doi_dnodesize,
        (unsigned)extra_slots,
        dsize,
        dn_used,
        doi.doi_max_offset,
        doi.doi_fill_count,
        percent_full,
        (unsigned)doi.doi_checksum);
    vz_json_write_escaped_str(fp, cksum_name);

    fputs(",\"effective_checksum_name\":", fp);
    vz_json_write_escaped_str(fp, eff_cksum_name);

    fprintf(fp, ",\"compress_id\":%u,\"compress_name\":",
        (unsigned)doi.doi_compress);
    vz_json_write_escaped_str(fp, comp_name);

    fputs(",\"effective_compress_name\":", fp);
    vz_json_write_escaped_str(fp, eff_comp_name);

    fprintf(fp,
        ",\"nblkptr\":%u,\"max_blkid\":\"%" PRIu64 "\","
        "\"flags\":%u,\"flag_names\":[",
        (unsigned)nblkptr,
        max_blkid,
        (unsigned)dn_flags);

    boolean_t first_flag = B_TRUE;
    if (dn_flags & DNODE_FLAG_USED_BYTES) {
        fputs("\"USED_BYTES\"", fp);
        first_flag = B_FALSE;
    }
    if (dn_flags & DNODE_FLAG_USERUSED_ACCOUNTED) {
        if (!first_flag) fputc(',', fp);
        fputs("\"USERUSED_ACCOUNTED\"", fp);
        first_flag = B_FALSE;
    }
    if (dn_flags & DNODE_FLAG_USEROBJUSED_ACCOUNTED) {
        if (!first_flag) fputc(',', fp);
        fputs("\"USEROBJUSED_ACCOUNTED\"", fp);
        first_flag = B_FALSE;
    }
    if (dn_flags & DNODE_FLAG_SPILL_BLKPTR) {
        if (!first_flag) fputc(',', fp);
        fputs("\"SPILL_BLKPTR\"", fp);
        first_flag = B_FALSE;
    }

    fprintf(fp,
        "],\"has_spill\":%s,\"encrypted_bonus\":%s,"
        "\"min_birth_txg\":\"%" PRIu64 "\",\"max_birth_txg\":\"%" PRIu64 "\"",
        has_spill ? "true" : "false",
        encrypted_bonus ? "true" : "false",
        min_birth,
        max_birth);

    if (detailed) {
        fputs(",\"blkptrs\":[", fp);
        if (dnp != NULL) {
            for (uint8_t i = 0; i < nblkptr && i < 3; i++) {
                if (i > 0) fputc(',', fp);
                vz_blkptr_t bp;
                vz_decode_blkptr(&dnp->dn_blkptr[i], &bp);
                vz_blkptr_write_json(fp, &bp);
            }
        }
        fputs("],\"spill_blkptr\":", fp);
        if (dnp != NULL && has_spill) {
            vz_blkptr_t sbp;
            vz_decode_blkptr(DN_SPILL_BLKPTR(dnp), &sbp);
            vz_blkptr_write_json(fp, &sbp);
        } else {
            fputs("null", fp);
        }

        fputs(",\"dsl_dir_bonus\":", fp);
        if (!encrypted_bonus && doi.doi_bonus_type == DMU_OT_DSL_DIR) {
            vz_write_dsl_dir_bonus_json(fp, os->os_spa, obj_id, bonus, bsize);
        } else {
            fputs("null", fp);
        }

        fputs(",\"dsl_dataset_bonus\":", fp);
        if (!encrypted_bonus && doi.doi_bonus_type == DMU_OT_DSL_DATASET) {
            vz_write_dsl_dataset_bonus_json(fp, os->os_spa, bonus, bsize);
        } else {
            fputs("null", fp);
        }

        fputs(",\"sa_bonus\":", fp);
        if (!encrypted_bonus && doi.doi_bonus_type == DMU_OT_SA) {
            vz_write_sa_bonus_json(fp, os, obj_id, bonus, bsize);
        } else {
            fputs("null", fp);
        }

        fputs(",\"bonus_hex\":", fp);
        if (!encrypted_bonus && bonus != NULL && bsize > 0) {
            size_t dump_len = bsize > 512 ? 512 : bsize;
            vz_json_write_hex_str(fp, (const uint8_t *)bonus, dump_len);
        } else {
            fputs("null", fp);
        }

        fputs(",\"payload\":", fp);
        vz_write_object_payload_json(fp, os, dmu_objset_id(os), obj_id, &doi,
            is_encrypted_data, encrypted_bonus ? NULL : bonus,
            encrypted_bonus ? 0 : bsize);
    }

    fputc('}', fp);

    if (db != NULL)
        dmu_buf_rele(db, FTAG);
    if (dnode_held)
        dnode_rele(dn, FTAG);

    return (0);
}

int
vz_objset_list_objects_json(
    vz_spa_t *handle,
    uint64_t objset_id,
    uint8_t has_after,
    uint64_t after_obj,
    uint32_t limit,
    const char *type_filter,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || out_json == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid spa handle or out_json");
        return (EINVAL);
    }
    *out_json = NULL;
    if (json_len != NULL)
        *json_len = 0;

    if (limit == 0)
        limit = 100;
    if (limit > 1000)
        limit = 1000;

    boolean_t has_filter = (type_filter != NULL && type_filter[0] != '\0');

    vz_os_handle_t osh;
    int err = vz_open_objset(handle->spa, objset_id, &osh, err_buf, err_buf_len);
    if (err != 0)
        return (err);

    char *buf = NULL;
    size_t len = 0;
    FILE *fp = open_memstream(&buf, &len);
    if (fp == NULL) {
        vz_close_objset(&osh);
        vz_set_err(err_buf, err_buf_len, "open_memstream failed");
        return (ENOMEM);
    }

    fputs("{\"objset\":", fp);
    vz_write_objset_summary_json(fp, handle->spa, osh.os, objset_id);

    /* Special objects (only emitted on first page when !has_after) */
    fputs(",\"special_objects\":[", fp);
    if (!has_after && !BP_IS_HOLE(osh.os->os_rootbp)) {
        static const uint64_t specials[4] = {
            DMU_PROJECTUSED_OBJECT,
            DMU_GROUPUSED_OBJECT,
            DMU_USERUSED_OBJECT,
            DMU_META_DNODE_OBJECT
        };
        boolean_t first_sp = B_TRUE;
        for (int i = 0; i < 4; i++) {
            uint64_t sid = specials[i];
            if (!vz_special_object_exists(osh.os, sid))
                continue;
            dmu_object_info_t doi;
            if (sid == DMU_META_DNODE_OBJECT)
                dmu_object_info_from_dnode(DMU_META_DNODE(osh.os), &doi);
            else if (sid == DMU_USERUSED_OBJECT)
                dmu_object_info_from_dnode(DMU_USERUSED_DNODE(osh.os), &doi);
            else if (sid == DMU_GROUPUSED_OBJECT)
                dmu_object_info_from_dnode(DMU_GROUPUSED_DNODE(osh.os), &doi);
            else
                dmu_object_info_from_dnode(DMU_PROJECTUSED_DNODE(osh.os), &doi);

            if (has_filter && !vz_str_contains_ci(vz_ot_name(doi.doi_type), type_filter))
                continue;

            if (!first_sp) fputc(',', fp);
            first_sp = B_FALSE;
            (void) vz_write_dnode_json(fp, osh.os, sid, B_FALSE, NULL, 0);
        }
    }

    fputs("],\"objects\":[", fp);

    uint64_t cursor = has_after ? after_obj : 0;
    uint32_t collected = 0;
    uint32_t scanned = 0;
    uint64_t last_seen = cursor;
    boolean_t has_more = B_FALSE;
    const uint32_t max_scan = has_filter ? 50000 : (limit + 1);

    if (!BP_IS_HOLE(osh.os->os_rootbp)) {
        uint64_t obj = cursor;
        while (dmu_object_next(osh.os, &obj, B_FALSE, 0) == 0) {
            scanned++;
            if (has_filter) {
                dmu_object_info_t doi;
                if (dmu_object_info(osh.os, obj, &doi) != 0)
                    continue;
                if (!vz_str_contains_ci(vz_ot_name(doi.doi_type), type_filter)) {
                    last_seen = obj;
                    if (scanned >= max_scan) {
                        has_more = B_TRUE;
                        break;
                    }
                    continue;
                }
            }

            if (collected >= limit) {
                has_more = B_TRUE;
                break;
            }

            if (collected > 0)
                fputc(',', fp);
            if (vz_write_dnode_json(fp, osh.os, obj, B_FALSE, NULL, 0) == 0) {
                collected++;
                last_seen = obj;
            }
        }
    }

    fputs("],\"next_cursor\":", fp);
    if (has_more) {
        fprintf(fp, "\"%" PRIu64 "\"", last_seen);
    } else {
        fputs("null", fp);
    }

    fprintf(fp, ",\"has_more\":%s,\"scanned\":%u,\"type_filter\":",
        has_more ? "true" : "false", scanned);
    if (has_filter)
        vz_json_write_escaped_str(fp, type_filter);
    else
        fputs("null", fp);
    fputc('}', fp);

    fclose(fp);
    vz_close_objset(&osh);

    *out_json = buf;
    if (json_len != NULL)
        *json_len = (int)len;
    return (0);
}

int
vz_objset_get_object_json(
    vz_spa_t *handle,
    uint64_t objset_id,
    uint64_t obj_id,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || out_json == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid spa handle or out_json");
        return (EINVAL);
    }
    *out_json = NULL;
    if (json_len != NULL)
        *json_len = 0;

    vz_os_handle_t osh;
    int err = vz_open_objset(handle->spa, objset_id, &osh, err_buf, err_buf_len);
    if (err != 0)
        return (err);

    char *buf = NULL;
    size_t len = 0;
    FILE *fp = open_memstream(&buf, &len);
    if (fp == NULL) {
        vz_close_objset(&osh);
        vz_set_err(err_buf, err_buf_len, "open_memstream failed");
        return (ENOMEM);
    }

    fputs("{\"objset\":", fp);
    vz_write_objset_summary_json(fp, handle->spa, osh.os, objset_id);
    fputs(",\"object\":", fp);

    err = vz_write_dnode_json(fp, osh.os, obj_id, B_TRUE, err_buf, err_buf_len);
    if (err != 0) {
        fclose(fp);
        free(buf);
        vz_close_objset(&osh);
        return (err);
    }

    fputc('}', fp);
    fclose(fp);
    vz_close_objset(&osh);

    *out_json = buf;
    if (json_len != NULL)
        *json_len = (int)len;
    return (0);
}

typedef struct vz_path_step {
    char *name;
    uint64_t object_id;
    const char *dirent_type;
    const char *type_name;
} vz_path_step_t;

int
vz_objset_resolve_path_json(
    vz_spa_t *handle,
    uint64_t objset_id,
    const char *posix_path,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || posix_path == NULL || out_json == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid arguments to resolve_path");
        return (EINVAL);
    }
    *out_json = NULL;
    if (json_len != NULL)
        *json_len = 0;

    vz_os_handle_t osh;
    int err = vz_open_objset(handle->spa, objset_id, &osh, err_buf, err_buf_len);
    if (err != 0)
        return (err);

    if (objset_id == DMU_META_OBJSET || osh.mode == VZ_OS_MOS || osh.os->os_phys == NULL) {
        vz_close_objset(&osh);
        vz_set_err(err_buf, err_buf_len,
            "objset %" PRIu64 " is META (MOS); POSIX path resolution requires a ZPL dataset",
            objset_id);
        return (EINVAL);
    }

    if (dmu_objset_type(osh.os) != DMU_OST_ZFS) {
        vz_close_objset(&osh);
        vz_set_err(err_buf, err_buf_len,
            "objset %" PRIu64 " is type '%s' (POSIX path resolution requires ZPL)",
            objset_id, vz_ost_name(dmu_objset_type(osh.os)));
        return (EINVAL);
    }

    if (osh.os->os_encrypted) {
        vz_close_objset(&osh);
        vz_set_err(err_buf, err_buf_len,
            "objset %" PRIu64 " is encrypted; cannot resolve paths without decryption key",
            objset_id);
        return (EACCES);
    }

    uint64_t root_obj = 0;
    err = zap_lookup(osh.os, MASTER_NODE_OBJ, ZFS_ROOT_OBJ, 8, 1, &root_obj);
    if (err != 0) {
        vz_close_objset(&osh);
        vz_set_err(err_buf, err_buf_len,
            "failed to lookup ZFS root znode in MASTER_NODE_OBJ: %s (%d)",
            strerror(err), err);
        return (err);
    }

    dmu_object_info_t root_doi;
    memset(&root_doi, 0, sizeof (root_doi));
    (void) dmu_object_info(osh.os, root_obj, &root_doi);

    vz_path_step_t *steps = NULL;
    size_t step_count = 0;
    size_t step_cap = 8;
    steps = calloc(step_cap, sizeof (*steps));
    if (steps == NULL) {
        vz_close_objset(&osh);
        vz_set_err(err_buf, err_buf_len, "out of memory");
        return (ENOMEM);
    }

    steps[0].name = strdup("/");
    steps[0].object_id = root_obj;
    steps[0].dirent_type = "Directory";
    steps[0].type_name = vz_ot_name(root_doi.doi_type);
    step_count = 1;

    char *path_copy = strdup(posix_path);
    if (path_copy == NULL) {
        free(steps[0].name);
        free(steps);
        vz_close_objset(&osh);
        vz_set_err(err_buf, err_buf_len, "out of memory");
        return (ENOMEM);
    }

    uint64_t cur_obj = root_obj;
    dmu_object_type_t cur_type = root_doi.doi_type;
    char norm_path[4096];
    norm_path[0] = '\0';

    char *saveptr = NULL;
    char *tok = strtok_r(path_copy, "/", &saveptr);
    while (tok != NULL) {
        if (strcmp(tok, ".") == 0 || tok[0] == '\0') {
            tok = strtok_r(NULL, "/", &saveptr);
            continue;
        }

        if (cur_type != DMU_OT_DIRECTORY_CONTENTS) {
            vz_set_err(err_buf, err_buf_len,
                "cannot traverse '%s': object %" PRIu64 " is '%s', not a directory",
                tok, cur_obj, vz_ot_name(cur_type));
            err = ENOTDIR;
            goto fail;
        }

        uint64_t dirent = 0;
        err = zap_lookup(osh.os, cur_obj, tok, 8, 1, &dirent);
        if (err != 0) {
            vz_set_err(err_buf, err_buf_len,
                "path component '%s' not found in directory object %" PRIu64 ": %s (%d)",
                tok, cur_obj, strerror(err), err);
            goto fail;
        }

        uint64_t child_obj = ZFS_DIRENT_OBJ(dirent);
        uint64_t dtype = ZFS_DIRENT_TYPE(dirent);

        dmu_object_info_t doi;
        err = dmu_object_info(osh.os, child_obj, &doi);
        if (err != 0) {
            vz_set_err(err_buf, err_buf_len,
                "failed to stat resolved object %" PRIu64 ": %s (%d)",
                child_obj, strerror(err), err);
            goto fail;
        }

        if (step_count == step_cap) {
            size_t new_cap = step_cap * 2;
            vz_path_step_t *next = realloc(steps, new_cap * sizeof (*steps));
            if (next == NULL) {
                err = ENOMEM;
                vz_set_err(err_buf, err_buf_len, "out of memory");
                goto fail;
            }
            steps = next;
            step_cap = new_cap;
        }

        steps[step_count].name = strdup(tok);
        steps[step_count].object_id = child_obj;
        steps[step_count].dirent_type = vz_dirent_type_name(dtype);
        steps[step_count].type_name = vz_ot_name(doi.doi_type);
        step_count++;

        size_t cur_len = strlen(norm_path);
        (void) snprintf(norm_path + cur_len, sizeof (norm_path) - cur_len, "/%s", tok);

        cur_obj = child_obj;
        cur_type = doi.doi_type;
        tok = strtok_r(NULL, "/", &saveptr);
    }

    if (norm_path[0] == '\0') {
        (void) snprintf(norm_path, sizeof (norm_path), "/");
    }

    char *buf = NULL;
    size_t len = 0;
    FILE *fp = open_memstream(&buf, &len);
    if (fp == NULL) {
        err = ENOMEM;
        vz_set_err(err_buf, err_buf_len, "open_memstream failed");
        goto fail;
    }

    fputs("{\"objset\":", fp);
    vz_write_objset_summary_json(fp, handle->spa, osh.os, objset_id);
    fputs(",\"input_path\":", fp);
    vz_json_write_escaped_str(fp, posix_path);
    fputs(",\"normalized_path\":", fp);
    vz_json_write_escaped_str(fp, norm_path);
    fprintf(fp, ",\"object_id\":\"%" PRIu64 "\",\"steps\":[", cur_obj);

    for (size_t i = 0; i < step_count; i++) {
        if (i > 0) fputc(',', fp);
        fputs("{\"name\":", fp);
        vz_json_write_escaped_str(fp, steps[i].name);
        fprintf(fp, ",\"object_id\":\"%" PRIu64 "\",\"dirent_type\":",
            steps[i].object_id);
        vz_json_write_escaped_str(fp, steps[i].dirent_type);
        fputs(",\"type_name\":", fp);
        vz_json_write_escaped_str(fp, steps[i].type_name);
        fputc('}', fp);
    }

    fputs("],\"object\":", fp);
    err = vz_write_dnode_json(fp, osh.os, cur_obj, B_TRUE, err_buf, err_buf_len);
    if (err != 0) {
        fclose(fp);
        free(buf);
        goto fail;
    }

    fputc('}', fp);
    fclose(fp);

    free(path_copy);
    for (size_t i = 0; i < step_count; i++)
        free(steps[i].name);
    free(steps);
    vz_close_objset(&osh);

    *out_json = buf;
    if (json_len != NULL)
        *json_len = (int)len;
    return (0);

fail:
    free(path_copy);
    for (size_t i = 0; i < step_count; i++)
        free(steps[i].name);
    free(steps);
    vz_close_objset(&osh);
    return (err);
}
