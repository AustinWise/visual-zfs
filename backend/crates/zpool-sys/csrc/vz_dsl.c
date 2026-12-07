#define _GNU_SOURCE
#include "vz_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/zfs_context.h>
#include <sys/spa.h>
#include <sys/spa_impl.h>
#include <sys/dmu.h>
#include <sys/dmu_objset.h>
#include <sys/dsl_pool.h>
#include <sys/dsl_dir.h>
#include <sys/dsl_dataset.h>
#include <sys/dsl_bookmark.h>
#include <sys/zap.h>
#include <sys/zfeature.h>

static const char VZ_DSL_LOCK_TAG[] = "vz_dsl_pool_lock";
static const char VZ_DSL_DIR_TAG[] = "vz_dsl_dir_hold";
static const char VZ_DSL_DS_TAG[] = "vz_dsl_ds_hold";

size_t
vz_spa_feature_count(void)
{
    return ((size_t)SPA_FEATURES);
}

void
vz_spa_get_feature(vz_spa_t *handle, size_t idx, vz_pool_feature_t *out)
{
    memset(out, 0, sizeof (*out));
    if (handle == NULL || handle->spa == NULL || idx >= (size_t)SPA_FEATURES)
        return;

    spa_t *spa = handle->spa;
    spa_feature_t f = (spa_feature_t)idx;
    zfeature_info_t *fi = &spa_feature_table[f];

    boolean_t enabled = spa_feature_is_enabled(spa, f);
    boolean_t active = spa_feature_is_active(spa, f);

    out->name = fi->fi_uname;
    out->guid = fi->fi_guid;
    out->description = fi->fi_desc;
    out->enabled = enabled ? 1 : 0;
    out->active = active ? 1 : 0;
    out->readonly_compat = (fi->fi_flags & ZFEATURE_FLAG_READONLY_COMPAT) ? 1 : 0;
    out->mos = (fi->fi_flags & ZFEATURE_FLAG_MOS) ? 1 : 0;
    out->per_dataset = (fi->fi_flags & ZFEATURE_FLAG_PER_DATASET) ? 1 : 0;
    out->activate_on_enable = (fi->fi_flags & ZFEATURE_FLAG_ACTIVATE_ON_ENABLE) ? 1 : 0;

    uint64_t refcount = 0;
    if (enabled && feature_get_refcount(spa, fi, &refcount) == 0) {
        out->has_refcount = 1;
        out->refcount = refcount;
    }

    uint64_t enabled_txg = 0;
    if (enabled && spa->spa_feat_enabled_txg_obj != 0 &&
        zap_lookup(spa->spa_meta_objset, spa->spa_feat_enabled_txg_obj,
            fi->fi_guid, sizeof (uint64_t), 1, &enabled_txg) == 0) {
        out->has_enabled_txg = 1;
        out->enabled_txg = enabled_txg;
    }
}

uint8_t
vz_dsl_is_internal_dir_name(const char *name)
{
    if (name == NULL)
        return (0);
    if (name[0] == '$' ||
        strcmp(name, MOS_DIR_NAME) == 0 ||
        strcmp(name, ORIGIN_DIR_NAME) == 0 ||
        strcmp(name, FREE_DIR_NAME) == 0 ||
        strcmp(name, LEAK_DIR_NAME) == 0) {
        return (1);
    }
    return (0);
}

int
vz_dsl_pool_enter(
    vz_spa_t *handle,
    vz_dsl_lock_t **out_lock,
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || out_lock == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid spa handle or out_lock");
        return (EINVAL);
    }
    *out_lock = NULL;

    spa_t *spa = handle->spa;
    dsl_pool_t *dp = spa_get_dsl(spa);
    if (dp == NULL || dp->dp_meta_objset == NULL) {
        vz_set_err(err_buf, err_buf_len, "pool DSL state is unavailable");
        return (EIO);
    }

    vz_dsl_lock_t *lock = calloc(1, sizeof (*lock));
    if (lock == NULL) {
        vz_set_err(err_buf, err_buf_len, "out of memory");
        return (ENOMEM);
    }

    dsl_pool_config_enter(dp, VZ_DSL_LOCK_TAG);
    lock->spa = spa;
    lock->dp = dp;
    lock->mos_wrap.spa = spa;
    lock->mos_wrap.objset_id = DMU_META_OBJSET;
    lock->mos_wrap.h.os = dp->dp_meta_objset;
    lock->mos_wrap.h.ds = NULL;
    lock->mos_wrap.h.mode = VZ_OS_MOS;

    *out_lock = lock;
    return (0);
}

void
vz_dsl_pool_exit(vz_dsl_lock_t *lock)
{
    if (lock == NULL)
        return;
    if (lock->dp != NULL) {
        dsl_pool_config_exit(lock->dp, VZ_DSL_LOCK_TAG);
        lock->dp = NULL;
    }
    free(lock);
}

const vz_objset_t *
vz_dsl_mos(const vz_dsl_lock_t *lock)
{
    if (lock == NULL)
        return (NULL);
    return (&lock->mos_wrap);
}

const vz_dsl_dir_t *
vz_dsl_root_dir(const vz_dsl_lock_t *lock)
{
    if (lock == NULL || lock->dp == NULL)
        return (NULL);
    return ((const vz_dsl_dir_t *)lock->dp->dp_root_dir);
}

void
vz_dsl_get_mos_summary(const vz_dsl_lock_t *lock, vz_mos_summary_t *out)
{
    memset(out, 0, sizeof (*out));
    if (lock == NULL || lock->spa == NULL || lock->dp == NULL)
        return;

    spa_t *spa = lock->spa;
    dsl_pool_t *dp = lock->dp;
    objset_t *mos = dp->dp_meta_objset;

    const char *pname = spa_name(spa);
    if (pname != NULL) {
        (void) snprintf(out->pool_name, sizeof (out->pool_name), "%s", pname);
    }
    out->pool_guid = spa_guid(spa);
    out->creation_txg = TXG_INITIAL;

    if (dp->dp_mos_dir != NULL) {
        dsl_dir_phys_t *mos_phys = dsl_dir_phys(dp->dp_mos_dir);
        out->used_bytes = mos_phys->dd_used_bytes;
        out->compressed_bytes = mos_phys->dd_compressed_bytes;
        out->uncompressed_bytes = mos_phys->dd_uncompressed_bytes;
    }
    if (mos != NULL) {
        out->used_objects = BP_GET_FILL(mos->os_rootbp);
        vz_decode_blkptr(mos->os_rootbp, &out->rootbp);
    }

    out->root_dir_obj = dp->dp_root_dir_obj;
    out->mos_dir_obj = dp->dp_mos_dir != NULL ? dp->dp_mos_dir->dd_object : 0;
    out->free_dir_obj = dp->dp_free_dir != NULL ? dp->dp_free_dir->dd_object : 0;
    out->leak_dir_obj = dp->dp_leak_dir != NULL ? dp->dp_leak_dir->dd_object : 0;
    out->origin_snap_obj = dp->dp_origin_snap != NULL ? dp->dp_origin_snap->ds_object : 0;
}

int
vz_dsl_dir_hold(
    const vz_dsl_lock_t *lock,
    uint64_t dir_obj,
    const char *name_opt,
    vz_dsl_dir_t **out_dd)
{
    if (lock == NULL || lock->dp == NULL || out_dd == NULL)
        return (EINVAL);
    *out_dd = NULL;

    dsl_dir_t *dd = NULL;
    int err = dsl_dir_hold_obj(lock->dp, dir_obj, name_opt, VZ_DSL_DIR_TAG, &dd);
    if (err == 0) {
        *out_dd = (vz_dsl_dir_t *)dd;
    }
    return (err);
}

void
vz_dsl_dir_rele(vz_dsl_dir_t *raw_dd)
{
    if (raw_dd != NULL) {
        dsl_dir_rele((dsl_dir_t *)raw_dd, VZ_DSL_DIR_TAG);
    }
}

void
vz_dsl_dir_get_info(
    const vz_dsl_lock_t *lock,
    const vz_dsl_dir_t *raw_dd,
    vz_dsl_dir_info_t *out)
{
    memset(out, 0, sizeof (*out));
    if (lock == NULL || lock->dp == NULL || raw_dd == NULL)
        return;

    dsl_dir_t *dd = (dsl_dir_t *)raw_dd;
    dsl_dir_phys_t *phys = dsl_dir_phys(dd);

    out->id = dd->dd_object;
    (void) snprintf(out->dd_myname, sizeof (out->dd_myname), "%s", dd->dd_myname);
    dsl_dir_name(dd, out->full_name);

    if (phys->dd_origin_obj != 0) {
        dsl_dataset_t *origin_ds = NULL;
        if (dsl_dataset_hold_obj(lock->dp, phys->dd_origin_obj, VZ_DSL_DS_TAG,
            &origin_ds) == 0) {
            dsl_dataset_name(origin_ds, out->origin_name);
            dsl_dataset_rele(origin_ds, VZ_DSL_DS_TAG);
            if (out->origin_name[0] != '\0')
                out->has_origin_name = 1;
        }
    }

    out->parent_dir_obj = phys->dd_parent_obj;
    out->head_dataset_obj = phys->dd_head_dataset_obj;
    out->origin_obj = phys->dd_origin_obj;
    out->child_dir_zapobj = phys->dd_child_dir_zapobj;
    out->props_zapobj = phys->dd_props_zapobj;
    out->deleg_zapobj = phys->dd_deleg_zapobj;
    out->clones_obj = phys->dd_clones;
    out->creation_time = phys->dd_creation_time;
    out->used_bytes = phys->dd_used_bytes;
    out->compressed_bytes = phys->dd_compressed_bytes;
    out->uncompressed_bytes = phys->dd_uncompressed_bytes;
    out->quota = phys->dd_quota;
    out->reserved = phys->dd_reserved;
    out->flags = phys->dd_flags;
    out->used_head = phys->dd_used_breakdown[DD_USED_HEAD];
    out->used_snap = phys->dd_used_breakdown[DD_USED_SNAP];
    out->used_child = phys->dd_used_breakdown[DD_USED_CHILD];
    out->used_child_rsrv = phys->dd_used_breakdown[DD_USED_CHILD_RSRV];
    out->used_refrsrv = phys->dd_used_breakdown[DD_USED_REFRSRV];
}

int
vz_dsl_dataset_hold(
    const vz_dsl_lock_t *lock,
    uint64_t ds_obj,
    vz_dsl_dataset_t **out_ds)
{
    if (lock == NULL || lock->dp == NULL || out_ds == NULL)
        return (EINVAL);
    *out_ds = NULL;

    dsl_dataset_t *ds = NULL;
    int err = dsl_dataset_hold_obj(lock->dp, ds_obj, VZ_DSL_DS_TAG, &ds);
    if (err == 0) {
        *out_ds = (vz_dsl_dataset_t *)ds;
    }
    return (err);
}

void
vz_dsl_dataset_rele(vz_dsl_dataset_t *raw_ds)
{
    if (raw_ds != NULL) {
        dsl_dataset_rele((dsl_dataset_t *)raw_ds, VZ_DSL_DS_TAG);
    }
}

int
vz_dsl_dataset_name_by_obj(
    const vz_dsl_lock_t *lock,
    uint64_t ds_obj,
    char *out_name,
    size_t out_len)
{
    if (out_name == NULL || out_len == 0)
        return (EINVAL);
    out_name[0] = '\0';
    if (lock == NULL || lock->dp == NULL)
        return (EINVAL);

    dsl_dataset_t *ds = NULL;
    int err = dsl_dataset_hold_obj(lock->dp, ds_obj, VZ_DSL_DS_TAG, &ds);
    if (err != 0)
        return (err);

    char tmp[ZFS_MAX_DATASET_NAME_LEN];
    tmp[0] = '\0';
    dsl_dataset_name(ds, tmp);
    dsl_dataset_rele(ds, VZ_DSL_DS_TAG);

    (void) snprintf(out_name, out_len, "%s", tmp);
    return (0);
}

void
vz_dsl_dataset_get_info(
    const vz_dsl_lock_t *lock,
    vz_dsl_dataset_t *raw_ds,
    vz_dataset_info_t *out)
{
    memset(out, 0, sizeof (*out));
    if (lock == NULL || lock->dp == NULL || raw_ds == NULL)
        return;

    dsl_pool_t *dp = lock->dp;
    dsl_dataset_t *ds = (dsl_dataset_t *)raw_ds;
    dsl_dataset_phys_t *phys = dsl_dataset_phys(ds);

    out->id = ds->ds_object;
    dsl_dataset_name(ds, out->full_name);

    const char *ost_name = "NONE";
    boolean_t encrypted = B_FALSE;
    boolean_t is_origin_dir = (dp->dp_origin_snap != NULL &&
        ds->ds_dir == dp->dp_origin_snap->ds_dir);
    boolean_t has_objset = (!is_origin_dir && !BP_IS_HOLE(&phys->ds_bp));
    if (has_objset) {
        objset_t *os = NULL;
        if (dmu_objset_from_ds(ds, &os) == 0 && os != NULL) {
            ost_name = vz_ost_name((uint32_t)dmu_objset_type(os));
            encrypted = os->os_encrypted;
        }
    }

    (void) snprintf(out->objset_type, sizeof (out->objset_type), "%s", ost_name);
    out->has_objset = has_objset ? 1 : 0;
    out->is_snapshot = dsl_dataset_is_snapshot(ds) ? 1 : 0;
    out->inconsistent = DS_IS_INCONSISTENT(ds) ? 1 : 0;
    out->encrypted = encrypted ? 1 : 0;

    out->dir_obj = phys->ds_dir_obj;
    out->prev_snap_obj = phys->ds_prev_snap_obj;
    out->prev_snap_txg = phys->ds_prev_snap_txg;
    out->next_snap_obj = phys->ds_next_snap_obj;
    out->snapnames_zapobj = phys->ds_snapnames_zapobj;
    out->deadlist_obj = phys->ds_deadlist_obj;
    out->next_clones_obj = phys->ds_next_clones_obj;
    out->props_obj = phys->ds_props_obj;
    out->userrefs_obj = phys->ds_userrefs_obj;
    out->bookmarks_obj = ds->ds_bookmarks_obj;
    out->num_children = phys->ds_num_children;
    out->creation_time = phys->ds_creation_time;
    out->creation_txg = phys->ds_creation_txg;
    out->referenced_bytes = phys->ds_referenced_bytes;
    out->compressed_bytes = phys->ds_compressed_bytes;
    out->uncompressed_bytes = phys->ds_uncompressed_bytes;
    out->unique_bytes = phys->ds_unique_bytes;
    out->used_objects = BP_GET_FILL(&phys->ds_bp);
    out->fsid_guid = phys->ds_fsid_guid;
    out->guid = phys->ds_guid;
    out->flags = phys->ds_flags;

    vz_decode_blkptr(&phys->ds_bp, &out->rootbp);
}

int
vz_dsl_lookup_bookmark(
    const vz_dsl_lock_t *lock,
    vz_dsl_dataset_t *raw_head_ds,
    const char *bm_name,
    uint8_t integer_length,
    uint64_t num_integers,
    vz_bookmark_info_t *out)
{
    memset(out, 0, sizeof (*out));
    if (lock == NULL || lock->dp == NULL || raw_head_ds == NULL || bm_name == NULL)
        return (EINVAL);

    dsl_dataset_t *head_ds = (dsl_dataset_t *)raw_head_ds;
    zfs_bookmark_phys_t bm;
    memset(&bm, 0, sizeof (bm));

    if (dsl_bookmark_lookup_impl(head_ds, bm_name, &bm) != 0) {
        uint64_t max_ints = sizeof (bm) / sizeof (uint64_t);
        uint64_t take = num_integers > max_ints ? max_ints : num_integers;
        if (integer_length == 8 && take > 0 && head_ds->ds_bookmarks_obj != 0) {
            (void) zap_lookup(lock->dp->dp_meta_objset, head_ds->ds_bookmarks_obj,
                bm_name, sizeof (uint64_t), take, &bm);
        }
    }

    out->guid = bm.zbm_guid;
    out->creation_txg = bm.zbm_creation_txg;
    out->creation_time = bm.zbm_creation_time;
    out->redaction_obj = bm.zbm_redaction_obj;
    out->flags = bm.zbm_flags;
    out->referenced_bytes = bm.zbm_referenced_bytes_refd;
    out->compressed_bytes = bm.zbm_compressed_bytes_refd;
    out->uncompressed_bytes = bm.zbm_uncompressed_bytes_refd;
    out->ivset_guid = bm.zbm_ivset_guid;
    return (0);
}
