#ifndef VZ_COMMON_H
#define VZ_COMMON_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VZ_MAX_POOL_NAME 256

typedef struct vz_pool_info {
    char     name[VZ_MAX_POOL_NAME];
    uint64_t guid;
    uint64_t version;
    uint64_t state;
    uint64_t ub_txg;
    uint64_t ub_timestamp;
    uint64_t ub_version;
    uint64_t ub_guid_sum;
    uint64_t root_vdev_children;
    uint64_t min_ashift;
    uint64_t max_ashift;
} vz_pool_info_t;

/*
 * Initialize userspace libzpool in strictly read-only mode (SPA_MODE_READ).
 * Must be called once before any other vz_* functions.
 * arc_max_bytes: if non-zero, caps zfs_arc_max to this value (e.g. 256 MiB).
 * Returns 0 on success, or an errno value on error.
 */
int vz_init(uint64_t arc_max_bytes);

/*
 * Shut down userspace libzpool cleanly via kernel_fini().
 */
void vz_fini(void);

/*
 * Open a pool strictly read-only and extract basic metadata.
 *
 * pool_name:   Name of the ZFS pool to inspect.
 * search_dir:  Optional directory containing vdev image files or block devices
 *              (equivalent to `zdb -e -p <search_dir>`). Pass NULL or "" to
 *              open directly from the default cachefile / already-imported state.
 * out:         Output struct populated on success.
 * err_buf:     Optional buffer for human-readable error context.
 * err_buf_len: Size of err_buf in bytes.
 *
 * Returns 0 on success, or a positive errno value on failure.
 */
int vz_get_pool_info(
    const char *pool_name,
    const char *search_dir,
    vz_pool_info_t *out,
    char *err_buf,
    size_t err_buf_len
);

#ifdef __cplusplus
}
#endif

#endif /* VZ_COMMON_H */
