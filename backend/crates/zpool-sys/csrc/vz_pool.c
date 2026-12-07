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
#include <sys/vdev.h>
#include <sys/vdev_impl.h>
#include <sys/arc_impl.h>
#include <libnvpair.h>
#include <libzutil.h>

extern int reference_tracking_enable;
extern boolean_t spa_load_verify_dryrun;
extern boolean_t spa_mode_readable_spacemaps;

static boolean_t vz_initialized = B_FALSE;
static const char VZ_SPA_TAG[] = "vz_spa_handle";
static const char VZ_CFG_LOCK_TAG[] = "vz_spa_cfg_read";

static int
vz_dummy_get_file_info(dmu_object_type_t bonustype, const void *data,
    zfs_file_info_t *zoi)
{
    (void) data;
    (void) zoi;

    if (bonustype != DMU_OT_ZNODE && bonustype != DMU_OT_SA)
        return (ENOENT);

    return (ENOTSUP);
}

int
vz_init(uint64_t arc_max_bytes)
{
    if (vz_initialized)
        return (0);

    if (arc_max_bytes > 0) {
        uint64_t arc_min = 2ULL << SPA_MAXBLOCKSHIFT;
        if (arc_min > arc_max_bytes)
            arc_min = arc_max_bytes;
        zfs_arc_min = arc_min;
        zfs_arc_max = arc_max_bytes;
    }

    reference_tracking_enable = B_FALSE;
    spa_load_verify_dryrun = B_TRUE;
    spa_mode_readable_spacemaps = B_TRUE;

    dmu_objset_register_type(DMU_OST_ZFS, vz_dummy_get_file_info);
    kernel_init(SPA_MODE_READ);
    vz_initialized = B_TRUE;
    return (0);
}

void
vz_fini(void)
{
    if (!vz_initialized)
        return;

    kernel_fini();
    vz_initialized = B_FALSE;
}

int
vz_discover_pools(
    const char *search_dir,
    const char *cachefile,
    nvlist_t **out_pools,
    char *err_buf,
    size_t err_buf_len)
{
    if (!vz_initialized) {
        vz_set_err(err_buf, err_buf_len, "libzpool is not initialized");
        return (EINVAL);
    }
    if (out_pools == NULL) {
        vz_set_err(err_buf, err_buf_len, "out_pools pointer is NULL");
        return (EINVAL);
    }
    *out_pools = NULL;

    importargs_t args;
    memset(&args, 0, sizeof (args));
    args.can_be_active = B_TRUE;

    char *dir_copy = NULL;
    char *paths[1] = { NULL };

    if (search_dir != NULL && search_dir[0] != '\0') {
        dir_copy = strdup(search_dir);
        if (dir_copy == NULL) {
            vz_set_err(err_buf, err_buf_len, "out of memory");
            return (ENOMEM);
        }
        paths[0] = dir_copy;
        args.paths = 1;
        args.path = paths;
    } else if (cachefile != NULL && cachefile[0] != '\0') {
        args.cachefile = cachefile;
    }

    libpc_handle_t lpch;
    memset(&lpch, 0, sizeof (lpch));
    lpch.lpc_ops = &libzpool_config_ops;
    lpch.lpc_printerr = B_FALSE;

    *out_pools = zpool_search_import(&lpch, &args);
    free(dir_copy);
    return (0);
}

int
vz_spa_open(
    const char *pool_name,
    const char *search_dir,
    const char *cachefile,
    vz_spa_t **out_spa,
    char *err_buf,
    size_t err_buf_len)
{
    if (!vz_initialized) {
        vz_set_err(err_buf, err_buf_len, "libzpool is not initialized");
        return (EINVAL);
    }
    if (pool_name == NULL || pool_name[0] == '\0' || out_spa == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid pool_name or out_spa");
        return (EINVAL);
    }
    *out_spa = NULL;

    int error = 0;

    boolean_t has_dir = (search_dir != NULL && search_dir[0] != '\0');
    boolean_t has_cache = (cachefile != NULL && cachefile[0] != '\0');

    if (has_dir || has_cache) {
        char *dir_copy = NULL;
        char *paths[1] = { NULL };
        importargs_t args;
        memset(&args, 0, sizeof (args));
        args.can_be_active = B_TRUE;

        if (has_dir) {
            dir_copy = strdup(search_dir);
            if (dir_copy == NULL) {
                vz_set_err(err_buf, err_buf_len, "out of memory");
                return (ENOMEM);
            }
            paths[0] = dir_copy;
            args.paths = 1;
            args.path = paths;
        } else {
            args.cachefile = cachefile;
        }

        libpc_handle_t lpch;
        memset(&lpch, 0, sizeof (lpch));
        lpch.lpc_ops = &libzpool_config_ops;
        lpch.lpc_printerr = B_FALSE;

        nvlist_t *cfg = NULL;
        error = zpool_find_config(&lpch, pool_name, &cfg, &args);
        free(dir_copy);

        if (error != 0) {
            vz_set_err(err_buf, err_buf_len,
                "zpool_find_config('%s') failed: %s (%d)",
                pool_name, strerror(error), error);
            return (error);
        }

        char *pool_copy = strdup(pool_name);
        if (pool_copy == NULL) {
            nvlist_free(cfg);
            vz_set_err(err_buf, err_buf_len, "out of memory");
            return (ENOMEM);
        }

        error = spa_import(pool_copy, cfg, NULL, ZFS_IMPORT_SKIP_MMP);
        free(pool_copy);
        nvlist_free(cfg);

        if (error != 0 && error != EEXIST) {
            vz_set_err(err_buf, err_buf_len,
                "spa_import('%s') failed: %s (%d)",
                pool_name, strerror(error), error);
            return (error);
        }
    }

    spa_t *spa = NULL;
    error = spa_open(pool_name, &spa, VZ_SPA_TAG);
    if (error != 0) {
        vz_set_err(err_buf, err_buf_len,
            "spa_open('%s') failed: %s (%d)",
            pool_name, strerror(error), error);
        return (error);
    }

    vz_spa_t *handle = calloc(1, sizeof (*handle));
    if (handle == NULL) {
        spa_close(spa, VZ_SPA_TAG);
        vz_set_err(err_buf, err_buf_len, "out of memory");
        return (ENOMEM);
    }
    handle->spa = spa;
    *out_spa = handle;
    return (0);
}

void
vz_spa_close(vz_spa_t *handle)
{
    if (handle == NULL)
        return;
    if (handle->spa != NULL) {
        spa_close(handle->spa, VZ_SPA_TAG);
        handle->spa = NULL;
    }
    free(handle);
}

int
vz_spa_clone_config(vz_spa_t *handle, nvlist_t **out_config)
{
    if (out_config == NULL)
        return (EINVAL);
    *out_config = NULL;
    if (handle == NULL || handle->spa == NULL)
        return (EINVAL);

    spa_t *spa = handle->spa;
    nvlist_t *cfg = spa_config_generate(spa, NULL, -1ULL, B_TRUE);
    if (cfg != NULL) {
        *out_config = cfg;
        return (0);
    }
    if (spa->spa_config != NULL) {
        return (nvlist_dup(spa->spa_config, out_config, 0));
    }
    return (0);
}

int
vz_spa_get_summary(
    vz_spa_t *handle,
    vz_pool_info_t *out,
    nvlist_t **out_config,
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || out == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid spa handle or output pointer");
        return (EINVAL);
    }

    spa_t *spa = handle->spa;
    memset(out, 0, sizeof (*out));
    if (out_config != NULL)
        *out_config = NULL;

    spa_config_enter(spa, SCL_CONFIG, VZ_CFG_LOCK_TAG, RW_READER);

    const char *name = spa_name(spa);
    if (name != NULL) {
        (void) snprintf(out->name, sizeof (out->name), "%s", name);
    }

    out->guid = spa_guid(spa);
    out->version = spa_version(spa);
    out->state = (uint64_t)spa_state(spa);
    out->root_vdev_children =
        (spa->spa_root_vdev != NULL) ? spa->spa_root_vdev->vdev_children : 0;
    out->min_ashift = spa->spa_min_ashift;
    out->max_ashift = spa->spa_max_ashift;
    out->config_txg = spa->spa_config_txg;

    vz_decode_uberblock(&spa->spa_uberblock, 0, 1, 1, &out->uberblock);

    if (out_config != NULL) {
        (void) vz_spa_clone_config(handle, out_config);
    }

    spa_config_exit(spa, SCL_CONFIG, VZ_CFG_LOCK_TAG);
    return (0);
}

void
vz_spa_config_enter_read(vz_spa_t *handle)
{
    if (handle != NULL && handle->spa != NULL) {
        spa_config_enter(handle->spa, SCL_CONFIG, VZ_CFG_LOCK_TAG, RW_READER);
    }
}

void
vz_spa_config_exit_read(vz_spa_t *handle)
{
    if (handle != NULL && handle->spa != NULL) {
        spa_config_exit(handle->spa, SCL_CONFIG, VZ_CFG_LOCK_TAG);
    }
}

const char *
vz_spa_name_ptr(const vz_spa_t *handle)
{
    if (handle == NULL || handle->spa == NULL)
        return ("");
    const char *n = spa_name(handle->spa);
    return (n != NULL ? n : "");
}

uint64_t
vz_spa_guid_val(const vz_spa_t *handle)
{
    if (handle == NULL || handle->spa == NULL)
        return (0);
    return (spa_guid(handle->spa));
}

const vz_vdev_t *
vz_spa_root_vdev(const vz_spa_t *handle)
{
    if (handle == NULL || handle->spa == NULL)
        return (NULL);
    return ((const vz_vdev_t *)handle->spa->spa_root_vdev);
}

size_t
vz_spa_spares_count(const vz_spa_t *handle)
{
    if (handle == NULL || handle->spa == NULL || handle->spa->spa_spares.sav_count < 0)
        return (0);
    return ((size_t)handle->spa->spa_spares.sav_count);
}

const vz_vdev_t *
vz_spa_spare_at(const vz_spa_t *handle, size_t idx)
{
    if (handle == NULL || handle->spa == NULL)
        return (NULL);
    if (idx >= vz_spa_spares_count(handle))
        return (NULL);
    return ((const vz_vdev_t *)handle->spa->spa_spares.sav_vdevs[idx]);
}

size_t
vz_spa_l2cache_count(const vz_spa_t *handle)
{
    if (handle == NULL || handle->spa == NULL || handle->spa->spa_l2cache.sav_count < 0)
        return (0);
    return ((size_t)handle->spa->spa_l2cache.sav_count);
}

const vz_vdev_t *
vz_spa_l2cache_at(const vz_spa_t *handle, size_t idx)
{
    if (handle == NULL || handle->spa == NULL)
        return (NULL);
    if (idx >= vz_spa_l2cache_count(handle))
        return (NULL);
    return ((const vz_vdev_t *)handle->spa->spa_l2cache.sav_vdevs[idx]);
}

static const char *
vz_vdev_state_name(uint64_t state)
{
    switch (state) {
    case VDEV_STATE_UNKNOWN:   return ("UNKNOWN");
    case VDEV_STATE_CLOSED:    return ("CLOSED");
    case VDEV_STATE_OFFLINE:   return ("OFFLINE");
    case VDEV_STATE_REMOVED:   return ("REMOVED");
    case VDEV_STATE_CANT_OPEN: return ("CANT_OPEN");
    case VDEV_STATE_FAULTED:   return ("FAULTED");
    case VDEV_STATE_DEGRADED:  return ("DEGRADED");
    case VDEV_STATE_HEALTHY:   return ("HEALTHY");
    default:                   return ("UNKNOWN");
    }
}

static const char *
vz_alloc_bias_name(vdev_alloc_bias_t bias)
{
    switch (bias) {
    case VDEV_BIAS_NONE:    return ("none");
    case VDEV_BIAS_LOG:     return ("log");
    case VDEV_BIAS_SPECIAL: return ("special");
    case VDEV_BIAS_DEDUP:   return ("dedup");
    default:                return ("unknown");
    }
}

void
vz_vdev_get_info(const vz_vdev_t *raw_vd, vz_vdev_info_t *out)
{
    memset(out, 0, sizeof (*out));
    if (raw_vd == NULL)
        return;

    const vdev_t *vd = (const vdev_t *)raw_vd;
    out->id = vd->vdev_id;
    out->guid = vd->vdev_guid;
    out->state = vd->vdev_state;
    out->ashift = vd->vdev_ashift;
    out->asize = vd->vdev_asize;
    out->psize = vd->vdev_psize;
    out->alloc = vd->vdev_stat.vs_alloc;
    out->space = vd->vdev_stat.vs_space;
    out->create_txg = vd->vdev_crtxg;
    out->metaslab_array = vd->vdev_ms_array;
    out->metaslab_shift = vd->vdev_ms_shift;
    out->metaslab_count = vd->vdev_ms_count;
    out->root_zap = vd->vdev_root_zap;
    out->top_zap = vd->vdev_top_zap;
    out->leaf_zap = vd->vdev_leaf_zap;
    out->read_errors = vd->vdev_stat.vs_read_errors;
    out->write_errors = vd->vdev_stat.vs_write_errors;
    out->checksum_errors = vd->vdev_stat.vs_checksum_errors;
    out->children_count = vd->vdev_children;

    out->is_leaf = (vd->vdev_ops != NULL && vd->vdev_ops->vdev_op_leaf) ? 1 : 0;
    out->is_log = vd->vdev_islog ? 1 : 0;
    out->is_spare = vd->vdev_isspare ? 1 : 0;
    out->is_l2cache = vd->vdev_isl2cache ? 1 : 0;
    out->is_hole = vd->vdev_ishole ? 1 : 0;
    out->is_alloc_special = (vd->vdev_alloc_bias == VDEV_BIAS_SPECIAL) ? 1 : 0;
    out->is_alloc_dedup = (vd->vdev_alloc_bias == VDEV_BIAS_DEDUP) ? 1 : 0;

    out->vdev_type = (vd->vdev_ops != NULL && vd->vdev_ops->vdev_op_type[0] != '\0')
        ? vd->vdev_ops->vdev_op_type
        : "unknown";
    out->state_name = vz_vdev_state_name(vd->vdev_state);
    out->alloc_bias = vz_alloc_bias_name(vd->vdev_alloc_bias);
    out->path = vd->vdev_path;
    out->devid = vd->vdev_devid;
}

const vz_vdev_t *
vz_vdev_child_at(const vz_vdev_t *raw_vd, uint64_t idx)
{
    if (raw_vd == NULL)
        return (NULL);
    const vdev_t *vd = (const vdev_t *)raw_vd;
    if (idx >= vd->vdev_children || vd->vdev_child == NULL)
        return (NULL);
    return ((const vz_vdev_t *)vd->vdev_child[idx]);
}
