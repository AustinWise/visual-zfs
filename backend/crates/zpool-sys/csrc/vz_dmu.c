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
#include <sys/sa.h>
#include <sys/zfs_znode.h>
#include <sys/zio_checksum.h>
#include <sys/zio_compress.h>

typedef enum vz_os_mode {
    VZ_OS_MOS = 0,
    VZ_OS_OWNED = 1,
    VZ_OS_HELD = 2
} vz_os_mode_t;

typedef struct vz_os_handle {
    objset_t *os;
    dsl_dataset_t *ds;
    vz_os_mode_t mode;
} vz_os_handle_t;

static const char *const VZ_OS_TAG = "vz_objset";

static int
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

static void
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

static boolean_t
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
            const uint8_t *bytes = (const uint8_t *)bonus;
            fputc('"', fp);
            for (size_t i = 0; i < dump_len; i++) {
                fprintf(fp, "%02x", bytes[i]);
            }
            fputc('"', fp);
        } else {
            fputs("null", fp);
        }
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

static const char *
vz_dirent_type_name(uint64_t dtype)
{
    switch (dtype) {
    case 1:  return ("FIFO");
    case 2:  return ("Character Device");
    case 4:  return ("Directory");
    case 6:  return ("Block Device");
    case 8:  return ("Regular File");
    case 10: return ("Symbolic Link");
    case 12: return ("Socket");
    case 14: return ("Whiteout");
    default: return ("Unknown");
    }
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
