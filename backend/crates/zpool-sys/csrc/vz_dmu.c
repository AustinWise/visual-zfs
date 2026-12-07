#define _GNU_SOURCE
#include "vz_internal.h"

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
#include <sys/zfs_fuid.h>
#include <sys/zfs_sa.h>
#include <sys/zio_checksum.h>
#include <sys/zio_compress.h>

_Static_assert(MASTER_NODE_OBJ == VZ_MASTER_NODE_OBJ, "MASTER_NODE_OBJ mismatch");

static const char VZ_OS_TAG[] = "vz_objset";
static const char VZ_OS_STAT_TAG[] = "vz_objset_stat";
static const char VZ_DN_TAG[] = "vz_dnode_hold";
static const char VZ_BONUS_TAG[] = "vz_bonus_hold";

struct vz_zap_cursor {
    zap_cursor_t zc;
    zap_attribute_t *attr;
};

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

    dsl_pool_config_enter(dp, VZ_OS_TAG);

    /*
     * Guard against internal $ORIGIN datasets: dmu_objset_open_impl()
     * explicitly asserts VERIFY3P(ds->ds_dir, !=, dp->dp_origin_snap->ds_dir).
     */
    if (dp->dp_origin_snap != NULL) {
        dsl_dir_t *origin_dir = dp->dp_origin_snap->ds_dir;
        if (objset_id == dp->dp_origin_snap->ds_object ||
            (origin_dir != NULL &&
             objset_id == dsl_dir_phys(origin_dir)->dd_head_dataset_obj)) {
            dsl_pool_config_exit(dp, VZ_OS_TAG);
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
        dsl_pool_config_exit(dp, VZ_OS_TAG);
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
            dsl_pool_config_exit(dp, VZ_OS_TAG);
            vz_set_err(err_buf, err_buf_len,
                "dataset %" PRIu64 " belongs to internal $ORIGIN and has no objset",
                objset_id);
            return (EINVAL);
        }
        objset_t *os = NULL;
        int os_err = dmu_objset_from_ds(ds, &os);
        if (os_err == 0) {
            dsl_dataset_long_hold(ds, VZ_OS_TAG);
            dsl_pool_config_exit(dp, VZ_OS_TAG);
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
    dsl_pool_config_exit(dp, VZ_OS_TAG);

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

int
vz_objset_open(
    vz_spa_t *handle,
    uint64_t objset_id,
    vz_objset_t **out_os,
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || out_os == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid spa handle or out_os");
        return (EINVAL);
    }
    *out_os = NULL;

    vz_objset_t *wrap = calloc(1, sizeof (*wrap));
    if (wrap == NULL) {
        vz_set_err(err_buf, err_buf_len, "out of memory");
        return (ENOMEM);
    }

    int err = vz_open_objset(handle->spa, objset_id, &wrap->h, err_buf, err_buf_len);
    if (err != 0) {
        free(wrap);
        return (err);
    }

    wrap->spa = handle->spa;
    wrap->objset_id = objset_id;
    *out_os = wrap;
    return (0);
}

void
vz_objset_close(vz_objset_t *os)
{
    if (os == NULL)
        return;
    vz_close_objset(&os->h);
    free(os);
}

uint64_t
vz_objset_id_val(const vz_objset_t *os)
{
    if (os == NULL || os->h.os == NULL)
        return (0);
    return (dmu_objset_id(os->h.os));
}

uint8_t
vz_objset_rootbp_is_hole(const vz_objset_t *os)
{
    if (os == NULL || os->h.os == NULL)
        return (1);
    return (BP_IS_HOLE(os->h.os->os_rootbp) ? 1 : 0);
}

int
vz_objset_check_zpl_path_target(
    const vz_objset_t *wrap,
    uint64_t objset_id,
    char *err_buf,
    size_t err_buf_len)
{
    if (wrap == NULL || wrap->h.os == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid objset handle");
        return (EINVAL);
    }

    objset_t *os = wrap->h.os;
    if (objset_id == DMU_META_OBJSET || wrap->h.mode == VZ_OS_MOS || os->os_phys == NULL) {
        vz_set_err(err_buf, err_buf_len,
            "objset %" PRIu64 " is META (MOS); POSIX path resolution requires a ZPL dataset",
            objset_id);
        return (EINVAL);
    }

    if (dmu_objset_type(os) != DMU_OST_ZFS) {
        vz_set_err(err_buf, err_buf_len,
            "objset %" PRIu64 " is type '%s' (POSIX path resolution requires ZPL)",
            objset_id, vz_ost_name((uint32_t)dmu_objset_type(os)));
        return (EINVAL);
    }

    if (os->os_encrypted) {
        vz_set_err(err_buf, err_buf_len,
            "objset %" PRIu64 " is encrypted; cannot resolve paths without decryption key",
            objset_id);
        return (EACCES);
    }

    return (0);
}

uint8_t
vz_is_directory_object_type(uint32_t type_id)
{
    return ((dmu_object_type_t)type_id == DMU_OT_DIRECTORY_CONTENTS ? 1 : 0);
}

void
vz_objset_get_summary(
    vz_spa_t *handle,
    const vz_objset_t *wrap,
    uint64_t objset_id,
    vz_objset_summary_t *out)
{
    memset(out, 0, sizeof (*out));
    if (handle == NULL || handle->spa == NULL || wrap == NULL || wrap->h.os == NULL)
        return;

    spa_t *spa = handle->spa;
    objset_t *os = wrap->h.os;
    dsl_pool_t *dp = spa_get_dsl(spa);
    dmu_objset_stats_t dds;
    memset(&dds, 0, sizeof (dds));

    dsl_pool_config_enter(dp, VZ_OS_STAT_TAG);
    dmu_objset_fast_stat(os, &dds);
    dsl_pool_config_exit(dp, VZ_OS_STAT_TAG);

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

    out->id = objset_id;
    (void) snprintf(out->name, sizeof (out->name), "%s",
        osname[0] != '\0' ? osname : (is_mos ? "mos" : ""));
    (void) snprintf(out->objset_type, sizeof (out->objset_type), "%s",
        vz_ost_name((uint32_t)dds.dds_type));

    out->is_mos = is_mos ? 1 : 0;
    out->is_snapshot = is_snap ? 1 : 0;
    out->inconsistent = dds.dds_inconsistent ? 1 : 0;
    out->encrypted = os->os_encrypted ? 1 : 0;
    out->creation_txg = cr_txg;
    out->referenced_bytes = refdbytes;
    out->used_objects = usedobjs;

    if (!is_mos && dir_obj != 0) {
        out->has_dir_obj = 1;
        out->dir_obj = dir_obj;
    }
    if (has_root_znode) {
        out->has_root_znode = 1;
        out->root_znode_obj = root_znode_obj;
    }
    if (is_mos) {
        out->mos_root_dir_obj = dp->dp_root_dir_obj;
        out->mos_dir_obj = dp->dp_mos_dir != NULL ? dp->dp_mos_dir->dd_object : 0;
        out->free_dir_obj = dp->dp_free_dir != NULL ? dp->dp_free_dir->dd_object : 0;
        out->origin_snap_obj = dp->dp_origin_snap != NULL ? dp->dp_origin_snap->ds_object : 0;
    }

    vz_decode_blkptr(os->os_rootbp, &out->rootbp);
}

int
vz_objset_next_object(const vz_objset_t *wrap, uint64_t *obj_id)
{
    if (wrap == NULL || wrap->h.os == NULL || obj_id == NULL)
        return (EINVAL);
    return (dmu_object_next(wrap->h.os, obj_id, B_FALSE, 0));
}

int
vz_objset_object_type(const vz_objset_t *wrap, uint64_t obj_id, uint32_t *out_type_id)
{
    if (wrap == NULL || wrap->h.os == NULL || out_type_id == NULL)
        return (EINVAL);
    dmu_object_info_t doi;
    int err = dmu_object_info(wrap->h.os, obj_id, &doi);
    if (err != 0)
        return (err);
    *out_type_id = (uint32_t)doi.doi_type;
    return (0);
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

uint8_t
vz_objset_special_exists(const vz_objset_t *wrap, uint64_t obj_id)
{
    if (wrap == NULL || wrap->h.os == NULL)
        return (0);
    return (vz_special_object_exists(wrap->h.os, obj_id) ? 1 : 0);
}

int
vz_objset_special_type(const vz_objset_t *wrap, uint64_t obj_id, uint32_t *out_type_id)
{
    if (wrap == NULL || wrap->h.os == NULL || out_type_id == NULL)
        return (EINVAL);
    objset_t *os = wrap->h.os;
    if (!vz_special_object_exists(os, obj_id))
        return (ENOENT);

    dmu_object_info_t doi;
    if (obj_id == DMU_META_DNODE_OBJECT)
        dmu_object_info_from_dnode(DMU_META_DNODE(os), &doi);
    else if (obj_id == DMU_USERUSED_OBJECT)
        dmu_object_info_from_dnode(DMU_USERUSED_DNODE(os), &doi);
    else if (obj_id == DMU_GROUPUSED_OBJECT)
        dmu_object_info_from_dnode(DMU_GROUPUSED_DNODE(os), &doi);
    else if (obj_id == DMU_PROJECTUSED_OBJECT)
        dmu_object_info_from_dnode(DMU_PROJECTUSED_DNODE(os), &doi);
    else
        return (ENOENT);

    *out_type_id = (uint32_t)doi.doi_type;
    return (0);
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

static boolean_t
vz_is_printable_cstr(const uint8_t *buf, size_t len)
{
    if (len == 0)
        return (B_TRUE);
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

static uint8_t
vz_map_sa_bswap(sa_bswap_type_t bswap)
{
    switch (bswap) {
    case SA_UINT64_ARRAY: return (VZ_SA_BSWAP_UINT64_ARRAY);
    case SA_UINT32_ARRAY: return (VZ_SA_BSWAP_UINT32_ARRAY);
    case SA_UINT16_ARRAY: return (VZ_SA_BSWAP_UINT16_ARRAY);
    case SA_UINT8_ARRAY:  return (VZ_SA_BSWAP_UINT8_ARRAY);
    case SA_ACL:          return (VZ_SA_BSWAP_ACL);
    default:              return (VZ_SA_BSWAP_UNKNOWN);
    }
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
vz_collect_sa_layout_attrs(sa_os_t *sa, sa_idx_tab_t *idx_tab,
    const sa_hdr_phys_t *hdr, size_t buf_size, uint8_t is_spill,
    vz_sa_attr_raw_t **arr_io, size_t *len_io, size_t *cap_io)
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

        if (*len_io == *cap_io) {
            size_t new_cap = (*cap_io == 0) ? 16 : (*cap_io * 2);
            vz_sa_attr_raw_t *next = realloc(*arr_io, new_cap * sizeof (*next));
            if (next == NULL)
                return;
            *arr_io = next;
            *cap_io = new_cap;
        }

        vz_sa_attr_raw_t *dst = &(*arr_io)[(*len_io)++];
        memset(dst, 0, sizeof (*dst));

        uint32_t offset = TOC_OFF(toc);
        uint16_t reg_len = SA_REGISTERED_LEN(sa, attr);
        uint16_t attr_len = SA_ATTR_LEN(sa, idx_tab, attr, hdr);
        sa_bswap_type_t bswap = sa->sa_attr_table[attr].sa_byteswap;
        const char *name = sa->sa_attr_table[attr].sa_name;

        dst->attr_num = (uint16_t)attr;
        dst->offset = offset;
        dst->length = attr_len;
        dst->is_spill = is_spill;
        dst->is_variable = (reg_len == 0) ? 1 : 0;
        dst->bswap_type = vz_map_sa_bswap(bswap);

        if (name != NULL) {
            (void) snprintf(dst->name, sizeof (dst->name), "%s", name);
        } else {
            (void) snprintf(dst->name, sizeof (dst->name), "ATTR_%u", (unsigned)attr);
        }

        if ((size_t)offset <= buf_size) {
            size_t avail = buf_size - (size_t)offset;
            uint16_t safe_len = (uint16_t)(attr_len <= avail ? attr_len : avail);
            const uint8_t *data = (const uint8_t *)hdr + offset;
            dst->safe_len = safe_len;
            dst->data_is_printable = vz_is_printable_cstr(data, safe_len) ? 1 : 0;

            size_t copy_len = safe_len > sizeof (dst->raw_bytes)
                ? sizeof (dst->raw_bytes)
                : safe_len;
            if (copy_len > 0)
                memcpy(dst->raw_bytes, data, copy_len);
            dst->raw_bytes_len = (uint16_t)copy_len;
            dst->raw_truncated = (safe_len > copy_len) ? 1 : 0;
        }
    }
}

static boolean_t
vz_populate_sa_bonus(objset_t *os, uint64_t obj_id, const void *bonus,
    size_t bsize, vz_sa_bonus_t *out)
{
    memset(out, 0, sizeof (*out));
    if (os == NULL || bonus == NULL || bsize < sizeof (sa_hdr_phys_t))
        return (B_FALSE);

    sa_attr_type_t *sa_table = NULL;
    if (vz_ensure_sa_setup(os, &sa_table) != 0 || os->os_sa == NULL ||
        sa_table == NULL) {
        return (B_FALSE);
    }

    const sa_hdr_phys_t *raw_hdr = (const sa_hdr_phys_t *)bonus;
    uint32_t check_magic = raw_hdr->sa_magic;
    uint16_t check_layout_info = raw_hdr->sa_layout_info;
    if (check_magic != SA_MAGIC && check_magic != 0) {
        if (BSWAP_32(check_magic) != SA_MAGIC)
            return (B_FALSE);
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

    if (!layout_ok)
        return (B_FALSE);

    sa_handle_t *hdl = NULL;
    if (sa_handle_get(os, obj_id, NULL, SA_HDL_PRIVATE, &hdl) != 0 ||
        hdl == NULL) {
        return (B_FALSE);
    }

    out->has_uid = (sa_lookup(hdl, sa_table[ZPL_UID], &out->uid, sizeof (out->uid)) == 0) ? 1 : 0;
    out->has_gid = (sa_lookup(hdl, sa_table[ZPL_GID], &out->gid, sizeof (out->gid)) == 0) ? 1 : 0;
    out->has_mode = (sa_lookup(hdl, sa_table[ZPL_MODE], &out->mode, sizeof (out->mode)) == 0) ? 1 : 0;
    out->has_size = (sa_lookup(hdl, sa_table[ZPL_SIZE], &out->size, sizeof (out->size)) == 0) ? 1 : 0;
    out->has_parent = (sa_lookup(hdl, sa_table[ZPL_PARENT], &out->parent, sizeof (out->parent)) == 0) ? 1 : 0;
    out->has_links = (sa_lookup(hdl, sa_table[ZPL_LINKS], &out->links, sizeof (out->links)) == 0) ? 1 : 0;
    out->has_gen = (sa_lookup(hdl, sa_table[ZPL_GEN], &out->gen, sizeof (out->gen)) == 0) ? 1 : 0;
    out->has_pflags = (sa_lookup(hdl, sa_table[ZPL_FLAGS], &out->pflags, sizeof (out->pflags)) == 0) ? 1 : 0;
    out->has_atime = (sa_lookup(hdl, sa_table[ZPL_ATIME], out->atime, sizeof (out->atime)) == 0) ? 1 : 0;
    out->has_mtime = (sa_lookup(hdl, sa_table[ZPL_MTIME], out->mtime, sizeof (out->mtime)) == 0) ? 1 : 0;
    out->has_ctime = (sa_lookup(hdl, sa_table[ZPL_CTIME], out->ctime, sizeof (out->ctime)) == 0) ? 1 : 0;
    out->has_crtime = (sa_lookup(hdl, sa_table[ZPL_CRTIME], out->crtime, sizeof (out->crtime)) == 0) ? 1 : 0;
    out->has_projid = (sa_lookup(hdl, sa_table[ZPL_PROJID], &out->projid, sizeof (out->projid)) == 0) ? 1 : 0;
    out->has_xattr = (sa_lookup(hdl, sa_table[ZPL_XATTR], &out->xattr, sizeof (out->xattr)) == 0) ? 1 : 0;
    out->has_rdev = (sa_lookup(hdl, sa_table[ZPL_RDEV], &out->rdev, sizeof (out->rdev)) == 0) ? 1 : 0;
    out->has_dacl_count = (sa_lookup(hdl, sa_table[ZPL_DACL_COUNT], &out->dacl_count, sizeof (out->dacl_count)) == 0) ? 1 : 0;

    int symlink_len = 0;
    if (sa_size(hdl, sa_table[ZPL_SYMLINK], &symlink_len) == 0 &&
        symlink_len > 0 && symlink_len < MAXPATHLEN * 2) {
        char *sym = malloc((size_t)symlink_len + 1);
        if (sym != NULL) {
            if (sa_lookup(hdl, sa_table[ZPL_SYMLINK], sym, (uint32_t)symlink_len) == 0) {
                sym[symlink_len] = '\0';
                out->symlink_target = sym;
            } else {
                free(sym);
            }
        }
    }

    int scanstamp_len = 0;
    if (sa_size(hdl, sa_table[ZPL_SCANSTAMP], &scanstamp_len) == 0 &&
        scanstamp_len > 0 && scanstamp_len <= (int)sizeof (out->scanstamp)) {
        if (sa_lookup(hdl, sa_table[ZPL_SCANSTAMP], out->scanstamp,
            (uint32_t)scanstamp_len) == 0) {
            out->has_scanstamp = 1;
            out->scanstamp_len = (uint8_t)scanstamp_len;
        }
    }

    int sa_xattr_size = 0;
    if (sa_size(hdl, sa_table[ZPL_DXATTR], &sa_xattr_size) == 0 &&
        sa_xattr_size > 0 && sa_xattr_size <= (1 << 20)) {
        char *packed = malloc((size_t)sa_xattr_size);
        if (packed != NULL) {
            if (sa_lookup(hdl, sa_table[ZPL_DXATTR], packed,
                (uint32_t)sa_xattr_size) == 0) {
                if (nvlist_unpack(packed, (size_t)sa_xattr_size,
                    &out->dxattr_nvl, 0) == 0 && out->dxattr_nvl != NULL) {
                    out->sa_xattr_bytes = (uint32_t)sa_xattr_size;
                }
            }
            free(packed);
        }
    }

    if ((out->has_uid && FUID_INDEX(out->uid) != 0) ||
        (out->has_gid && FUID_INDEX(out->gid) != 0)) {
        uint64_t fuid_obj = 0;
        if (zap_lookup(os, MASTER_NODE_OBJ, ZFS_FUID_TABLES, 8, 1,
            &fuid_obj) == 0 && fuid_obj != 0) {
            avl_tree_t idx_tree, domain_tree;
            zfs_fuid_avl_tree_create(&idx_tree, &domain_tree);
            (void) zfs_fuid_table_load(os, fuid_obj, &idx_tree, &domain_tree);
            if (out->has_uid && FUID_INDEX(out->uid) != 0) {
                const char *dom = zfs_fuid_idx_domain(&idx_tree,
                    (uint32_t)FUID_INDEX(out->uid));
                (void) snprintf(out->uid_fuid, sizeof (out->uid_fuid), "%s-%u",
                    dom != NULL ? dom : "unknown", (unsigned)FUID_RID(out->uid));
                out->has_uid_fuid = 1;
            }
            if (out->has_gid && FUID_INDEX(out->gid) != 0) {
                const char *dom = zfs_fuid_idx_domain(&idx_tree,
                    (uint32_t)FUID_INDEX(out->gid));
                (void) snprintf(out->gid_fuid, sizeof (out->gid_fuid), "%s-%u",
                    dom != NULL ? dom : "unknown", (unsigned)FUID_RID(out->gid));
                out->has_gid_fuid = 1;
            }
            zfs_fuid_table_destroy(&idx_tree, &domain_tree);
        }
    }

    char path_buf[MAXPATHLEN * 2];
    path_buf[0] = '\0';
    uint64_t deleteq_obj = 0;
    if (zap_lookup(os, MASTER_NODE_OBJ, ZFS_UNLINKED_SET, 8, 1,
        &deleteq_obj) == 0) {
        int perr = zfs_obj_to_path(os, obj_id, path_buf, sizeof (path_buf));
        if (perr == 0) {
            out->path = strdup(path_buf);
        } else if (perr == ESTALE) {
            out->on_delete_queue = 1;
        }
    }

    if (hdl->sa_spill == NULL) {
        int pad_sz = 0;
        (void) sa_size(hdl, sa_table[ZPL_PAD], &pad_sz);
    }

    const sa_hdr_phys_t *bhdr = SA_GET_HDR(hdl, SA_BONUS);
    out->magic = bhdr != NULL ? bhdr->sa_magic : 0;
    out->layout_num = bhdr != NULL ? SA_LAYOUT_NUM(bhdr, DMU_OT_SA) : 0;
    out->hdr_size = bhdr != NULL ? (uint32_t)SA_HDR_SIZE(bhdr) : 0;
    out->sa_master_obj = sa->sa_master_obj;
    out->sa_registry_obj = sa->sa_reg_attr_obj;
    out->sa_layouts_obj = sa->sa_layout_attr_obj;

    boolean_t has_spill_sa = (hdl->sa_spill != NULL && hdl->sa_spill_tab != NULL);
    if (has_spill_sa) {
        const sa_hdr_phys_t *shdr = SA_GET_HDR(hdl, SA_SPILL);
        if (shdr != NULL) {
            out->has_spill_sa = 1;
            out->spill_magic = shdr->sa_magic;
            out->spill_layout_num = SA_LAYOUT_NUM(shdr, DMU_OT_SA);
            out->spill_hdr_size = (uint32_t)SA_HDR_SIZE(shdr);
            out->spill_size = hdl->sa_spill->db_size;
        }
    }

    size_t attrs_cap = 0;
    vz_collect_sa_layout_attrs(sa, hdl->sa_bonus_tab, bhdr,
        hdl->sa_bonus != NULL ? hdl->sa_bonus->db_size : bsize,
        0, &out->attrs, &out->attrs_len, &attrs_cap);
    if (out->has_spill_sa) {
        vz_collect_sa_layout_attrs(sa, hdl->sa_spill_tab,
            SA_GET_HDR(hdl, SA_SPILL), hdl->sa_spill->db_size,
            1, &out->attrs, &out->attrs_len, &attrs_cap);
    }

    sa_handle_destroy(hdl);
    return (B_TRUE);
}

static uint8_t
vz_classify_payload(const dmu_object_info_t *doi, boolean_t is_encrypted_data,
    const void *bonus, size_t bsize, uint64_t *out_packed_nvsize)
{
    *out_packed_nvsize = 0;
    if (is_encrypted_data)
        return (VZ_PAYLOAD_ENCRYPTED);

    dmu_object_type_t type = doi->doi_type;
    if (type == DMU_OT_DIRECTORY_CONTENTS)
        return (VZ_PAYLOAD_ZPL_DIR);
    if (type == DMU_OT_SA_ATTR_REGISTRATION)
        return (VZ_PAYLOAD_SA_ATTR_REG);
    if (type == DMU_OT_SA_ATTR_LAYOUTS)
        return (VZ_PAYLOAD_SA_ATTR_LAYOUTS);
    if (DMU_OT_IS_VALID(type) && DMU_OT_BYTESWAP(type) == DMU_BSWAP_ZAP)
        return (VZ_PAYLOAD_ZAP);
    if (type == DMU_OT_PACKED_NVLIST || type == DMU_OT_FUID) {
        uint64_t nvsize = 0;
        if (bonus != NULL && bsize >= sizeof (uint64_t) &&
            (doi->doi_bonus_type == DMU_OT_PACKED_NVLIST_SIZE ||
             doi->doi_bonus_type == DMU_OT_FUID_SIZE)) {
            memcpy(&nvsize, bonus, sizeof (nvsize));
        }
        if (nvsize == 0)
            nvsize = doi->doi_max_offset;
        *out_packed_nvsize = nvsize;
        return (VZ_PAYLOAD_PACKED_NVLIST);
    }
    if (type == DMU_OT_BPOBJ)
        return (VZ_PAYLOAD_BPOBJ);
    if (type == DMU_OT_BPOBJ_SUBOBJ)
        return (VZ_PAYLOAD_BPOBJ_SUBOBJS);
    if (type == DMU_OT_OBJECT_ARRAY)
        return (VZ_PAYLOAD_OBJECT_ARRAY);
    if (type == DMU_OT_UINT64_OTHER ||
        (DMU_OT_IS_VALID(type) && (type & DMU_OT_NEWTYPE) &&
         DMU_OT_BYTESWAP(type) == DMU_BSWAP_UINT64)) {
        return (VZ_PAYLOAD_UINT64_ARRAY);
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
        return (VZ_PAYLOAD_RAW_PREVIEW);
    }
    return (VZ_PAYLOAD_NONE);
}

static int
vz_read_dnode_impl(objset_t *os, uint64_t obj_id, boolean_t detailed,
    vz_dnode_summary_t *out_summary, vz_dnode_detail_t *out_detail,
    char *err_buf, size_t err_buf_len)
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
            err = dnode_hold(os, obj_id, VZ_DN_TAG, &dn);
            if (err != 0) {
                vz_set_err(err_buf, err_buf_len,
                    "dnode_hold(%" PRIu64 ") failed: %s (%d)",
                    obj_id, strerror(err), err);
                return (err);
            }
            dnode_held = B_TRUE;
        } else if (detailed) {
            err = dmu_bonus_hold(os, obj_id, VZ_BONUS_TAG, &db);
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
            err = dnode_hold(os, obj_id, VZ_DN_TAG, &dn);
            if (err != 0) {
                vz_set_err(err_buf, err_buf_len,
                    "dnode_hold(%" PRIu64 ") failed: %s (%d)",
                    obj_id, strerror(err), err);
                return (err);
            }
            dnode_held = B_TRUE;
        }
    }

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

    boolean_t is_metadata = DMU_OT_IS_VALID(doi.doi_type) &&
        DMU_OT_IS_METADATA(doi.doi_type);
    boolean_t is_encrypted_data = os->os_encrypted &&
        DMU_OT_IS_VALID(doi.doi_type) && DMU_OT_IS_ENCRYPTED(doi.doi_type);

    memset(out_summary, 0, sizeof (*out_summary));
    out_summary->id = obj_id;
    out_summary->type_id = (uint32_t)doi.doi_type;
    out_summary->bonus_type_id = (uint32_t)doi.doi_bonus_type;
    out_summary->metadata_block_size = doi.doi_metadata_block_size;
    out_summary->data_block_size = doi.doi_data_block_size;
    out_summary->is_metadata = is_metadata ? 1 : 0;
    out_summary->is_encrypted = is_encrypted_data ? 1 : 0;
    out_summary->indirection = (uint8_t)doi.doi_indirection;
    out_summary->indblkshift = indblkshift;
    out_summary->extra_slots = extra_slots;
    out_summary->checksum_id = (uint8_t)doi.doi_checksum;
    out_summary->effective_checksum_id = (doi.doi_checksum == ZIO_CHECKSUM_INHERIT)
        ? (uint8_t)os->os_checksum
        : (uint8_t)doi.doi_checksum;
    out_summary->compress_id = (uint8_t)doi.doi_compress;
    out_summary->effective_compress_id = (doi.doi_compress == ZIO_COMPRESS_INHERIT)
        ? (uint8_t)os->os_compress
        : (uint8_t)doi.doi_compress;
    out_summary->nblkptr = nblkptr;
    out_summary->flags = dn_flags;
    out_summary->has_spill = has_spill ? 1 : 0;
    out_summary->encrypted_bonus = encrypted_bonus ? 1 : 0;
    out_summary->bonus_size = doi.doi_bonus_size;
    out_summary->dnode_size = doi.doi_dnodesize;
    out_summary->dsize = dsize;
    out_summary->used_bytes = dn_used;
    out_summary->lsize = doi.doi_max_offset;
    out_summary->fill_count = doi.doi_fill_count;
    out_summary->percent_full = percent_full;
    out_summary->max_blkid = max_blkid;
    out_summary->min_birth_txg = min_birth;
    out_summary->max_birth_txg = max_birth;

    if (detailed && out_detail != NULL) {
        out_detail->summary = *out_summary;

        if (dnp != NULL) {
            uint8_t cnt = nblkptr > 3 ? 3 : nblkptr;
            out_detail->blkptr_count = cnt;
            for (uint8_t i = 0; i < cnt; i++) {
                vz_decode_blkptr(&dnp->dn_blkptr[i], &out_detail->blkptrs[i]);
            }
            if (has_spill) {
                out_detail->has_spill_blkptr = 1;
                vz_decode_blkptr(DN_SPILL_BLKPTR(dnp), &out_detail->spill_blkptr);
            }
        }

        if (!encrypted_bonus && doi.doi_bonus_type == DMU_OT_DSL_DIR &&
            bonus != NULL && bsize >= sizeof (dsl_dir_phys_t)) {
            const dsl_dir_phys_t *dd = (const dsl_dir_phys_t *)bonus;
            out_detail->has_dsl_dir_bonus = 1;
            out_detail->dsl_dir_bonus.creation_time = dd->dd_creation_time;
            out_detail->dsl_dir_bonus.head_dataset_obj = dd->dd_head_dataset_obj;
            out_detail->dsl_dir_bonus.head_has_objset =
                (dd->dd_head_dataset_obj != 0 && !vz_is_origin_dir_obj(os->os_spa, obj_id))
                ? 1 : 0;
            out_detail->dsl_dir_bonus.parent_dir_obj = dd->dd_parent_obj;
            out_detail->dsl_dir_bonus.origin_obj = dd->dd_origin_obj;
            out_detail->dsl_dir_bonus.child_dir_zapobj = dd->dd_child_dir_zapobj;
            out_detail->dsl_dir_bonus.used_bytes = dd->dd_used_bytes;
            out_detail->dsl_dir_bonus.compressed_bytes = dd->dd_compressed_bytes;
            out_detail->dsl_dir_bonus.uncompressed_bytes = dd->dd_uncompressed_bytes;
            out_detail->dsl_dir_bonus.quota = dd->dd_quota;
            out_detail->dsl_dir_bonus.reserved = dd->dd_reserved;
            out_detail->dsl_dir_bonus.props_zapobj = dd->dd_props_zapobj;
            out_detail->dsl_dir_bonus.deleg_zapobj = dd->dd_deleg_zapobj;
            out_detail->dsl_dir_bonus.flags = dd->dd_flags;
            out_detail->dsl_dir_bonus.clones_obj = dd->dd_clones;
            out_detail->dsl_dir_bonus.used_head = dd->dd_used_breakdown[DD_USED_HEAD];
            out_detail->dsl_dir_bonus.used_snap = dd->dd_used_breakdown[DD_USED_SNAP];
            out_detail->dsl_dir_bonus.used_child = dd->dd_used_breakdown[DD_USED_CHILD];
            out_detail->dsl_dir_bonus.used_child_rsrv = dd->dd_used_breakdown[DD_USED_CHILD_RSRV];
            out_detail->dsl_dir_bonus.used_refrsrv = dd->dd_used_breakdown[DD_USED_REFRSRV];
        }

        if (!encrypted_bonus && doi.doi_bonus_type == DMU_OT_DSL_DATASET &&
            bonus != NULL && bsize >= sizeof (dsl_dataset_phys_t)) {
            const dsl_dataset_phys_t *ds = (const dsl_dataset_phys_t *)bonus;
            out_detail->has_dsl_dataset_bonus = 1;
            out_detail->dsl_dataset_bonus.has_objset =
                (!vz_is_origin_dir_obj(os->os_spa, ds->ds_dir_obj) &&
                 !BP_IS_HOLE(&ds->ds_bp)) ? 1 : 0;
            out_detail->dsl_dataset_bonus.dir_obj = ds->ds_dir_obj;
            out_detail->dsl_dataset_bonus.prev_snap_obj = ds->ds_prev_snap_obj;
            out_detail->dsl_dataset_bonus.prev_snap_txg = ds->ds_prev_snap_txg;
            out_detail->dsl_dataset_bonus.next_snap_obj = ds->ds_next_snap_obj;
            out_detail->dsl_dataset_bonus.snapnames_zapobj = ds->ds_snapnames_zapobj;
            out_detail->dsl_dataset_bonus.num_children = ds->ds_num_children;
            out_detail->dsl_dataset_bonus.userrefs_obj = ds->ds_userrefs_obj;
            out_detail->dsl_dataset_bonus.creation_time = ds->ds_creation_time;
            out_detail->dsl_dataset_bonus.creation_txg = ds->ds_creation_txg;
            out_detail->dsl_dataset_bonus.deadlist_obj = ds->ds_deadlist_obj;
            out_detail->dsl_dataset_bonus.referenced_bytes = ds->ds_referenced_bytes;
            out_detail->dsl_dataset_bonus.compressed_bytes = ds->ds_compressed_bytes;
            out_detail->dsl_dataset_bonus.uncompressed_bytes = ds->ds_uncompressed_bytes;
            out_detail->dsl_dataset_bonus.unique_bytes = ds->ds_unique_bytes;
            out_detail->dsl_dataset_bonus.fsid_guid = ds->ds_fsid_guid;
            out_detail->dsl_dataset_bonus.guid = ds->ds_guid;
            out_detail->dsl_dataset_bonus.flags = ds->ds_flags;
            out_detail->dsl_dataset_bonus.next_clones_obj = ds->ds_next_clones_obj;
            out_detail->dsl_dataset_bonus.props_obj = ds->ds_props_obj;
            vz_decode_blkptr(&ds->ds_bp, &out_detail->dsl_dataset_bonus.bp);
        }

        if (!encrypted_bonus && doi.doi_bonus_type == DMU_OT_SA) {
            if (vz_populate_sa_bonus(os, obj_id, bonus, bsize,
                &out_detail->sa_bonus)) {
                out_detail->has_sa_bonus = 1;
            }
        }

        if (!encrypted_bonus && bonus != NULL && bsize > 0) {
            out_detail->bonus_raw = malloc(bsize);
            if (out_detail->bonus_raw != NULL) {
                memcpy(out_detail->bonus_raw, bonus, bsize);
                out_detail->bonus_raw_len = bsize;
            }
        }

        out_detail->payload_kind = vz_classify_payload(
            &doi, is_encrypted_data,
            encrypted_bonus ? NULL : bonus,
            encrypted_bonus ? 0 : bsize,
            &out_detail->packed_nvlist_size);
    }

    if (db != NULL)
        dmu_buf_rele(db, VZ_BONUS_TAG);
    if (dnode_held)
        dnode_rele(dn, VZ_DN_TAG);

    return (0);
}

int
vz_dnode_get_summary(
    const vz_objset_t *wrap,
    uint64_t obj_id,
    vz_dnode_summary_t *out,
    char *err_buf,
    size_t err_buf_len)
{
    if (wrap == NULL || wrap->h.os == NULL || out == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid objset or out pointer");
        return (EINVAL);
    }
    return (vz_read_dnode_impl(wrap->h.os, obj_id, B_FALSE, out, NULL,
        err_buf, err_buf_len));
}

int
vz_dnode_get_detail(
    const vz_objset_t *wrap,
    uint64_t obj_id,
    vz_dnode_detail_t *out,
    char *err_buf,
    size_t err_buf_len)
{
    if (wrap == NULL || wrap->h.os == NULL || out == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid objset or out pointer");
        return (EINVAL);
    }
    memset(out, 0, sizeof (*out));
    vz_dnode_summary_t sum;
    return (vz_read_dnode_impl(wrap->h.os, obj_id, B_TRUE, &sum, out,
        err_buf, err_buf_len));
}

void
vz_dnode_detail_free(vz_dnode_detail_t *detail)
{
    if (detail == NULL)
        return;

    free(detail->bonus_raw);
    detail->bonus_raw = NULL;
    detail->bonus_raw_len = 0;

    free(detail->sa_bonus.path);
    detail->sa_bonus.path = NULL;
    free(detail->sa_bonus.symlink_target);
    detail->sa_bonus.symlink_target = NULL;
    if (detail->sa_bonus.dxattr_nvl != NULL) {
        nvlist_free(detail->sa_bonus.dxattr_nvl);
        detail->sa_bonus.dxattr_nvl = NULL;
    }
    free(detail->sa_bonus.attrs);
    detail->sa_bonus.attrs = NULL;
    detail->sa_bonus.attrs_len = 0;
}

int
vz_zap_get_stats(const vz_objset_t *wrap, uint64_t obj_id, vz_zap_stats_t *out)
{
    memset(out, 0, sizeof (*out));
    if (wrap == NULL || wrap->h.os == NULL)
        return (EINVAL);

    zap_stats_t zs;
    memset(&zs, 0, sizeof (zs));
    int err = zap_get_stats(wrap->h.os, obj_id, &zs);
    if (err != 0)
        return (err);

    out->is_microzap = (zs.zs_ptrtbl_len == 0) ? 1 : 0;
    out->block_size = zs.zs_blocksize;
    out->num_entries = zs.zs_num_entries;
    out->num_leafs = zs.zs_num_leafs;
    out->num_blocks = zs.zs_num_blocks;
    out->ptrtbl_len = zs.zs_ptrtbl_len;
    out->ptrtbl_zt_blk = zs.zs_ptrtbl_zt_blk;
    out->ptrtbl_zt_numblks = zs.zs_ptrtbl_zt_numblks;
    out->ptrtbl_zt_shift = zs.zs_ptrtbl_zt_shift;
    out->block_type = zs.zs_block_type;
    out->magic = zs.zs_magic;
    out->salt = zs.zs_salt;
    return (0);
}

int
vz_zap_lookup_u64(
    const vz_objset_t *wrap,
    uint64_t obj_id,
    const char *name,
    uint64_t *out_val)
{
    if (wrap == NULL || wrap->h.os == NULL || name == NULL || out_val == NULL)
        return (EINVAL);
    *out_val = 0;
    return (zap_lookup(wrap->h.os, obj_id, name, sizeof (uint64_t), 1, out_val));
}

vz_zap_cursor_t *
vz_zap_cursor_open(const vz_objset_t *wrap, uint64_t obj_id)
{
    if (wrap == NULL || wrap->h.os == NULL || obj_id == 0)
        return (NULL);

    vz_zap_cursor_t *cur = calloc(1, sizeof (*cur));
    if (cur == NULL)
        return (NULL);

    cur->attr = zap_attribute_long_alloc();
    if (cur->attr == NULL) {
        free(cur);
        return (NULL);
    }

    zap_cursor_init(&cur->zc, wrap->h.os, obj_id);
    return (cur);
}

int
vz_zap_cursor_next(vz_zap_cursor_t *cur, vz_zap_attr_t *out)
{
    memset(out, 0, sizeof (*out));
    if (cur == NULL || cur->attr == NULL)
        return (EINVAL);

    int err = zap_cursor_retrieve(&cur->zc, cur->attr);
    if (err != 0)
        return (err);

    boolean_t key64 = (cur->zc.zc_zap != NULL &&
        (zap_getflags(cur->zc.zc_zap) & ZAP_FLAG_UINT64_KEY))
        ? B_TRUE : B_FALSE;

    out->is_uint64_key = key64 ? 1 : 0;
    if (key64) {
        memcpy(&out->uint64_key, cur->attr->za_name, sizeof (uint64_t));
        out->name = NULL;
    } else {
        out->name = cur->attr->za_name;
    }
    out->integer_length = (uint8_t)cur->attr->za_integer_length;
    out->num_integers = cur->attr->za_num_integers;
    out->first_integer = cur->attr->za_first_integer;

    zap_cursor_advance(&cur->zc);
    return (0);
}

void
vz_zap_cursor_close(vz_zap_cursor_t *cur)
{
    if (cur == NULL)
        return;
    zap_cursor_fini(&cur->zc);
    if (cur->attr != NULL)
        zap_attribute_free(cur->attr);
    free(cur);
}

int
vz_zap_lookup_bytes(
    const vz_objset_t *wrap,
    uint64_t obj_id,
    uint8_t is_uint64_key,
    uint64_t uint64_key,
    const char *name,
    uint8_t integer_length,
    uint64_t num_integers,
    void *out_buf)
{
    if (wrap == NULL || wrap->h.os == NULL || out_buf == NULL)
        return (EINVAL);

    if (is_uint64_key) {
        return (zap_lookup_uint64(wrap->h.os, obj_id, &uint64_key, 1,
            integer_length, num_integers, out_buf));
    }
    if (name == NULL)
        return (EINVAL);
    return (zap_lookup(wrap->h.os, obj_id, name, integer_length,
        num_integers, out_buf));
}

uint8_t
vz_zap_is_binary_key(const char *name)
{
    if (name == NULL)
        return (0);
    if (strcmp(name, DSL_CRYPTO_KEY_MASTER_KEY) == 0 ||
        strcmp(name, DSL_CRYPTO_KEY_HMAC_KEY) == 0 ||
        strcmp(name, DSL_CRYPTO_KEY_IV) == 0 ||
        strcmp(name, DSL_CRYPTO_KEY_MAC) == 0 ||
        strcmp(name, DMU_POOL_CHECKSUM_SALT) == 0) {
        return (1);
    }
    return (0);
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

uint8_t
vz_zap_resolve_link(
    uint32_t dnode_type_id,
    uint64_t objset_id,
    const char *key,
    uint8_t is_uint64_key,
    uint8_t integer_len,
    uint64_t num_integers,
    uint64_t first_val,
    uint64_t *out_link_objset,
    uint64_t *out_link_obj)
{
    if (out_link_objset == NULL || out_link_obj == NULL)
        return (0);
    *out_link_objset = 0;
    *out_link_obj = 0;

    dmu_object_type_t type = (dmu_object_type_t)dnode_type_id;

    if (type == DMU_OT_UNLINKED_SET && !is_uint64_key && key != NULL && key[0] != '\0') {
        char *endp = NULL;
        unsigned long long parsed = strtoull(key, &endp, 10);
        if (endp != key && *endp == '\0' && parsed > 0) {
            *out_link_objset = objset_id;
            *out_link_obj = (uint64_t)parsed;
            return (1);
        }
        return (0);
    }

    if (integer_len != 8 || num_integers != 1 || first_val == 0)
        return (0);

    switch (type) {
    case DMU_OT_OBJECT_DIRECTORY:
        if (!is_uint64_key && vz_is_mos_objdir_ref_key(key)) {
            *out_link_objset = DMU_META_OBJSET;
            *out_link_obj = first_val;
            return (1);
        }
        break;
    case DMU_OT_DSL_DIR_CHILD_MAP:
    case DMU_OT_DSL_DS_SNAP_MAP:
    case DMU_OT_DEADLIST:
    case DMU_OT_DSL_CLONES:
    case DMU_OT_NEXT_CLONES:
        *out_link_objset = DMU_META_OBJSET;
        *out_link_obj = first_val;
        return (1);
    case DMU_OT_MASTER_NODE:
        if (!is_uint64_key && key != NULL && (
            strcmp(key, ZFS_ROOT_OBJ) == 0 ||
            strcmp(key, ZFS_UNLINKED_SET) == 0 ||
            strcmp(key, ZFS_SA_ATTRS) == 0 ||
            strcmp(key, ZFS_FUID_TABLES) == 0 ||
            strcmp(key, ZFS_SHARES_DIR) == 0)) {
            *out_link_objset = objset_id;
            *out_link_obj = first_val;
            return (1);
        }
        break;
    case DMU_OT_SA_MASTER_NODE:
        if (!is_uint64_key && key != NULL && (
            strcmp(key, SA_REGISTRY) == 0 ||
            strcmp(key, SA_LAYOUTS) == 0)) {
            *out_link_objset = objset_id;
            *out_link_obj = first_val;
            return (1);
        }
        break;
    default:
        break;
    }

    return (0);
}

int
vz_dmu_read_bytes(
    const vz_objset_t *wrap,
    uint64_t obj_id,
    uint64_t offset,
    uint64_t size,
    void *out_buf)
{
    if (wrap == NULL || wrap->h.os == NULL || out_buf == NULL)
        return (EINVAL);
    return (dmu_read(wrap->h.os, obj_id, offset, size, out_buf, DMU_READ_NO_PREFETCH));
}

int
vz_read_bpobj(
    const vz_objset_t *wrap,
    uint64_t obj_id,
    uint32_t bonus_type_id,
    uint64_t fill_count,
    uint64_t max_offset,
    const void *bonus,
    size_t bsize,
    vz_bpobj_header_t *out_hdr,
    vz_blkptr_t *out_bps,
    size_t max_bps,
    size_t *out_bps_len)
{
    memset(out_hdr, 0, sizeof (*out_hdr));
    if (out_bps_len != NULL)
        *out_bps_len = 0;
    if (wrap == NULL || wrap->h.os == NULL || out_bps_len == NULL)
        return (EINVAL);

    objset_t *os = wrap->h.os;
    uint64_t num_blkptrs = 0;
    boolean_t has_hdr = B_FALSE;

    if (bonus != NULL && (dmu_object_type_t)bonus_type_id == DMU_OT_BPOBJ_HDR &&
        bsize >= BPOBJ_SIZE_V0) {
        const bpobj_phys_t *bpop = (const bpobj_phys_t *)bonus;
        has_hdr = B_TRUE;
        num_blkptrs = bpop->bpo_num_blkptrs;
        out_hdr->bytes = bpop->bpo_bytes;
        if (bsize >= BPOBJ_SIZE_V1) {
            out_hdr->comp = bpop->bpo_comp;
            out_hdr->uncomp = bpop->bpo_uncomp;
        }
        if (bsize >= BPOBJ_SIZE_V2) {
            out_hdr->subobjs_obj = bpop->bpo_subobjs;
            out_hdr->num_subobjs = bpop->bpo_num_subobjs;
        }
        if (bsize >= sizeof (*bpop)) {
            out_hdr->num_freed = bpop->bpo_num_freed;
        }
    } else if (fill_count > 0 && max_offset >= sizeof (blkptr_t)) {
        num_blkptrs = max_offset / sizeof (blkptr_t);
    }

    out_hdr->has_header = has_hdr ? 1 : 0;
    out_hdr->total_blkptrs = num_blkptrs;
    out_hdr->truncated = (num_blkptrs > max_bps) ? 1 : 0;

    uint64_t read_count = num_blkptrs > max_bps ? max_bps : num_blkptrs;
    size_t written = 0;
    for (uint64_t i = 0; i < read_count && out_bps != NULL; i++) {
        blkptr_t raw_bp;
        if (dmu_read(os, obj_id, i * sizeof (blkptr_t), sizeof (blkptr_t),
            &raw_bp, DMU_READ_NO_PREFETCH) != 0) {
            break;
        }
        if (!has_hdr && BP_IS_HOLE(&raw_bp) && BP_GET_BIRTH(&raw_bp) == 0)
            continue;
        vz_decode_blkptr(&raw_bp, &out_bps[written++]);
    }
    *out_bps_len = written;
    return (0);
}
