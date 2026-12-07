#define _GNU_SOURCE
#include "vz_internal.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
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

#define VZ_MAX_SM_LIMIT     2000U
#define VZ_DEFAULT_SM_LIMIT 200U
#define VZ_MAX_TXG_LIST     512U

static const char *
vz_alloc_bias_name(vdev_t *vd)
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
vz_write_histogram_json(FILE *fp, const uint64_t *histo, int size, int shift_offset)
{
    int minidx = size;
    int maxidx = -1;

    if (histo != NULL) {
        for (int i = 0; i < size; i++) {
            if (histo[i] == 0)
                continue;
            if (i < minidx)
                minidx = i;
            if (i > maxidx)
                maxidx = i;
        }
    }

    fputc('[', fp);
    boolean_t first = B_TRUE;
    for (int i = minidx; i <= maxidx; i++) {
        int shift = i + shift_offset;
        uint64_t min_bytes = (shift >= 0 && shift < 64) ? (1ULL << shift) : 0;
        uint64_t max_bytes = (shift >= 0 && shift < 63) ? (1ULL << (shift + 1)) : UINT64_MAX;
        if (!first)
            fputc(',', fp);
        first = B_FALSE;
        fprintf(fp,
            "{\"shift\":%d,\"min_bytes\":\"%" PRIu64 "\",\"max_bytes\":\"%" PRIu64 "\","
            "\"count\":\"%" PRIu64 "\"}",
            shift, min_bytes, max_bytes, histo[i]);
    }
    fputc(']', fp);
}

static void
vz_write_frag_json(FILE *fp, uint64_t frag)
{
    if (frag == ZFS_FRAG_INVALID) {
        fputs("null", fp);
    } else {
        fprintf(fp, "%" PRIu64, frag);
    }
}

static void
vz_write_metaslab_summary_json(FILE *fp, spa_t *spa, metaslab_t *msp,
    boolean_t hist_active, boolean_t log_sm_active)
{
    space_map_t *sm = msp->ms_sm;
    uint64_t size = msp->ms_size;
    uint64_t allocated = metaslab_allocated_space(msp);
    uint64_t free_bytes = (size >= allocated) ? (size - allocated) : 0;
    double util_pct = (size > 0) ? ((double)allocated * 100.0 / (double)size) : 0.0;
    double free_pct = (size > 0) ? ((double)free_bytes * 100.0 / (double)size) : 0.0;

    uint64_t sm_obj = (sm != NULL) ? space_map_object(sm) : 0;
    uint64_t sm_len = (sm != NULL) ? space_map_length(sm) : 0;
    int64_t sm_alloc = (sm != NULL) ? space_map_allocated(sm) : 0;
    uint8_t sm_shift = (sm != NULL) ? sm->sm_shift : msp->ms_group->mg_vd->vdev_ashift;
    uint32_t sm_blksz = (sm != NULL) ? sm->sm_blksz : 0;

    uint64_t unflushed_txg = log_sm_active ? metaslab_unflushed_txg(msp) : 0;
    uint64_t unflushed_allocs = (msp->ms_unflushed_allocs != NULL)
        ? zfs_range_tree_space(msp->ms_unflushed_allocs) : 0;
    uint64_t unflushed_frees = (msp->ms_unflushed_frees != NULL)
        ? zfs_range_tree_space(msp->ms_unflushed_frees) : 0;

    fprintf(fp,
        "{\"id\":\"%" PRIu64 "\","
        "\"offset\":\"%" PRIu64 "\",\"offset_hex\":\"0x%" PRIx64 "\","
        "\"size\":\"%" PRIu64 "\","
        "\"allocated\":\"%" PRIu64 "\",\"free\":\"%" PRIu64 "\","
        "\"utilization_pct\":%.4f,\"free_pct\":%.4f,"
        "\"fragmentation\":",
        msp->ms_id,
        msp->ms_start, msp->ms_start,
        size,
        allocated, free_bytes,
        util_pct, free_pct);
    vz_write_frag_json(fp, msp->ms_fragmentation);

    fprintf(fp,
        ",\"sm_object\":\"%" PRIu64 "\","
        "\"sm_length\":\"%" PRIu64 "\",\"sm_length_hex\":\"0x%" PRIx64 "\","
        "\"sm_alloc\":\"%" PRId64 "\",\"sm_alloc_hex\":\"0x%" PRIx64 "\","
        "\"sm_shift\":%u,\"sm_blksz\":%u,"
        "\"unflushed_txg\":\"%" PRIu64 "\","
        "\"unflushed_allocs\":\"%" PRIu64 "\","
        "\"unflushed_frees\":\"%" PRIu64 "\","
        "\"on_disk_histogram\":",
        sm_obj,
        sm_len, sm_len,
        sm_alloc, (uint64_t)sm_alloc,
        (unsigned)sm_shift, (unsigned)sm_blksz,
        unflushed_txg,
        unflushed_allocs,
        unflushed_frees);

    if (sm != NULL && sm->sm_phys != NULL && hist_active) {
        vz_write_histogram_json(fp, sm->sm_phys->smp_histogram,
            SPACE_MAP_HISTOGRAM_SIZE, sm->sm_shift);
    } else {
        fputs("[]", fp);
    }
    fputc('}', fp);
}

typedef struct vz_log_sm_stats {
    spa_t *spa;
    uint64_t total_entries;
    uint64_t valid_entries;
    uint64_t obsolete_entries;
    uint64_t alloc_entries;
    uint64_t free_entries;
    int64_t net_alloc_bytes;
} vz_log_sm_stats_t;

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

static int
vz_log_sm_stats_cb(space_map_entry_t *sme, void *arg)
{
    vz_log_sm_stats_t *st = (vz_log_sm_stats_t *)arg;
    st->total_entries++;
    if (sme->sme_type == SM_ALLOC) {
        st->alloc_entries++;
        st->net_alloc_bytes += (int64_t)sme->sme_run;
    } else {
        st->free_entries++;
        st->net_alloc_bytes -= (int64_t)sme->sme_run;
    }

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

static void
vz_write_pool_log_spacemaps_array_json(FILE *fp, spa_t *spa,
    uint64_t *out_total_entries, uint64_t *out_valid_entries)
{
    uint64_t grand_total = 0;
    uint64_t grand_valid = 0;

    fputc('[', fp);
    if (spa_feature_is_active(spa, SPA_FEATURE_LOG_SPACEMAP)) {
        boolean_t first = B_TRUE;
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

            grand_total += st.total_entries;
            grand_valid += st.valid_entries;

            uint64_t sm_len = space_map_length(sm);
            int64_t sm_alloc = space_map_allocated(sm);

            if (!first)
                fputc(',', fp);
            first = B_FALSE;

            fprintf(fp,
                "{\"sm_object\":\"%" PRIu64 "\","
                "\"txg\":\"%" PRIu64 "\","
                "\"nblocks\":\"%" PRIu64 "\","
                "\"mscount\":\"%" PRIu64 "\","
                "\"sm_length\":\"%" PRIu64 "\",\"sm_length_hex\":\"0x%" PRIx64 "\","
                "\"sm_alloc\":\"%" PRId64 "\",\"sm_alloc_hex\":\"0x%" PRIx64 "\","
                "\"sm_blksz\":%u,"
                "\"total_entries\":\"%" PRIu64 "\","
                "\"valid_entries\":\"%" PRIu64 "\","
                "\"obsolete_entries\":\"%" PRIu64 "\","
                "\"alloc_entries\":\"%" PRIu64 "\","
                "\"free_entries\":\"%" PRIu64 "\"}",
                sls->sls_sm_obj,
                sls->sls_txg,
                sls->sls_nblocks,
                sls->sls_mscount,
                sm_len, sm_len,
                sm_alloc, (uint64_t)sm_alloc,
                (unsigned)sm->sm_blksz,
                st.total_entries,
                st.valid_entries,
                st.obsolete_entries,
                st.alloc_entries,
                st.free_entries);

            space_map_close(sm);
        }
    }
    fputc(']', fp);

    if (out_total_entries != NULL)
        *out_total_entries = grand_total;
    if (out_valid_entries != NULL)
        *out_valid_entries = grand_valid;
}

int
vz_spa_get_vdev_metaslabs_json(
    vz_spa_t *handle,
    uint64_t vdev_id,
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

    /* Refresh metaslab group fragmentation across the class before reading class fragmentation. */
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

    boolean_t hist_active =
        spa_feature_is_active(spa, SPA_FEATURE_SPACEMAP_HISTOGRAM);
    boolean_t log_sm_active =
        spa_feature_is_active(spa, SPA_FEATURE_LOG_SPACEMAP);
    uint64_t unflushed_phys_obj = vz_vdev_unflushed_phys_obj(vd);

    char *buf = NULL;
    size_t len = 0;
    FILE *fp = open_memstream(&buf, &len);
    if (fp == NULL) {
        vz_set_err(err_buf, err_buf_len, "open_memstream failed");
        return (ENOMEM);
    }

    const char *vdev_type = (vd->vdev_ops != NULL && vd->vdev_ops->vdev_op_type[0] != '\0')
        ? vd->vdev_ops->vdev_op_type : "unknown";

    fputs("{\"pool\":", fp);
    vz_json_write_escaped_str(fp, spa_name(spa));
    fprintf(fp,
        ",\"vdev_id\":\"%" PRIu64 "\","
        "\"vdev_type\":",
        vd->vdev_id);
    vz_json_write_escaped_str(fp, vdev_type);
    fprintf(fp,
        ",\"vdev_guid\":\"%" PRIu64 "\","
        "\"vdev_guid_hex\":\"0x%016" PRIx64 "\","
        "\"vdev_path\":",
        vd->vdev_guid, vd->vdev_guid);
    if (vd->vdev_path != NULL)
        vz_json_write_escaped_str(fp, vd->vdev_path);
    else
        fputs("null", fp);

    fputs(",\"alloc_bias\":", fp);
    vz_json_write_escaped_str(fp, vz_alloc_bias_name(vd));

    fprintf(fp,
        ",\"is_concrete\":%s,"
        "\"ashift\":%" PRIu64 ","
        "\"asize\":\"%" PRIu64 "\","
        "\"alloc\":\"%" PRIu64 "\","
        "\"space\":\"%" PRIu64 "\","
        "\"metaslab_array\":\"%" PRIu64 "\","
        "\"metaslab_shift\":%" PRIu64 ","
        "\"metaslab_count\":\"%" PRIu64 "\","
        "\"ms_unflushed_phys_obj\":\"%" PRIu64 "\","
        "\"histogram_feature_active\":%s,"
        "\"log_spacemap_active\":%s,",
        vdev_is_concrete(vd) ? "true" : "false",
        vd->vdev_ashift,
        vd->vdev_asize,
        vd->vdev_stat.vs_alloc,
        vd->vdev_stat.vs_space,
        vd->vdev_ms_array,
        vd->vdev_ms_shift,
        vd->vdev_ms_count,
        unflushed_phys_obj,
        hist_active ? "true" : "false",
        log_sm_active ? "true" : "false");

    fputs("\"metaslab_group\":", fp);
    if (mg != NULL) {
        const char *class_name = (mc != NULL && mc->mc_name != NULL)
            ? mc->mc_name : "unknown";
        fputs("{\"class_name\":", fp);
        vz_json_write_escaped_str(fp, class_name);
        fprintf(fp,
            ",\"aliquot\":\"%" PRIu64 "\","
            "\"allocatable\":%s,"
            "\"initialized\":%s,"
            "\"no_free_space\":%s,"
            "\"ms_ready\":\"%" PRIu64 "\","
            "\"fragmentation\":",
            mg->mg_aliquot,
            mg->mg_allocatable ? "true" : "false",
            mg->mg_initialized ? "true" : "false",
            mg->mg_no_free_space ? "true" : "false",
            mg->mg_ms_ready);
        vz_write_frag_json(fp, mg_frag);
        fputs(",\"histogram\":", fp);
        vz_write_histogram_json(fp, mg->mg_histogram,
            ZFS_RANGE_TREE_HISTOGRAM_SIZE, 0);
        fputs(",\"class_fragmentation\":", fp);
        vz_write_frag_json(fp, mc_frag);
        fprintf(fp,
            ",\"class_alloc\":\"%" PRIu64 "\","
            "\"class_space\":\"%" PRIu64 "\","
            "\"class_histogram\":",
            mc != NULL ? metaslab_class_get_alloc(mc) : (uint64_t)0,
            mc != NULL ? metaslab_class_get_space(mc) : (uint64_t)0);
        if (mc != NULL) {
            vz_write_histogram_json(fp, mc->mc_histogram,
                ZFS_RANGE_TREE_HISTOGRAM_SIZE, 0);
        } else {
            fputs("[]", fp);
        }
        fputc('}', fp);
    } else {
        fputs("null", fp);
    }

    fputs(",\"metaslabs\":[", fp);
    if (vd->vdev_ms != NULL) {
        boolean_t first = B_TRUE;
        for (uint64_t m = 0; m < vd->vdev_ms_count; m++) {
            metaslab_t *msp = vd->vdev_ms[m];
            if (msp == NULL)
                continue;
            if (!first)
                fputc(',', fp);
            first = B_FALSE;
            vz_write_metaslab_summary_json(fp, spa, msp, hist_active, log_sm_active);
        }
    }
    fputs("],\"log_spacemaps\":", fp);

    uint64_t log_total_entries = 0;
    uint64_t log_valid_entries = 0;
    vz_write_pool_log_spacemaps_array_json(fp, spa, &log_total_entries, &log_valid_entries);

    fprintf(fp,
        ",\"log_spacemap_total_entries\":\"%" PRIu64 "\","
        "\"log_spacemap_valid_entries\":\"%" PRIu64 "\"}",
        log_total_entries, log_valid_entries);

    fclose(fp);
    *out_json = buf;
    if (json_len != NULL)
        *json_len = (int)len;
    return (0);
}

typedef struct vz_sm_collected_entry {
    uint64_t index;
    maptype_t type;
    uint64_t offset;
    uint64_t run;
    uint64_t txg;
    uint64_t sync_pass;
    boolean_t has_vdev;
    uint32_t vdev_id;
    boolean_t has_ms;
    uint64_t ms_id;
    boolean_t has_obsolete;
    boolean_t is_obsolete;
} vz_sm_collected_entry_t;

typedef struct vz_sm_iter_ctx {
    spa_t *spa;
    boolean_t is_log_sm;
    vz_spacemap_query_t query;
    uint32_t effective_limit;

    /* Unfiltered totals */
    uint64_t total_entries;
    uint64_t alloc_entries;
    uint64_t free_entries;
    uint64_t total_alloc_bytes;
    uint64_t total_free_bytes;
    int64_t  net_alloc_bytes;
    uint64_t valid_entries;
    uint64_t obsolete_entries;
    boolean_t has_txg_range;
    uint64_t min_txg;
    uint64_t max_txg;

    /* Unique TXG tracking (capped) */
    uint64_t txgs[VZ_MAX_TXG_LIST];
    size_t   txg_count;
    boolean_t txgs_truncated;

    /* Filtered totals & page buffer */
    uint64_t filtered_total;
    uint64_t filtered_alloc_entries;
    uint64_t filtered_free_entries;
    uint64_t filtered_alloc_bytes;
    uint64_t filtered_free_bytes;

    vz_sm_collected_entry_t *entries;
    size_t count;
    size_t cap;
    boolean_t oom;
} vz_sm_iter_ctx_t;

static void
vz_track_txg(vz_sm_iter_ctx_t *ctx, uint64_t txg)
{
    if (txg == 0)
        return;

    if (!ctx->has_txg_range) {
        ctx->has_txg_range = B_TRUE;
        ctx->min_txg = txg;
        ctx->max_txg = txg;
    } else {
        if (txg < ctx->min_txg)
            ctx->min_txg = txg;
        if (txg > ctx->max_txg)
            ctx->max_txg = txg;
    }

    /* Fast path: entries are usually grouped by TXG so check the tail first. */
    if (ctx->txg_count > 0 && ctx->txgs[ctx->txg_count - 1] == txg)
        return;

    for (size_t i = 0; i < ctx->txg_count; i++) {
        if (ctx->txgs[i] == txg)
            return;
    }
    if (ctx->txg_count < VZ_MAX_TXG_LIST) {
        ctx->txgs[ctx->txg_count++] = txg;
    } else {
        ctx->txgs_truncated = B_TRUE;
    }
}

static int
vz_u64_cmp(const void *a, const void *b)
{
    uint64_t ua = *(const uint64_t *)a;
    uint64_t ub = *(const uint64_t *)b;
    if (ua < ub) return (-1);
    if (ua > ub) return (1);
    return (0);
}

static int
vz_spacemap_iter_cb(space_map_entry_t *sme, void *arg)
{
    vz_sm_iter_ctx_t *ctx = (vz_sm_iter_ctx_t *)arg;
    uint64_t idx = ctx->total_entries++;

    if (sme->sme_type == SM_ALLOC) {
        ctx->alloc_entries++;
        ctx->total_alloc_bytes += sme->sme_run;
        ctx->net_alloc_bytes += (int64_t)sme->sme_run;
    } else {
        ctx->free_entries++;
        ctx->total_free_bytes += sme->sme_run;
        ctx->net_alloc_bytes -= (int64_t)sme->sme_run;
    }

    vz_track_txg(ctx, sme->sme_txg);

    boolean_t has_vdev = (sme->sme_vdev != SM_NO_VDEVID) ? B_TRUE : B_FALSE;
    boolean_t has_ms = B_FALSE;
    uint64_t ms_id = 0;
    boolean_t is_obsolete = B_FALSE;
    boolean_t has_obsolete = B_FALSE;

    if (ctx->is_log_sm) {
        if (vz_log_entry_resolve(ctx->spa, sme, &has_ms, &ms_id, &is_obsolete)) {
            has_obsolete = B_TRUE;
            if (is_obsolete)
                ctx->obsolete_entries++;
            else
                ctx->valid_entries++;
        }
    }

    /* Apply filters */
    if (ctx->query.op_filter == 1 && sme->sme_type != SM_ALLOC)
        return (0);
    if (ctx->query.op_filter == 2 && sme->sme_type != SM_FREE)
        return (0);
    if (ctx->query.has_txg && sme->sme_txg != ctx->query.txg)
        return (0);
    if (ctx->query.has_min_txg && sme->sme_txg < ctx->query.min_txg)
        return (0);
    if (ctx->query.has_max_txg && sme->sme_txg > ctx->query.max_txg)
        return (0);
    if (ctx->query.has_vdev_filter) {
        if (!has_vdev || (uint64_t)sme->sme_vdev != ctx->query.vdev_filter)
            return (0);
    }
    if (ctx->query.has_ms_filter) {
        if (!has_ms || ms_id != ctx->query.ms_filter)
            return (0);
    }
    if (ctx->query.only_valid && has_obsolete && is_obsolete)
        return (0);

    uint64_t matched_idx = ctx->filtered_total++;
    if (sme->sme_type == SM_ALLOC) {
        ctx->filtered_alloc_entries++;
        ctx->filtered_alloc_bytes += sme->sme_run;
    } else {
        ctx->filtered_free_entries++;
        ctx->filtered_free_bytes += sme->sme_run;
    }

    if (matched_idx < (uint64_t)ctx->query.offset)
        return (0);
    if (ctx->count >= (size_t)ctx->effective_limit)
        return (0);

    if (ctx->count == ctx->cap) {
        size_t new_cap = (ctx->cap == 0) ? 64 : ctx->cap * 2;
        if (new_cap > (size_t)ctx->effective_limit)
            new_cap = (size_t)ctx->effective_limit;
        vz_sm_collected_entry_t *next =
            realloc(ctx->entries, new_cap * sizeof (*next));
        if (next == NULL) {
            ctx->oom = B_TRUE;
            return (ENOMEM);
        }
        ctx->entries = next;
        ctx->cap = new_cap;
    }

    vz_sm_collected_entry_t *ent = &ctx->entries[ctx->count++];
    ent->index = idx;
    ent->type = sme->sme_type;
    ent->offset = sme->sme_offset;
    ent->run = sme->sme_run;
    ent->txg = sme->sme_txg;
    ent->sync_pass = sme->sme_sync_pass;
    ent->has_vdev = has_vdev;
    ent->vdev_id = sme->sme_vdev;
    ent->has_ms = has_ms;
    ent->ms_id = ms_id;
    ent->has_obsolete = has_obsolete;
    ent->is_obsolete = is_obsolete;
    return (0);
}

static void
vz_write_sm_iter_results_json(FILE *fp, const vz_sm_iter_ctx_t *ctx,
    int64_t sm_summary_alloc)
{
    boolean_t consistent = (ctx->net_alloc_bytes == sm_summary_alloc)
        ? B_TRUE : B_FALSE;
    boolean_t has_more =
        ((uint64_t)ctx->query.offset + (uint64_t)ctx->count < ctx->filtered_total)
        ? B_TRUE : B_FALSE;

    fprintf(fp,
        "\"offset\":%u,\"limit\":%u,"
        "\"total_entries\":\"%" PRIu64 "\","
        "\"alloc_entries\":\"%" PRIu64 "\","
        "\"free_entries\":\"%" PRIu64 "\","
        "\"total_alloc_bytes\":\"%" PRIu64 "\","
        "\"total_free_bytes\":\"%" PRIu64 "\","
        "\"net_alloc_bytes\":\"%" PRId64 "\","
        "\"consistent_with_summary\":%s,"
        "\"filtered_total\":\"%" PRIu64 "\","
        "\"filtered_alloc_entries\":\"%" PRIu64 "\","
        "\"filtered_free_entries\":\"%" PRIu64 "\","
        "\"filtered_alloc_bytes\":\"%" PRIu64 "\","
        "\"filtered_free_bytes\":\"%" PRIu64 "\","
        "\"has_more\":%s,",
        ctx->query.offset, ctx->effective_limit,
        ctx->total_entries,
        ctx->alloc_entries,
        ctx->free_entries,
        ctx->total_alloc_bytes,
        ctx->total_free_bytes,
        ctx->net_alloc_bytes,
        consistent ? "true" : "false",
        ctx->filtered_total,
        ctx->filtered_alloc_entries,
        ctx->filtered_free_entries,
        ctx->filtered_alloc_bytes,
        ctx->filtered_free_bytes,
        has_more ? "true" : "false");

    if (has_more) {
        fprintf(fp, "\"next_offset\":%" PRIu64 ",",
            (uint64_t)ctx->query.offset + (uint64_t)ctx->count);
    } else {
        fputs("\"next_offset\":null,", fp);
    }

    if (ctx->has_txg_range) {
        fprintf(fp, "\"min_txg\":\"%" PRIu64 "\",\"max_txg\":\"%" PRIu64 "\",",
            ctx->min_txg, ctx->max_txg);
    } else {
        fputs("\"min_txg\":null,\"max_txg\":null,", fp);
    }

    if (ctx->is_log_sm) {
        fprintf(fp,
            "\"valid_entries\":\"%" PRIu64 "\","
            "\"obsolete_entries\":\"%" PRIu64 "\",",
            ctx->valid_entries, ctx->obsolete_entries);
    } else {
        fputs("\"valid_entries\":null,\"obsolete_entries\":null,", fp);
    }

    /* Sorted unique TXGs */
    fputs("\"txgs\":[", fp);
    if (ctx->txg_count > 0) {
        uint64_t sorted[VZ_MAX_TXG_LIST];
        memcpy(sorted, ctx->txgs, ctx->txg_count * sizeof (uint64_t));
        if (ctx->txg_count > 1)
            qsort(sorted, ctx->txg_count, sizeof (uint64_t), vz_u64_cmp);
        for (size_t i = 0; i < ctx->txg_count; i++) {
            if (i > 0)
                fputc(',', fp);
            fprintf(fp, "\"%" PRIu64 "\"", sorted[i]);
        }
    }
    fprintf(fp, "],\"txgs_truncated\":%s,\"entries\":[",
        ctx->txgs_truncated ? "true" : "false");

    for (size_t i = 0; i < ctx->count; i++) {
        const vz_sm_collected_entry_t *e = &ctx->entries[i];
        uint64_t end_inc = (e->run > 0) ? (e->offset + e->run - 1) : e->offset;
        if (i > 0)
            fputc(',', fp);

        fprintf(fp,
            "{\"index\":\"%" PRIu64 "\","
            "\"op\":\"%s\","
            "\"offset\":\"%" PRIu64 "\",\"offset_hex\":\"0x%" PRIx64 "\","
            "\"end_offset\":\"%" PRIu64 "\",\"end_offset_hex\":\"0x%" PRIx64 "\","
            "\"length\":\"%" PRIu64 "\",\"length_hex\":\"0x%" PRIx64 "\","
            "\"txg\":\"%" PRIu64 "\","
            "\"sync_pass\":\"%" PRIu64 "\"",
            e->index,
            e->type == SM_ALLOC ? "alloc" : "free",
            e->offset, e->offset,
            end_inc, end_inc,
            e->run, e->run,
            e->txg,
            e->sync_pass);

        if (e->has_vdev)
            fprintf(fp, ",\"vdev_id\":\"%u\"", e->vdev_id);
        else
            fputs(",\"vdev_id\":null", fp);

        if (e->has_ms)
            fprintf(fp, ",\"metaslab_id\":\"%" PRIu64 "\"", e->ms_id);
        else
            fputs(",\"metaslab_id\":null", fp);

        if (e->has_obsolete)
            fprintf(fp, ",\"is_obsolete\":%s", e->is_obsolete ? "true" : "false");
        else
            fputs(",\"is_obsolete\":null", fp);

        fputc('}', fp);
    }
    fputc(']', fp);
}

int
vz_spa_get_metaslab_spacemap_json(
    vz_spa_t *handle,
    uint64_t vdev_id,
    uint64_t ms_id,
    const vz_spacemap_query_t *query_in,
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

    spa_t *spa = handle->spa;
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

    vz_sm_iter_ctx_t ctx;
    memset(&ctx, 0, sizeof (ctx));
    ctx.spa = spa;
    ctx.is_log_sm = B_FALSE;
    if (query_in != NULL)
        ctx.query = *query_in;

    ctx.effective_limit = ctx.query.limit;
    if (ctx.effective_limit == 0)
        ctx.effective_limit = VZ_DEFAULT_SM_LIMIT;
    if (ctx.effective_limit > VZ_MAX_SM_LIMIT)
        ctx.effective_limit = VZ_MAX_SM_LIMIT;

    if (sm != NULL && space_map_length(sm) > 0) {
        int err = space_map_iterate(sm, space_map_length(sm),
            vz_spacemap_iter_cb, &ctx);
        if (err != 0) {
            free(ctx.entries);
            vz_set_err(err_buf, err_buf_len,
                "space_map_iterate(obj %" PRIu64 ") failed: %s (%d)",
                space_map_object(sm), strerror(err), err);
            return (err);
        }
    }

    /* Optional live range tree inspection (matches `zdb -mmm`). */
    boolean_t has_rt = B_FALSE;
    uint64_t rt_segments = 0;
    uint64_t rt_largest = 0;
    uint64_t rt_free_space = 0;
    double rt_free_pct = 0.0;
    uint64_t rt_histogram[ZFS_RANGE_TREE_HISTOGRAM_SIZE];
    memset(rt_histogram, 0, sizeof (rt_histogram));

    if (ctx.query.load_range_tree) {
        mutex_enter(&msp->ms_lock);
        int lerr = metaslab_load(msp);
        if (lerr == 0 && msp->ms_allocatable != NULL) {
            has_rt = B_TRUE;
            rt_segments = zfs_btree_numnodes(&msp->ms_allocatable_by_size);
            rt_largest = metaslab_largest_allocatable(msp);
            rt_free_space = zfs_range_tree_space(msp->ms_allocatable);
            rt_free_pct = (msp->ms_size > 0)
                ? ((double)rt_free_space * 100.0 / (double)msp->ms_size) : 0.0;
            memcpy(rt_histogram, msp->ms_allocatable->rt_histogram,
                sizeof (rt_histogram));
            metaslab_unload(msp);
        }
        mutex_exit(&msp->ms_lock);
    }

    boolean_t hist_active =
        spa_feature_is_active(spa, SPA_FEATURE_SPACEMAP_HISTOGRAM);
    boolean_t log_sm_active =
        spa_feature_is_active(spa, SPA_FEATURE_LOG_SPACEMAP);

    char *buf = NULL;
    size_t len = 0;
    FILE *fp = open_memstream(&buf, &len);
    if (fp == NULL) {
        free(ctx.entries);
        vz_set_err(err_buf, err_buf_len, "open_memstream failed");
        return (ENOMEM);
    }

    fputs("{\"pool\":", fp);
    vz_json_write_escaped_str(fp, spa_name(spa));
    fprintf(fp, ",\"vdev_id\":\"%" PRIu64 "\",\"metaslab\":", vd->vdev_id);
    vz_write_metaslab_summary_json(fp, spa, msp, hist_active, log_sm_active);

    fputs(",\"range_tree\":", fp);
    if (has_rt) {
        fprintf(fp,
            "{\"segments\":\"%" PRIu64 "\","
            "\"largest_allocatable\":\"%" PRIu64 "\","
            "\"free_space\":\"%" PRIu64 "\","
            "\"free_pct\":%.4f,"
            "\"in_memory_histogram\":",
            rt_segments, rt_largest, rt_free_space, rt_free_pct);
        vz_write_histogram_json(fp, rt_histogram, ZFS_RANGE_TREE_HISTOGRAM_SIZE, 0);
        fputc('}', fp);
    } else {
        fputs("null", fp);
    }

    fputc(',', fp);
    vz_write_sm_iter_results_json(fp, &ctx,
        sm != NULL ? space_map_allocated(sm) : 0);
    fputc('}', fp);

    fclose(fp);
    free(ctx.entries);
    *out_json = buf;
    if (json_len != NULL)
        *json_len = (int)len;
    return (0);
}

int
vz_spa_get_log_spacemaps_json(
    vz_spa_t *handle,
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

    spa_t *spa = handle->spa;
    boolean_t active = spa_feature_is_active(spa, SPA_FEATURE_LOG_SPACEMAP);

    char *buf = NULL;
    size_t len = 0;
    FILE *fp = open_memstream(&buf, &len);
    if (fp == NULL) {
        vz_set_err(err_buf, err_buf_len, "open_memstream failed");
        return (ENOMEM);
    }

    fputs("{\"pool\":", fp);
    vz_json_write_escaped_str(fp, spa_name(spa));
    fprintf(fp, ",\"feature_active\":%s,\"log_spacemaps\":",
        active ? "true" : "false");

    uint64_t total_entries = 0;
    uint64_t valid_entries = 0;
    vz_write_pool_log_spacemaps_array_json(fp, spa, &total_entries, &valid_entries);

    fprintf(fp,
        ",\"total_entries\":\"%" PRIu64 "\","
        "\"valid_entries\":\"%" PRIu64 "\","
        "\"obsolete_entries\":\"%" PRIu64 "\"}",
        total_entries, valid_entries,
        total_entries >= valid_entries ? (total_entries - valid_entries) : (uint64_t)0);

    fclose(fp);
    *out_json = buf;
    if (json_len != NULL)
        *json_len = (int)len;
    return (0);
}

int
vz_spa_get_log_spacemap_entries_json(
    vz_spa_t *handle,
    uint64_t sm_obj,
    const vz_spacemap_query_t *query_in,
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

    vz_sm_iter_ctx_t ctx;
    memset(&ctx, 0, sizeof (ctx));
    ctx.spa = spa;
    ctx.is_log_sm = B_TRUE;
    if (query_in != NULL)
        ctx.query = *query_in;

    ctx.effective_limit = ctx.query.limit;
    if (ctx.effective_limit == 0)
        ctx.effective_limit = VZ_DEFAULT_SM_LIMIT;
    if (ctx.effective_limit > VZ_MAX_SM_LIMIT)
        ctx.effective_limit = VZ_MAX_SM_LIMIT;

    if (space_map_length(sm) > 0) {
        err = space_map_iterate(sm, space_map_length(sm),
            vz_spacemap_iter_cb, &ctx);
        if (err != 0) {
            space_map_close(sm);
            free(ctx.entries);
            vz_set_err(err_buf, err_buf_len,
                "space_map_iterate(log sm %" PRIu64 ") failed: %s (%d)",
                sm_obj, strerror(err), err);
            return (err);
        }
    }

    uint64_t sm_len = space_map_length(sm);
    int64_t sm_alloc = space_map_allocated(sm);
    uint32_t sm_blksz = sm->sm_blksz;
    space_map_close(sm);

    char *buf = NULL;
    size_t len = 0;
    FILE *fp = open_memstream(&buf, &len);
    if (fp == NULL) {
        free(ctx.entries);
        vz_set_err(err_buf, err_buf_len, "open_memstream failed");
        return (ENOMEM);
    }

    fputs("{\"pool\":", fp);
    vz_json_write_escaped_str(fp, spa_name(spa));
    fprintf(fp,
        ",\"sm_object\":\"%" PRIu64 "\","
        "\"log_txg\":\"%" PRIu64 "\","
        "\"nblocks\":\"%" PRIu64 "\","
        "\"mscount\":\"%" PRIu64 "\","
        "\"sm_length\":\"%" PRIu64 "\",\"sm_length_hex\":\"0x%" PRIx64 "\","
        "\"sm_alloc\":\"%" PRId64 "\",\"sm_alloc_hex\":\"0x%" PRIx64 "\","
        "\"sm_blksz\":%u,",
        target->sls_sm_obj,
        target->sls_txg,
        target->sls_nblocks,
        target->sls_mscount,
        sm_len, sm_len,
        sm_alloc, (uint64_t)sm_alloc,
        (unsigned)sm_blksz);

    vz_write_sm_iter_results_json(fp, &ctx, sm_alloc);
    fputc('}', fp);

    fclose(fp);
    free(ctx.entries);
    *out_json = buf;
    if (json_len != NULL)
        *json_len = (int)len;
    return (0);
}
