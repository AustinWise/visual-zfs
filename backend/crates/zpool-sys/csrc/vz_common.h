#ifndef VZ_COMMON_H
#define VZ_COMMON_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VZ_MAX_POOL_NAME 256
#define VZ_MAX_TYPE_NAME 64
#define VZ_MAX_ALGO_NAME 32
#define VZ_MAX_BP_STR    512

/* Opaque handle to an open read-only spa_t. */
typedef struct vz_spa vz_spa_t;

typedef struct vz_dva {
    uint64_t vdev;
    uint64_t offset;
    uint64_t asize;
    uint64_t grid;
    uint8_t  gang;
    uint8_t  _pad[7];
} vz_dva_t;

typedef struct vz_blkptr {
    uint8_t  is_hole;
    uint8_t  is_embedded;
    uint8_t  is_gang;
    uint8_t  is_encrypted;
    uint8_t  is_dedup;
    uint8_t  byteorder;      /* 0 = big-endian, 1 = little-endian */
    uint8_t  level;
    uint8_t  type_id;
    uint8_t  compress_id;
    uint8_t  checksum_id;
    uint8_t  ndvas;
    uint8_t  _pad[5];
    uint64_t lsize;
    uint64_t psize;
    uint64_t asize;
    uint64_t logical_birth;
    uint64_t physical_birth;
    uint64_t fill;
    uint64_t cksum[4];
    vz_dva_t dvas[3];
    char     type_name[VZ_MAX_TYPE_NAME];
    char     compress_name[VZ_MAX_ALGO_NAME];
    char     checksum_name[VZ_MAX_ALGO_NAME];
    char     formatted[VZ_MAX_BP_STR];
} vz_blkptr_t;

typedef struct vz_uberblock {
    uint32_t    slot;
    uint8_t     valid;
    uint8_t     checksum_valid;
    uint8_t     _pad[2];
    uint64_t    magic;
    uint64_t    version;
    uint64_t    txg;
    uint64_t    guid_sum;
    uint64_t    timestamp;
    uint64_t    software_version;
    uint64_t    mmp_magic;
    uint64_t    mmp_delay;
    uint64_t    mmp_config;
    uint64_t    checkpoint_txg;
    uint64_t    raidz_reflow_state;
    uint64_t    raidz_reflow_offset;
    vz_blkptr_t rootbp;
} vz_uberblock_t;

typedef struct vz_pool_info {
    char           name[VZ_MAX_POOL_NAME];
    uint64_t       guid;
    uint64_t       version;
    uint64_t       state;
    uint64_t       root_vdev_children;
    uint64_t       min_ashift;
    uint64_t       max_ashift;
    uint64_t       config_txg;
    vz_uberblock_t uberblock;
} vz_pool_info_t;

/*
 * Initialize userspace libzpool in strictly read-only mode (SPA_MODE_READ).
 * Must be called once before any other vz_* functions.
 */
int vz_init(uint64_t arc_max_bytes);

/*
 * Shut down userspace libzpool cleanly via kernel_fini().
 */
void vz_fini(void);

/*
 * Free a heap-allocated string returned by any vz_* function.
 */
void vz_free_str(char *str);

/*
 * Discover available pools from a search directory and/or cachefile.
 * On success, *out_json is set to a heap-allocated JSON string (object mapping
 * pool name -> config nvlist JSON) that the caller must free with vz_free_str().
 */
int vz_discover_pools_json(
    const char *search_dir,
    const char *cachefile,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len
);

/*
 * Open a pool strictly read-only and return an opaque vz_spa_t handle.
 * Caller must close the handle with vz_spa_close().
 */
int vz_spa_open(
    const char *pool_name,
    const char *search_dir,
    const char *cachefile,
    vz_spa_t **out_spa,
    char *err_buf,
    size_t err_buf_len
);

/*
 * Close an open vz_spa_t handle.
 */
void vz_spa_close(vz_spa_t *spa);

/*
 * Extract pool summary, active uberblock, and MOS config nvlist JSON from an
 * open spa handle. Caller must free *out_config_json (if non-NULL) via vz_free_str().
 */
int vz_spa_get_summary(
    vz_spa_t *spa,
    vz_pool_info_t *out,
    char **out_config_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len
);

/*
 * Extract the full hierarchical vdev tree (root, data, log, spares, l2cache)
 * plus pool config nvlist as a JSON string. Caller must free *out_json via vz_free_str().
 */
int vz_spa_get_vdev_tree_json(
    vz_spa_t *spa,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len
);

/*
 * Read all 4 vdev labels (L0-L3) and their uberblock ring buffers directly from
 * a block device or image file (equivalent to `zdb -lu <path>`), without importing
 * any pool. Caller must free *out_json via vz_free_str().
 */
int vz_read_labels_json(
    const char *path,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len
);

/*
 * Walk the pool's DSL hierarchy (MOS, dsl_dir tree, dsl_dataset heads,
 * snapshots, clones, bookmarks) and all pool feature flags.
 * Caller must free *out_json via vz_free_str().
 */
int vz_spa_get_datasets_json(
    vz_spa_t *spa,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len
);

/*
 * Cursor-paginated object listing for an objset (objset_id == 0 for MOS, or a
 * DSL dataset object ID). Uses dmu_object_next() starting after `after_obj`
 * when `has_after != 0`. Optional `type_filter` performs a case-insensitive
 * substring match against the DMU object type name.
 * Caller must free *out_json via vz_free_str().
 */
int vz_objset_list_objects_json(
    vz_spa_t *spa,
    uint64_t objset_id,
    uint8_t has_after,
    uint64_t after_obj,
    uint32_t limit,
    const char *type_filter,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len
);

/*
 * Fetch detailed dnode metadata, bonus info, block geometry, and root blkptrs
 * for a single object (including special objects 0, -1, -2, -3).
 * Caller must free *out_json via vz_free_str().
 */
int vz_objset_get_object_json(
    vz_spa_t *spa,
    uint64_t objset_id,
    uint64_t obj_id,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len
);

/*
 * Resolve a POSIX path inside a ZPL objset to its znode object ID and metadata
 * (equivalent to `zdb -O`).
 * Caller must free *out_json via vz_free_str().
 */
int vz_objset_resolve_path_json(
    vz_spa_t *spa,
    uint64_t objset_id,
    const char *posix_path,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len
);

/*
 * Lazy indirect/data block tree traversal for a dnode.
 * When `has_parent == 0`, returns the dnode's root dn_blkptr[] (and spill_blkptr).
 * When `has_parent != 0`, expands the indirect block at `(parent_level, parent_blkid)`
 * and returns its child blkptrs paginated by `offset` and `limit`.
 * Caller must free *out_json via vz_free_str().
 */
int vz_objset_get_blocks_json(
    vz_spa_t *spa,
    uint64_t objset_id,
    uint64_t obj_id,
    uint8_t has_parent,
    uint8_t parent_level,
    uint64_t parent_blkid,
    uint32_t offset,
    uint32_t limit,
    uint8_t include_holes,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len
);

typedef struct vz_block_read_dva_opts {
    uint64_t vdev_id;
    uint64_t offset;
    uint64_t psize;
    uint64_t lsize;
    uint8_t  decompress;
    uint8_t  verify_checksum;
    uint8_t  parse_indirect;
    uint8_t  has_compress_id;
    uint8_t  compress_id;
    uint8_t  has_checksum_id;
    uint8_t  checksum_id;
    uint8_t  has_expected_cksum;
    uint8_t  byteorder;
    uint8_t  is_gang;
    uint8_t  _pad[6];
    uint64_t expected_cksum[4];
    uint64_t view_offset;
    uint64_t view_len;
} vz_block_read_dva_opts_t;

/*
 * Read raw and decompressed bytes (plus checksum verification and optional
 * indirect blkptr parsing) for a specific block within a dnode's block tree
 * (including embedded blocks and spill blocks).
 * Caller must free *out_json via vz_free_str().
 */
int vz_block_read_object_json(
    vz_spa_t *spa,
    uint64_t objset_id,
    uint64_t obj_id,
    uint8_t is_spill,
    uint8_t level,
    uint64_t blkid,
    uint8_t parse_indirect,
    uint64_t view_offset,
    uint64_t view_len,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len
);

/*
 * Read a block by explicit DVA (`vdev:offset:psize[:lsize]`, `zdb -R` style)
 * or reconstructed blkptr metadata, with optional decompression, checksum
 * computation/verification, and indirect blkptr parsing.
 * Caller must free *out_json via vz_free_str().
 */
int vz_block_read_dva_json(
    vz_spa_t *spa,
    const char *vdev_spec,
    const vz_block_read_dva_opts_t *opts,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len
);

/*
 * Inspect metaslab group, metaslab summaries, fragmentation metrics,
 * histograms (vdev group, class, and per-metaslab on-disk), and pool log
 * space maps for a top-level vdev (equivalent to `zdb -m` / `zdb -mm` / `zdb -M`).
 * Caller must free *out_json via vz_free_str().
 */
int vz_spa_get_vdev_metaslabs_json(
    vz_spa_t *spa,
    uint64_t vdev_id,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len
);

typedef struct vz_spacemap_query {
    uint32_t offset;
    uint32_t limit;
    uint8_t  has_txg;
    uint8_t  has_min_txg;
    uint8_t  has_max_txg;
    uint8_t  op_filter;        /* 0 = all, 1 = alloc, 2 = free */
    uint8_t  load_range_tree;  /* 1 = call metaslab_load() for in-memory stats/histogram */
    uint8_t  has_vdev_filter;
    uint8_t  has_ms_filter;
    uint8_t  only_valid;       /* for log space maps: skip obsolete entries */
    uint64_t txg;
    uint64_t min_txg;
    uint64_t max_txg;
    uint64_t vdev_filter;
    uint64_t ms_filter;
} vz_spacemap_query_t;

/*
 * Paginate space map entries for a specific metaslab via `space_map_iterate()`,
 * with optional TXG / alloc-vs-free filtering and optional live range tree
 * loading (`zdb -mmm` / `zdb -mmmm`).
 * Caller must free *out_json via vz_free_str().
 */
int vz_spa_get_metaslab_spacemap_json(
    vz_spa_t *spa,
    uint64_t vdev_id,
    uint64_t ms_id,
    const vz_spacemap_query_t *query,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len
);

/*
 * List all pool-wide log space maps (`spa_sm_logs_by_txg`) with obsolete/valid
 * entry statistics (`zdb -m` Log Space Maps section).
 * Caller must free *out_json via vz_free_str().
 */
int vz_spa_get_log_spacemaps_json(
    vz_spa_t *spa,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len
);

/*
 * Paginate entries of a pool log space map (`sm_obj`) via `space_map_iterate()`,
 * annotating each entry with vdev, computed metaslab ID, and obsolete status.
 * Caller must free *out_json via vz_free_str().
 */
int vz_spa_get_log_spacemap_entries_json(
    vz_spa_t *spa,
    uint64_t sm_obj,
    const vz_spacemap_query_t *query,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len
);

#ifdef __cplusplus
}
#endif

#endif /* VZ_COMMON_H */
