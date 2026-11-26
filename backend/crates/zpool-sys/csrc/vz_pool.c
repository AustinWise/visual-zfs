#include "vz_common.h"

#include <errno.h>
#include <stdarg.h>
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

static void
vz_set_err(char *err_buf, size_t err_buf_len, const char *fmt, ...)
{
    if (err_buf == NULL || err_buf_len == 0)
        return;

    va_list ap;
    va_start(ap, fmt);
    (void) vsnprintf(err_buf, err_buf_len, fmt, ap);
    va_end(ap);
}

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

    /*
     * Mirror zdb.c tunables for safe, read-only inspection of both
     * file-backed and active pools.
     */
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
vz_get_pool_info(
    const char *pool_name,
    const char *search_dir,
    vz_pool_info_t *out,
    char *err_buf,
    size_t err_buf_len)
{
    if (!vz_initialized) {
        vz_set_err(err_buf, err_buf_len, "libzpool is not initialized");
        return (EINVAL);
    }

    if (pool_name == NULL || pool_name[0] == '\0' || out == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid pool_name or output pointer");
        return (EINVAL);
    }

    memset(out, 0, sizeof (*out));

    int error = 0;

    if (search_dir != NULL && search_dir[0] != '\0') {
        char *dir_copy = strdup(search_dir);
        if (dir_copy == NULL) {
            vz_set_err(err_buf, err_buf_len, "out of memory");
            return (ENOMEM);
        }

        char *paths[1] = { dir_copy };
        importargs_t args;
        memset(&args, 0, sizeof (args));
        args.paths = 1;
        args.path = paths;
        args.can_be_active = B_TRUE;

        libpc_handle_t lpch = {
            .lpc_lib_handle = NULL,
            .lpc_ops = &libzpool_config_ops,
            .lpc_printerr = B_FALSE
        };

        nvlist_t *cfg = NULL;
        error = zpool_find_config(&lpch, pool_name, &cfg, &args);
        free(dir_copy);

        if (error != 0) {
            vz_set_err(err_buf, err_buf_len,
                "zpool_find_config('%s', '%s') failed: %s (%d)",
                pool_name, search_dir, strerror(error), error);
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

    const char *name = spa_name(spa);
    if (name != NULL) {
        (void) snprintf(out->name, sizeof (out->name), "%s", name);
    }

    out->guid = spa_guid(spa);
    out->version = spa_version(spa);
    out->state = (uint64_t)spa_state(spa);
    out->ub_txg = spa->spa_uberblock.ub_txg;
    out->ub_timestamp = spa->spa_uberblock.ub_timestamp;
    out->ub_version = spa->spa_uberblock.ub_version;
    out->ub_guid_sum = spa->spa_uberblock.ub_guid_sum;
    out->root_vdev_children =
        (spa->spa_root_vdev != NULL) ? spa->spa_root_vdev->vdev_children : 0;
    out->min_ashift = spa->spa_min_ashift;
    out->max_ashift = spa->spa_max_ashift;

    spa_close(spa, FTAG);
    return (0);
}
