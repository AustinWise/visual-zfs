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

void
vz_free_str(char *str)
{
    free(str);
}

int
vz_discover_pools_json(
    const char *search_dir,
    const char *cachefile,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len)
{
    if (!vz_initialized) {
        vz_set_err(err_buf, err_buf_len, "libzpool is not initialized");
        return (EINVAL);
    }
    if (out_json == NULL) {
        vz_set_err(err_buf, err_buf_len, "out_json pointer is NULL");
        return (EINVAL);
    }
    *out_json = NULL;
    if (json_len != NULL)
        *json_len = 0;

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

    nvlist_t *pools = zpool_search_import(&lpch, &args);
    free(dir_copy);

    if (pools == NULL) {
        /* No pools found is not an error; return empty JSON object. */
        *out_json = strdup("{}");
        if (*out_json == NULL) {
            vz_set_err(err_buf, err_buf_len, "out of memory");
            return (ENOMEM);
        }
        if (json_len != NULL)
            *json_len = 2;
        return (0);
    }

    int len = 0;
    char *json = vz_nvlist_to_json(pools, &len);
    nvlist_free(pools);

    if (json == NULL) {
        vz_set_err(err_buf, err_buf_len, "failed to serialize discovered pools");
        return (ENOMEM);
    }

    *out_json = json;
    if (json_len != NULL)
        *json_len = len;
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
    error = spa_open(pool_name, &spa, FTAG);
    if (error != 0) {
        vz_set_err(err_buf, err_buf_len,
            "spa_open('%s') failed: %s (%d)",
            pool_name, strerror(error), error);
        return (error);
    }

    vz_spa_t *handle = calloc(1, sizeof (*handle));
    if (handle == NULL) {
        spa_close(spa, FTAG);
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
        spa_close(handle->spa, FTAG);
        handle->spa = NULL;
    }
    free(handle);
}

int
vz_spa_get_summary(
    vz_spa_t *handle,
    vz_pool_info_t *out,
    char **out_config_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || out == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid spa handle or output pointer");
        return (EINVAL);
    }

    spa_t *spa = handle->spa;
    memset(out, 0, sizeof (*out));
    if (out_config_json != NULL)
        *out_config_json = NULL;
    if (json_len != NULL)
        *json_len = 0;

    spa_config_enter(spa, SCL_CONFIG, FTAG, RW_READER);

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

    if (out_config_json != NULL) {
        nvlist_t *cfg = spa_config_generate(spa, NULL, -1ULL, B_TRUE);
        if (cfg != NULL) {
            *out_config_json = vz_nvlist_to_json(cfg, json_len);
            nvlist_free(cfg);
        } else if (spa->spa_config != NULL) {
            *out_config_json = vz_nvlist_to_json(spa->spa_config, json_len);
        }
    }

    spa_config_exit(spa, SCL_CONFIG, FTAG);
    return (0);
}

static const char *
vz_vdev_state_name(uint64_t state)
{
    switch (state) {
    case VDEV_STATE_UNKNOWN:  return ("UNKNOWN");
    case VDEV_STATE_CLOSED:   return ("CLOSED");
    case VDEV_STATE_OFFLINE:  return ("OFFLINE");
    case VDEV_STATE_REMOVED:  return ("REMOVED");
    case VDEV_STATE_CANT_OPEN: return ("CANT_OPEN");
    case VDEV_STATE_FAULTED:  return ("FAULTED");
    case VDEV_STATE_DEGRADED: return ("DEGRADED");
    case VDEV_STATE_HEALTHY:  return ("HEALTHY");
    default:                  return ("UNKNOWN");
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

static void
vz_vdev_write_json(FILE *fp, vdev_t *vd, const char *role)
{
    const char *vtype = (vd->vdev_ops != NULL && vd->vdev_ops->vdev_op_type[0] != '\0')
        ? vd->vdev_ops->vdev_op_type
        : "unknown";
    boolean_t is_leaf = (vd->vdev_ops != NULL && vd->vdev_ops->vdev_op_leaf);

    fprintf(fp,
        "{\"id\":\"%" PRIu64 "\",\"guid\":\"%" PRIu64 "\",\"guid_hex\":\"0x%016" PRIx64 "\","
        "\"type\":",
        vd->vdev_id, vd->vdev_guid, vd->vdev_guid);
    vz_json_write_escaped_str(fp, vtype);

    fputs(",\"role\":", fp);
    vz_json_write_escaped_str(fp, role);

    fprintf(fp,
        ",\"is_leaf\":%s,\"state\":%" PRIu64 ",\"state_name\":",
        is_leaf ? "true" : "false",
        vd->vdev_state);
    vz_json_write_escaped_str(fp, vz_vdev_state_name(vd->vdev_state));

    fputs(",\"path\":", fp);
    if (vd->vdev_path != NULL)
        vz_json_write_escaped_str(fp, vd->vdev_path);
    else
        fputs("null", fp);

    fputs(",\"devid\":", fp);
    if (vd->vdev_devid != NULL)
        vz_json_write_escaped_str(fp, vd->vdev_devid);
    else
        fputs("null", fp);

    fprintf(fp,
        ",\"ashift\":%" PRIu64 ",\"asize\":\"%" PRIu64 "\",\"psize\":\"%" PRIu64 "\","
        "\"alloc\":\"%" PRIu64 "\",\"space\":\"%" PRIu64 "\","
        "\"create_txg\":\"%" PRIu64 "\","
        "\"is_log\":%s,\"is_spare\":%s,\"is_l2cache\":%s,\"is_hole\":%s,"
        "\"alloc_bias\":",
        vd->vdev_ashift,
        vd->vdev_asize,
        vd->vdev_psize,
        vd->vdev_stat.vs_alloc,
        vd->vdev_stat.vs_space,
        vd->vdev_crtxg,
        vd->vdev_islog ? "true" : "false",
        vd->vdev_isspare ? "true" : "false",
        vd->vdev_isl2cache ? "true" : "false",
        vd->vdev_ishole ? "true" : "false");
    vz_json_write_escaped_str(fp, vz_alloc_bias_name(vd->vdev_alloc_bias));

    fprintf(fp,
        ",\"metaslab_array\":\"%" PRIu64 "\",\"metaslab_shift\":%" PRIu64 ","
        "\"metaslab_count\":\"%" PRIu64 "\","
        "\"root_zap\":\"%" PRIu64 "\",\"top_zap\":\"%" PRIu64 "\",\"leaf_zap\":\"%" PRIu64 "\","
        "\"read_errors\":\"%" PRIu64 "\",\"write_errors\":\"%" PRIu64 "\",\"checksum_errors\":\"%" PRIu64 "\","
        "\"children\":[",
        vd->vdev_ms_array,
        vd->vdev_ms_shift,
        vd->vdev_ms_count,
        vd->vdev_root_zap,
        vd->vdev_top_zap,
        vd->vdev_leaf_zap,
        vd->vdev_stat.vs_read_errors,
        vd->vdev_stat.vs_write_errors,
        vd->vdev_stat.vs_checksum_errors);

    for (uint64_t i = 0; i < vd->vdev_children; i++) {
        if (i > 0) fputc(',', fp);
        vdev_t *child = vd->vdev_child[i];
        const char *child_role = "data";
        if (child->vdev_islog)
            child_role = "log";
        else if (child->vdev_alloc_bias == VDEV_BIAS_SPECIAL)
            child_role = "special";
        else if (child->vdev_alloc_bias == VDEV_BIAS_DEDUP)
            child_role = "dedup";
        else if (strcmp(role, "root") != 0)
            child_role = role;
        vz_vdev_write_json(fp, child, child_role);
    }

    fputs("]}", fp);
}

int
vz_spa_get_vdev_tree_json(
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
    char *buf = NULL;
    size_t len = 0;
    FILE *fp = open_memstream(&buf, &len);
    if (fp == NULL) {
        vz_set_err(err_buf, err_buf_len, "open_memstream failed");
        return (ENOMEM);
    }

    spa_config_enter(spa, SCL_CONFIG, FTAG, RW_READER);

    fputs("{\"pool\":", fp);
    vz_json_write_escaped_str(fp, spa_name(spa));
    fprintf(fp, ",\"guid\":\"%" PRIu64 "\",\"root\":", spa_guid(spa));

    if (spa->spa_root_vdev != NULL) {
        vz_vdev_write_json(fp, spa->spa_root_vdev, "root");
    } else {
        fputs("null", fp);
    }

    fputs(",\"spares\":[", fp);
    for (int i = 0; i < spa->spa_spares.sav_count; i++) {
        if (i > 0) fputc(',', fp);
        vz_vdev_write_json(fp, spa->spa_spares.sav_vdevs[i], "spare");
    }

    fputs("],\"l2cache\":[", fp);
    for (int i = 0; i < spa->spa_l2cache.sav_count; i++) {
        if (i > 0) fputc(',', fp);
        vz_vdev_write_json(fp, spa->spa_l2cache.sav_vdevs[i], "cache");
    }

    fputs("],\"config\":", fp);
    nvlist_t *cfg = spa_config_generate(spa, NULL, -1ULL, B_TRUE);
    if (cfg != NULL) {
        vz_nvlist_write_json(fp, cfg);
        nvlist_free(cfg);
    } else {
        vz_nvlist_write_json(fp, spa->spa_config);
    }

    fputc('}', fp);

    spa_config_exit(spa, SCL_CONFIG, FTAG);
    fclose(fp);

    *out_json = buf;
    if (json_len != NULL)
        *json_len = (int)len;
    return (0);
}
