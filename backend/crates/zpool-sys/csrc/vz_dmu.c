#define _GNU_SOURCE
#include "vz_internal.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || out_json == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid spa handle or out_json");
        return (EINVAL);
    }
    *out_json = NULL;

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
    return (0);
}

int
vz_objset_get_object_json(
    vz_spa_t *handle,
    uint64_t objset_id,
    uint64_t obj_id,
    char **out_json,
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || out_json == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid spa handle or out_json");
        return (EINVAL);
    }
    *out_json = NULL;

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
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || posix_path == NULL || out_json == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid arguments to resolve_path");
        return (EINVAL);
    }
    *out_json = NULL;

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
    return (0);

fail:
    free(path_copy);
    for (size_t i = 0; i < step_count; i++)
        free(steps[i].name);
    free(steps);
    vz_close_objset(&osh);
    return (err);
}
