#define _GNU_SOURCE
#include "vz_internal.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include <sys/zfs_context.h>
#include <sys/spa.h>
#include <sys/spa_impl.h>
#include <sys/vdev.h>
#include <sys/vdev_impl.h>
#include <sys/metaslab.h>
#include <sys/metaslab_impl.h>
#include <sys/space_map.h>
#include <sys/spa_log_spacemap.h>
#include <sys/range_tree.h>
#include <sys/btree.h>
#include <sys/zap.h>
#include <sys/zfeature.h>
#include <sys/fs/zfs.h>

_Static_assert(SPACE_MAP_HISTOGRAM_SIZE == VZ_SM_HISTOGRAM_LEN,
    "SPACE_MAP_HISTOGRAM_SIZE mismatch");
_Static_assert(ZFS_RANGE_TREE_HISTOGRAM_SIZE == VZ_RT_HISTOGRAM_LEN,
    "ZFS_RANGE_TREE_HISTOGRAM_SIZE mismatch");

static const char *
vz_vdev_alloc_bias_str(vdev_t *vd)
{
    if (vd == NULL)
        return ("normal");
    if (vd->vdev_alloc_bias == VDEV_BIAS_LOG || vd->vdev_islog)
        return ("log");
    if (vd->vdev_alloc_bias == VDEV_BIAS_SPECIAL)
        return ("special");
    if (vd->vdev_alloc_bias == VDEV_BIAS_DEDUP)
        return ("dedup");
    return ("normal");
}

static uint64_t
vz_vdev_unflushed_phys_obj(vdev_t *vd)
{
    uint64_t obj = 0;
    if (vd == NULL || vd->vdev_top_zap == 0 || vd->vdev_spa == NULL)
        return (0);
    int err = zap_lookup(spa_meta_objset(vd->vdev_spa),
        vd->vdev_top_zap, VDEV_TOP_ZAP_MS_UNFLUSHED_PHYS_TXGS,
        sizeof (uint64_t), 1, &obj);
    if (err != 0)
        return (0);
    return (obj);
}

static void
vz_fill_metaslab_summary(metaslab_t *msp, boolean_t hist_active,
    boolean_t log_sm_active, vz_metaslab_summary_t *out)
{
    memset(out, 0, sizeof (*out));
    space_map_t *sm = msp->ms_sm;
    uint64_t size = msp->ms_size;
    uint64_t allocated = metaslab_allocated_space(msp);
    uint64_t free_bytes = (size >= allocated) ? (size - allocated) : 0;

    out->id = msp->ms_id;
    out->offset = msp->ms_start;
    out->size = size;
    out->allocated = allocated;
    out->free = free_bytes;
    out->utilization_pct = (size > 0) ? ((double)allocated * 100.0 / (double)size) : 0.0;
    out->free_pct = (size > 0) ? ((double)free_bytes * 100.0 / (double)size) : 0.0;

    if (msp->ms_fragmentation != ZFS_FRAG_INVALID) {
        out->has_fragmentation = 1;
        out->fragmentation = msp->ms_fragmentation;
    }

    out->sm_object = (sm != NULL) ? space_map_object(sm) : 0;
    out->sm_length = (sm != NULL) ? space_map_length(sm) : 0;
    out->sm_alloc = (sm != NULL) ? space_map_allocated(sm) : 0;
    out->sm_shift = (sm != NULL) ? sm->sm_shift : msp->ms_group->mg_vd->vdev_ashift;
    out->sm_blksz = (sm != NULL) ? sm->sm_blksz : 0;

    out->unflushed_txg = log_sm_active ? metaslab_unflushed_txg(msp) : 0;
    out->unflushed_allocs = (msp->ms_unflushed_allocs != NULL)
        ? zfs_range_tree_space(msp->ms_unflushed_allocs) : 0;
    out->unflushed_frees = (msp->ms_unflushed_frees != NULL)
        ? zfs_range_tree_space(msp->ms_unflushed_frees) : 0;

    if (sm != NULL && sm->sm_phys != NULL && hist_active) {
        out->has_on_disk_histogram = 1;
        memcpy(out->on_disk_histogram, sm->sm_phys->smp_histogram,
            sizeof (out->on_disk_histogram));
    }
}

static boolean_t
vz_log_entry_resolve(spa_t *spa, const space_map_entry_t *sme,
    boolean_t *out_has_ms, uint64_t *out_ms_id, boolean_t *out_obsolete)
{
    *out_has_ms = B_FALSE;
    *out_ms_id = 0;
    *out_obsolete = B_FALSE;

    if (sme->sme_vdev == SM_NO_VDEVID || spa == NULL || spa->spa_root_vdev == NULL)
        return (B_FALSE);

    vdev_t *rvd = spa->spa_root_vdev;
    if (sme->sme_vdev >= rvd->vdev_children)
        return (B_FALSE);

    vdev_t *vd = rvd->vdev_child[sme->sme_vdev];
    if (vd == NULL || !vdev_is_concrete(vd) || vd->vdev_ms_shift == 0 ||
        vd->vdev_ms == NULL)
        return (B_FALSE);

    uint64_t ms_id = sme->sme_offset >> vd->vdev_ms_shift;
    if (ms_id >= vd->vdev_ms_count || vd->vdev_ms[ms_id] == NULL)
        return (B_FALSE);

    metaslab_t *ms = vd->vdev_ms[ms_id];
    *out_has_ms = B_TRUE;
    *out_ms_id = ms_id;
    *out_obsolete = (sme->sme_txg < metaslab_unflushed_txg(ms)) ? B_TRUE : B_FALSE;
    return (B_TRUE);
}

typedef struct vz_log_sm_stats {
    spa_t *spa;
    uint64_t total_entries;
    uint64_t valid_entries;
    uint64_t obsolete_entries;
    uint64_t alloc_entries;
    uint64_t free_entries;
} vz_log_sm_stats_t;

static int
vz_log_sm_stats_cb(space_map_entry_t *sme, void *arg)
{
    vz_log_sm_stats_t *st = (vz_log_sm_stats_t *)arg;
    st->total_entries++;
    if (sme->sme_type == SM_ALLOC)
        st->alloc_entries++;
    else
        st->free_entries++;

    boolean_t has_ms = B_FALSE;
    uint64_t ms_id = 0;
    boolean_t is_obsolete = B_FALSE;
    if (vz_log_entry_resolve(st->spa, sme, &has_ms, &ms_id, &is_obsolete)) {
        if (is_obsolete)
            st->obsolete_entries++;
        else
            st->valid_entries++;
    }
    return (0);
}

int
vz_spa_get_vdev_metaslabs_header(
    vz_spa_t *handle,
    uint64_t vdev_id,
    vz_vdev_metaslabs_header_t *out,
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || out == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid spa handle or out pointer");
        return (EINVAL);
    }
    memset(out, 0, sizeof (*out));

    spa_t *spa = handle->spa;
    vdev_t *rvd = spa->spa_root_vdev;
    if (rvd == NULL || vdev_id >= rvd->vdev_children) {
        vz_set_err(err_buf, err_buf_len,
            "vdev %" PRIu64 " not found (top-level vdevs: %u)",
            vdev_id, rvd != NULL ? rvd->vdev_children : 0);
        return (ENOENT);
    }

    vdev_t *vd = rvd->vdev_child[vdev_id];
    if (vd == NULL) {
        vz_set_err(err_buf, err_buf_len, "vdev %" PRIu64 " is NULL", vdev_id);
        return (ENOENT);
    }

    metaslab_group_t *mg = vd->vdev_mg;
    metaslab_class_t *mc = (mg != NULL) ? mg->mg_class : NULL;
    uint64_t mg_frag = ZFS_FRAG_INVALID;
    uint64_t mc_frag = ZFS_FRAG_INVALID;

    if (mg != NULL) {
        for (unsigned c = 0; c < rvd->vdev_children; c++) {
            vdev_t *tvd = rvd->vdev_child[c];
            if (tvd == NULL || tvd->vdev_mg == NULL || !vdev_is_concrete(tvd))
                continue;
            if (tvd->vdev_mg->mg_class == mc) {
                tvd->vdev_mg->mg_fragmentation =
                    metaslab_group_fragmentation(tvd->vdev_mg);
            }
        }
        mg_frag = mg->mg_fragmentation;
        if (mc != NULL && metaslab_class_get_space(mc) > 0) {
            mc_frag = metaslab_class_fragmentation(mc);
        }
    }

    const char *pname = spa_name(spa);
    if (pname != NULL)
        (void) snprintf(out->pool_name, sizeof (out->pool_name), "%s", pname);

    out->vdev_id = vd->vdev_id;
    const char *vtype = (vd->vdev_ops != NULL && vd->vdev_ops->vdev_op_type[0] != '\0')
        ? vd->vdev_ops->vdev_op_type : "unknown";
    (void) snprintf(out->vdev_type, sizeof (out->vdev_type), "%s", vtype);
    out->vdev_guid = vd->vdev_guid;

    if (vd->vdev_path != NULL) {
        out->has_vdev_path = 1;
        (void) snprintf(out->vdev_path, sizeof (out->vdev_path), "%s", vd->vdev_path);
    }
    (void) snprintf(out->alloc_bias, sizeof (out->alloc_bias), "%s",
        vz_vdev_alloc_bias_str(vd));

    out->is_concrete = vdev_is_concrete(vd) ? 1 : 0;
    out->ashift = vd->vdev_ashift;
    out->asize = vd->vdev_asize;
    out->alloc = vd->vdev_stat.vs_alloc;
    out->space = vd->vdev_stat.vs_space;
    out->metaslab_array = vd->vdev_ms_array;
    out->metaslab_shift = vd->vdev_ms_shift;
    out->metaslab_count = vd->vdev_ms_count;
    out->ms_unflushed_phys_obj = vz_vdev_unflushed_phys_obj(vd);
    out->histogram_feature_active =
        spa_feature_is_active(spa, SPA_FEATURE_SPACEMAP_HISTOGRAM) ? 1 : 0;
    out->log_spacemap_active =
        spa_feature_is_active(spa, SPA_FEATURE_LOG_SPACEMAP) ? 1 : 0;

    if (mg != NULL) {
        out->has_metaslab_group = 1;
        const char *cname = (mc != NULL && mc->mc_name != NULL) ? mc->mc_name : "unknown";
        (void) snprintf(out->metaslab_group.class_name,
            sizeof (out->metaslab_group.class_name), "%s", cname);
        out->metaslab_group.aliquot = mg->mg_aliquot;
        out->metaslab_group.allocatable = mg->mg_allocatable ? 1 : 0;
        out->metaslab_group.initialized = mg->mg_initialized ? 1 : 0;
        out->metaslab_group.no_free_space = mg->mg_no_free_space ? 1 : 0;
        out->metaslab_group.ms_ready = mg->mg_ms_ready;
        if (mg_frag != ZFS_FRAG_INVALID) {
            out->metaslab_group.has_fragmentation = 1;
            out->metaslab_group.fragmentation = mg_frag;
        }
        memcpy(out->metaslab_group.histogram, mg->mg_histogram,
            sizeof (out->metaslab_group.histogram));
        if (mc_frag != ZFS_FRAG_INVALID) {
            out->metaslab_group.has_class_fragmentation = 1;
            out->metaslab_group.class_fragmentation = mc_frag;
        }
        if (mc != NULL) {
            out->metaslab_group.class_alloc = metaslab_class_get_alloc(mc);
            out->metaslab_group.class_space = metaslab_class_get_space(mc);
            memcpy(out->metaslab_group.class_histogram, mc->mc_histogram,
                sizeof (out->metaslab_group.class_histogram));
        }
    }

    return (0);
}

int
vz_spa_get_metaslab_summary(
    vz_spa_t *handle,
    uint64_t vdev_id,
    uint64_t ms_id,
    uint8_t *out_present,
    vz_metaslab_summary_t *out,
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || out_present == NULL || out == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid arguments");
        return (EINVAL);
    }
    *out_present = 0;
    memset(out, 0, sizeof (*out));

    spa_t *spa = handle->spa;
    vdev_t *rvd = spa->spa_root_vdev;
    if (rvd == NULL || vdev_id >= rvd->vdev_children || rvd->vdev_child[vdev_id] == NULL) {
        vz_set_err(err_buf, err_buf_len, "vdev %" PRIu64 " not found", vdev_id);
        return (ENOENT);
    }

    vdev_t *vd = rvd->vdev_child[vdev_id];
    if (vd->vdev_ms == NULL || ms_id >= vd->vdev_ms_count)
        return (0);

    metaslab_t *msp = vd->vdev_ms[ms_id];
    if (msp == NULL)
        return (0);

    *out_present = 1;
    boolean_t hist_active =
        spa_feature_is_active(spa, SPA_FEATURE_SPACEMAP_HISTOGRAM);
    boolean_t log_sm_active =
        spa_feature_is_active(spa, SPA_FEATURE_LOG_SPACEMAP);
    vz_fill_metaslab_summary(msp, hist_active, log_sm_active, out);
    return (0);
}

int
vz_metaslab_load_range_tree(
    vz_spa_t *handle,
    uint64_t vdev_id,
    uint64_t ms_id,
    uint8_t *out_loaded,
    vz_range_tree_stats_t *out)
{
    if (handle == NULL || handle->spa == NULL || out_loaded == NULL || out == NULL)
        return (EINVAL);
    *out_loaded = 0;
    memset(out, 0, sizeof (*out));

    spa_t *spa = handle->spa;
    vdev_t *rvd = spa->spa_root_vdev;
    if (rvd == NULL || vdev_id >= rvd->vdev_children || rvd->vdev_child[vdev_id] == NULL)
        return (ENOENT);

    vdev_t *vd = rvd->vdev_child[vdev_id];
    if (vd->vdev_ms == NULL || ms_id >= vd->vdev_ms_count || vd->vdev_ms[ms_id] == NULL)
        return (ENOENT);

    metaslab_t *msp = vd->vdev_ms[ms_id];
    mutex_enter(&msp->ms_lock);
    int lerr = metaslab_load(msp);
    if (lerr == 0 && msp->ms_allocatable != NULL) {
        *out_loaded = 1;
        out->segments = zfs_btree_numnodes(&msp->ms_allocatable_by_size);
        out->largest_allocatable = metaslab_largest_allocatable(msp);
        out->free_space = zfs_range_tree_space(msp->ms_allocatable);
        out->free_pct = (msp->ms_size > 0)
            ? ((double)out->free_space * 100.0 / (double)msp->ms_size) : 0.0;
        memcpy(out->in_memory_histogram, msp->ms_allocatable->rt_histogram,
            sizeof (out->in_memory_histogram));
        metaslab_unload(msp);
    }
    mutex_exit(&msp->ms_lock);
    return (0);
}

typedef struct vz_sm_cb_bridge {
    spa_t *spa;
    boolean_t is_log_sm;
    vz_sm_entry_cb_t cb;
    void *ctx;
} vz_sm_cb_bridge_t;

static int
vz_spacemap_entry_bridge_cb(space_map_entry_t *sme, void *arg)
{
    vz_sm_cb_bridge_t *br = (vz_sm_cb_bridge_t *)arg;
    vz_raw_sm_entry_t raw;
    memset(&raw, 0, sizeof (raw));

    raw.offset = sme->sme_offset;
    raw.run = sme->sme_run;
    raw.txg = sme->sme_txg;
    raw.sync_pass = sme->sme_sync_pass;
    raw.is_alloc = (sme->sme_type == SM_ALLOC) ? 1 : 0;
    if (sme->sme_vdev != SM_NO_VDEVID) {
        raw.has_vdev = 1;
        raw.vdev_id = sme->sme_vdev;
    }

    if (br->is_log_sm) {
        boolean_t has_ms = B_FALSE;
        uint64_t ms_id = 0;
        boolean_t is_obsolete = B_FALSE;
        if (vz_log_entry_resolve(br->spa, sme, &has_ms, &ms_id, &is_obsolete)) {
            raw.has_ms = has_ms ? 1 : 0;
            raw.ms_id = ms_id;
            raw.has_obsolete = 1;
            raw.is_obsolete = is_obsolete ? 1 : 0;
        }
    }

    return (br->cb(&raw, br->ctx));
}

int
vz_metaslab_spacemap_iterate(
    vz_spa_t *handle,
    uint64_t vdev_id,
    uint64_t ms_id,
    char *out_pool_name,
    size_t out_pool_name_len,
    vz_metaslab_summary_t *out_ms_summary,
    int64_t *out_sm_alloc,
    vz_sm_entry_cb_t cb,
    void *ctx,
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || out_ms_summary == NULL ||
        out_sm_alloc == NULL || cb == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid arguments to vz_metaslab_spacemap_iterate");
        return (EINVAL);
    }

    spa_t *spa = handle->spa;
    if (out_pool_name != NULL && out_pool_name_len > 0) {
        const char *pname = spa_name(spa);
        (void) snprintf(out_pool_name, out_pool_name_len, "%s",
            pname != NULL ? pname : "");
    }

    vdev_t *rvd = spa->spa_root_vdev;
    if (rvd == NULL || vdev_id >= rvd->vdev_children) {
        vz_set_err(err_buf, err_buf_len, "vdev %" PRIu64 " not found", vdev_id);
        return (ENOENT);
    }

    vdev_t *vd = rvd->vdev_child[vdev_id];
    if (vd == NULL || vd->vdev_ms == NULL || ms_id >= vd->vdev_ms_count ||
        vd->vdev_ms[ms_id] == NULL) {
        vz_set_err(err_buf, err_buf_len,
            "metaslab %" PRIu64 " not found on vdev %" PRIu64 " (count %" PRIu64 ")",
            ms_id, vdev_id, vd != NULL ? vd->vdev_ms_count : (uint64_t)0);
        return (ENOENT);
    }

    metaslab_t *msp = vd->vdev_ms[ms_id];
    space_map_t *sm = msp->ms_sm;
    *out_sm_alloc = (sm != NULL) ? space_map_allocated(sm) : 0;

    boolean_t hist_active =
        spa_feature_is_active(spa, SPA_FEATURE_SPACEMAP_HISTOGRAM);
    boolean_t log_sm_active =
        spa_feature_is_active(spa, SPA_FEATURE_LOG_SPACEMAP);
    vz_fill_metaslab_summary(msp, hist_active, log_sm_active, out_ms_summary);

    if (sm != NULL && space_map_length(sm) > 0) {
        vz_sm_cb_bridge_t br = {
            .spa = spa,
            .is_log_sm = B_FALSE,
            .cb = cb,
            .ctx = ctx,
        };
        int err = space_map_iterate(sm, space_map_length(sm),
            vz_spacemap_entry_bridge_cb, &br);
        if (err != 0) {
            vz_set_err(err_buf, err_buf_len,
                "space_map_iterate(obj %" PRIu64 ") failed: %s (%d)",
                space_map_object(sm), strerror(err), err);
            return (err);
        }
    }

    return (0);
}

int
vz_spa_iter_log_spacemaps(
    vz_spa_t *handle,
    char *out_pool_name,
    size_t out_pool_name_len,
    uint8_t *out_feature_active,
    vz_log_sm_summary_cb_t cb,
    void *ctx)
{
    if (handle == NULL || handle->spa == NULL || out_feature_active == NULL || cb == NULL)
        return (EINVAL);

    spa_t *spa = handle->spa;
    if (out_pool_name != NULL && out_pool_name_len > 0) {
        const char *pname = spa_name(spa);
        (void) snprintf(out_pool_name, out_pool_name_len, "%s",
            pname != NULL ? pname : "");
    }

    boolean_t active = spa_feature_is_active(spa, SPA_FEATURE_LOG_SPACEMAP);
    *out_feature_active = active ? 1 : 0;
    if (!active)
        return (0);

    for (spa_log_sm_t *sls = avl_first(&spa->spa_sm_logs_by_txg);
        sls != NULL;
        sls = AVL_NEXT(&spa->spa_sm_logs_by_txg, sls)) {
        space_map_t *sm = NULL;
        int err = space_map_open(&sm, spa_meta_objset(spa),
            sls->sls_sm_obj, 0, UINT64_MAX, SPA_MINBLOCKSHIFT);
        if (err != 0 || sm == NULL)
            continue;

        vz_log_sm_stats_t st;
        memset(&st, 0, sizeof (st));
        st.spa = spa;
        if (space_map_length(sm) > 0) {
            (void) space_map_iterate(sm, space_map_length(sm),
                vz_log_sm_stats_cb, &st);
        }

        vz_log_sm_summary_t sum;
        memset(&sum, 0, sizeof (sum));
        sum.sm_object = sls->sls_sm_obj;
        sum.txg = sls->sls_txg;
        sum.nblocks = sls->sls_nblocks;
        sum.mscount = sls->sls_mscount;
        sum.sm_length = space_map_length(sm);
        sum.sm_alloc = space_map_allocated(sm);
        sum.sm_blksz = sm->sm_blksz;
        sum.total_entries = st.total_entries;
        sum.valid_entries = st.valid_entries;
        sum.obsolete_entries = st.obsolete_entries;
        sum.alloc_entries = st.alloc_entries;
        sum.free_entries = st.free_entries;

        space_map_close(sm);

        int cb_rc = cb(&sum, ctx);
        if (cb_rc != 0)
            return (cb_rc);
    }

    return (0);
}

int
vz_log_spacemap_iterate(
    vz_spa_t *handle,
    uint64_t sm_obj,
    vz_log_sm_header_t *out_hdr,
    vz_sm_entry_cb_t cb,
    void *ctx,
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || out_hdr == NULL || cb == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid arguments to vz_log_spacemap_iterate");
        return (EINVAL);
    }
    memset(out_hdr, 0, sizeof (*out_hdr));

    spa_t *spa = handle->spa;
    if (!spa_feature_is_active(spa, SPA_FEATURE_LOG_SPACEMAP)) {
        vz_set_err(err_buf, err_buf_len,
            "log_spacemap feature is not active on pool '%s'", spa_name(spa));
        return (ENOENT);
    }

    spa_log_sm_t *target = NULL;
    for (spa_log_sm_t *sls = avl_first(&spa->spa_sm_logs_by_txg);
        sls != NULL;
        sls = AVL_NEXT(&spa->spa_sm_logs_by_txg, sls)) {
        if (sls->sls_sm_obj == sm_obj) {
            target = sls;
            break;
        }
    }
    if (target == NULL) {
        vz_set_err(err_buf, err_buf_len,
            "log space map object %" PRIu64 " not found in pool '%s'",
            sm_obj, spa_name(spa));
        return (ENOENT);
    }

    space_map_t *sm = NULL;
    int err = space_map_open(&sm, spa_meta_objset(spa),
        target->sls_sm_obj, 0, UINT64_MAX, SPA_MINBLOCKSHIFT);
    if (err != 0 || sm == NULL) {
        vz_set_err(err_buf, err_buf_len,
            "space_map_open(log sm %" PRIu64 ") failed: %s (%d)",
            sm_obj, strerror(err), err);
        return (err != 0 ? err : EIO);
    }

    const char *pname = spa_name(spa);
    if (pname != NULL)
        (void) snprintf(out_hdr->pool_name, sizeof (out_hdr->pool_name), "%s", pname);
    out_hdr->sm_object = target->sls_sm_obj;
    out_hdr->log_txg = target->sls_txg;
    out_hdr->nblocks = target->sls_nblocks;
    out_hdr->mscount = target->sls_mscount;
    out_hdr->sm_length = space_map_length(sm);
    out_hdr->sm_alloc = space_map_allocated(sm);
    out_hdr->sm_blksz = sm->sm_blksz;

    if (space_map_length(sm) > 0) {
        vz_sm_cb_bridge_t br = {
            .spa = spa,
            .is_log_sm = B_TRUE,
            .cb = cb,
            .ctx = ctx,
        };
        err = space_map_iterate(sm, space_map_length(sm),
            vz_spacemap_entry_bridge_cb, &br);
        if (err != 0) {
            space_map_close(sm);
            vz_set_err(err_buf, err_buf_len,
                "space_map_iterate(log sm %" PRIu64 ") failed: %s (%d)",
                sm_obj, strerror(err), err);
            return (err);
        }
    }

    space_map_close(sm);
    return (0);
}
