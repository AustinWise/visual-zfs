#ifndef VZ_COMMON_H
#define VZ_COMMON_H

#include <stddef.h>
#include <stdint.h>
#include <sys/nvpair.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VZ_MAX_POOL_NAME    256
#define VZ_MAX_DATASET_NAME 256
#define VZ_MAX_TYPE_NAME    64
#define VZ_MAX_ALGO_NAME    32
#define VZ_MAX_BP_STR       512
#define VZ_SM_HISTOGRAM_LEN 32
#define VZ_RT_HISTOGRAM_LEN 64

#define VZ_MASTER_NODE_OBJ  1ULL

/* Payload classification tags for dnodes */
#define VZ_PAYLOAD_NONE            0U
#define VZ_PAYLOAD_ENCRYPTED       1U
#define VZ_PAYLOAD_ZPL_DIR         2U
#define VZ_PAYLOAD_SA_ATTR_REG     3U
#define VZ_PAYLOAD_SA_ATTR_LAYOUTS 4U
#define VZ_PAYLOAD_ZAP             5U
#define VZ_PAYLOAD_PACKED_NVLIST   6U
#define VZ_PAYLOAD_BPOBJ           7U
#define VZ_PAYLOAD_BPOBJ_SUBOBJS   8U
#define VZ_PAYLOAD_OBJECT_ARRAY    9U
#define VZ_PAYLOAD_UINT64_ARRAY    10U
#define VZ_PAYLOAD_RAW_PREVIEW     11U

/* SA byteswap classification tags */
#define VZ_SA_BSWAP_UINT64_ARRAY 0U
#define VZ_SA_BSWAP_UINT32_ARRAY 1U
#define VZ_SA_BSWAP_UINT16_ARRAY 2U
#define VZ_SA_BSWAP_UINT8_ARRAY  3U
#define VZ_SA_BSWAP_ACL          4U
#define VZ_SA_BSWAP_UNKNOWN      255U

/* Opaque handles */
typedef struct vz_spa vz_spa_t;
typedef struct vdev vz_vdev_t;
typedef struct vz_dsl_lock vz_dsl_lock_t;
typedef struct dsl_dir vz_dsl_dir_t;
typedef struct dsl_dataset vz_dsl_dataset_t;
typedef struct vz_objset vz_objset_t;
typedef struct vz_zap_cursor vz_zap_cursor_t;

/* ---- Core Block Pointer & Uberblock PODs ---- */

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

/* ---- Runtime Lifecycle & Static Name Tables ---- */

int vz_init(uint64_t arc_max_bytes);
void vz_fini(void);

const char *vz_ot_name(uint32_t type_id);
const char *vz_ost_name(uint32_t ost_id);
const char *vz_compress_name(uint8_t compress_id);
const char *vz_checksum_name(uint8_t checksum_id);

/* ---- 1. Pool Discovery, Summary & Vdev Topology ---- */

int vz_discover_pools(
    const char *search_dir,
    const char *cachefile,
    nvlist_t **out_pools,
    char *err_buf,
    size_t err_buf_len
);

int vz_spa_open(
    const char *pool_name,
    const char *search_dir,
    const char *cachefile,
    vz_spa_t **out_spa,
    char *err_buf,
    size_t err_buf_len
);

void vz_spa_close(vz_spa_t *spa);

/*
 * Extract pool summary, active uberblock, and an owned copy of the MOS config
 * nvlist (*out_config, if non-NULL, must be freed via nvlist_free()).
 */
int vz_spa_get_summary(
    vz_spa_t *spa,
    vz_pool_info_t *out,
    nvlist_t **out_config,
    char *err_buf,
    size_t err_buf_len
);

typedef struct vz_vdev_info {
    uint64_t    id;
    uint64_t    guid;
    uint64_t    state;
    uint64_t    ashift;
    uint64_t    asize;
    uint64_t    psize;
    uint64_t    alloc;
    uint64_t    space;
    uint64_t    create_txg;
    uint64_t    metaslab_array;
    uint64_t    metaslab_shift;
    uint64_t    metaslab_count;
    uint64_t    root_zap;
    uint64_t    top_zap;
    uint64_t    leaf_zap;
    uint64_t    read_errors;
    uint64_t    write_errors;
    uint64_t    checksum_errors;
    uint64_t    children_count;
    uint8_t     is_leaf;
    uint8_t     is_log;
    uint8_t     is_spare;
    uint8_t     is_l2cache;
    uint8_t     is_hole;
    uint8_t     is_alloc_special;
    uint8_t     is_alloc_dedup;
    uint8_t     _pad;
    const char *vdev_type;
    const char *state_name;
    const char *alloc_bias;
    const char *path;
    const char *devid;
} vz_vdev_info_t;

void vz_spa_config_enter_read(vz_spa_t *spa);
void vz_spa_config_exit_read(vz_spa_t *spa);
const char *vz_spa_name_ptr(const vz_spa_t *spa);
uint64_t vz_spa_guid_val(const vz_spa_t *spa);
const vz_vdev_t *vz_spa_root_vdev(const vz_spa_t *spa);
size_t vz_spa_spares_count(const vz_spa_t *spa);
const vz_vdev_t *vz_spa_spare_at(const vz_spa_t *spa, size_t idx);
size_t vz_spa_l2cache_count(const vz_spa_t *spa);
const vz_vdev_t *vz_spa_l2cache_at(const vz_spa_t *spa, size_t idx);
int vz_spa_clone_config(vz_spa_t *spa, nvlist_t **out_config);
void vz_vdev_get_info(const vz_vdev_t *vd, vz_vdev_info_t *out);
const vz_vdev_t *vz_vdev_child_at(const vz_vdev_t *vd, uint64_t idx);

/* ---- 2. Standalone Vdev Labels ---- */

typedef struct vz_vdev_label {
    uint32_t       index;
    uint8_t        readable;
    uint8_t        nvlist_checksum_valid;
    uint8_t        _pad[2];
    uint64_t       offset;
    nvlist_t      *nvlist;          /* owned, may be NULL */
    vz_uberblock_t *uberblocks;     /* owned array [uberblock_count] */
    uint32_t       uberblock_count;
    uint32_t       _pad2;
} vz_vdev_label_t;

typedef struct vz_labels_result {
    uint64_t        file_size;
    uint64_t        ashift;
    uint64_t        uberblock_shift;
    uint64_t        uberblock_size;
    uint32_t        uberblock_slots;
    uint32_t        _pad;
    uint64_t        active_txg;
    vz_vdev_label_t labels[4];
} vz_labels_result_t;

int vz_read_labels(
    const char *path,
    vz_labels_result_t *out,
    char *err_buf,
    size_t err_buf_len
);

void vz_labels_result_free(vz_labels_result_t *res);

/* ---- 3. MOS, DSL Hierarchy & Feature Flags ---- */

typedef struct vz_pool_feature {
    const char *name;
    const char *guid;
    const char *description;
    uint8_t     enabled;
    uint8_t     active;
    uint8_t     has_refcount;
    uint8_t     has_enabled_txg;
    uint8_t     readonly_compat;
    uint8_t     mos;
    uint8_t     per_dataset;
    uint8_t     activate_on_enable;
    uint64_t    refcount;
    uint64_t    enabled_txg;
} vz_pool_feature_t;

size_t vz_spa_feature_count(void);
void vz_spa_get_feature(vz_spa_t *spa, size_t idx, vz_pool_feature_t *out);

typedef struct vz_mos_summary {
    char        pool_name[VZ_MAX_POOL_NAME];
    uint64_t    pool_guid;
    uint64_t    creation_txg;
    uint64_t    used_bytes;
    uint64_t    compressed_bytes;
    uint64_t    uncompressed_bytes;
    uint64_t    used_objects;
    uint64_t    root_dir_obj;
    uint64_t    mos_dir_obj;
    uint64_t    free_dir_obj;
    uint64_t    leak_dir_obj;
    uint64_t    origin_snap_obj;
    vz_blkptr_t rootbp;
} vz_mos_summary_t;

typedef struct vz_dsl_dir_info {
    uint64_t id;
    char     dd_myname[VZ_MAX_DATASET_NAME];
    char     full_name[VZ_MAX_DATASET_NAME];
    uint8_t  has_origin_name;
    uint8_t  _pad[7];
    char     origin_name[VZ_MAX_DATASET_NAME];
    uint64_t parent_dir_obj;
    uint64_t head_dataset_obj;
    uint64_t origin_obj;
    uint64_t child_dir_zapobj;
    uint64_t props_zapobj;
    uint64_t deleg_zapobj;
    uint64_t clones_obj;
    uint64_t creation_time;
    uint64_t used_bytes;
    uint64_t compressed_bytes;
    uint64_t uncompressed_bytes;
    uint64_t quota;
    uint64_t reserved;
    uint64_t flags;
    uint64_t used_head;
    uint64_t used_snap;
    uint64_t used_child;
    uint64_t used_child_rsrv;
    uint64_t used_refrsrv;
} vz_dsl_dir_info_t;

typedef struct vz_dataset_info {
    uint64_t    id;
    char        full_name[VZ_MAX_DATASET_NAME];
    char        objset_type[32];
    uint8_t     has_objset;
    uint8_t     is_snapshot;
    uint8_t     inconsistent;
    uint8_t     encrypted;
    uint8_t     _pad[4];
    uint64_t    dir_obj;
    uint64_t    prev_snap_obj;
    uint64_t    prev_snap_txg;
    uint64_t    next_snap_obj;
    uint64_t    snapnames_zapobj;
    uint64_t    deadlist_obj;
    uint64_t    next_clones_obj;
    uint64_t    props_obj;
    uint64_t    userrefs_obj;
    uint64_t    bookmarks_obj;
    uint64_t    num_children;
    uint64_t    creation_time;
    uint64_t    creation_txg;
    uint64_t    referenced_bytes;
    uint64_t    compressed_bytes;
    uint64_t    uncompressed_bytes;
    uint64_t    unique_bytes;
    uint64_t    used_objects;
    uint64_t    fsid_guid;
    uint64_t    guid;
    uint64_t    flags;
    vz_blkptr_t rootbp;
} vz_dataset_info_t;

typedef struct vz_bookmark_info {
    uint64_t guid;
    uint64_t creation_txg;
    uint64_t creation_time;
    uint64_t redaction_obj;
    uint64_t flags;
    uint64_t referenced_bytes;
    uint64_t compressed_bytes;
    uint64_t uncompressed_bytes;
    uint64_t ivset_guid;
} vz_bookmark_info_t;

int vz_dsl_pool_enter(
    vz_spa_t *spa,
    vz_dsl_lock_t **out_lock,
    char *err_buf,
    size_t err_buf_len
);
void vz_dsl_pool_exit(vz_dsl_lock_t *lock);
const vz_objset_t *vz_dsl_mos(const vz_dsl_lock_t *lock);
const vz_dsl_dir_t *vz_dsl_root_dir(const vz_dsl_lock_t *lock);
void vz_dsl_get_mos_summary(const vz_dsl_lock_t *lock, vz_mos_summary_t *out);
uint8_t vz_dsl_is_internal_dir_name(const char *name);

int vz_dsl_dir_hold(
    const vz_dsl_lock_t *lock,
    uint64_t dir_obj,
    const char *name_opt,
    vz_dsl_dir_t **out_dd
);
void vz_dsl_dir_rele(vz_dsl_dir_t *dd);
void vz_dsl_dir_get_info(
    const vz_dsl_lock_t *lock,
    const vz_dsl_dir_t *dd,
    vz_dsl_dir_info_t *out
);

int vz_dsl_dataset_hold(
    const vz_dsl_lock_t *lock,
    uint64_t ds_obj,
    vz_dsl_dataset_t **out_ds
);
void vz_dsl_dataset_rele(vz_dsl_dataset_t *ds);
void vz_dsl_dataset_get_info(
    const vz_dsl_lock_t *lock,
    vz_dsl_dataset_t *ds,
    vz_dataset_info_t *out
);
int vz_dsl_dataset_name_by_obj(
    const vz_dsl_lock_t *lock,
    uint64_t ds_obj,
    char *out_name,
    size_t out_len
);
int vz_dsl_lookup_bookmark(
    const vz_dsl_lock_t *lock,
    vz_dsl_dataset_t *head_ds,
    const char *bm_name,
    uint8_t integer_length,
    uint64_t num_integers,
    vz_bookmark_info_t *out
);

/* ---- 4. DMU Objsets, Dnodes, ZAP & SA Bonus ---- */

typedef struct vz_objset_summary {
    uint64_t    id;
    char        name[VZ_MAX_DATASET_NAME];
    char        objset_type[32];
    uint8_t     is_mos;
    uint8_t     is_snapshot;
    uint8_t     inconsistent;
    uint8_t     encrypted;
    uint8_t     has_dir_obj;
    uint8_t     has_root_znode;
    uint8_t     _pad[2];
    uint64_t    creation_txg;
    uint64_t    referenced_bytes;
    uint64_t    used_objects;
    uint64_t    dir_obj;
    uint64_t    root_znode_obj;
    uint64_t    mos_root_dir_obj;
    uint64_t    mos_dir_obj;
    uint64_t    free_dir_obj;
    uint64_t    origin_snap_obj;
    vz_blkptr_t rootbp;
} vz_objset_summary_t;

typedef struct vz_dnode_summary {
    uint64_t id;
    uint32_t type_id;
    uint32_t bonus_type_id;
    uint32_t metadata_block_size;
    uint32_t data_block_size;
    uint8_t  is_metadata;
    uint8_t  is_encrypted;
    uint8_t  indirection;
    uint8_t  indblkshift;
    uint8_t  extra_slots;
    uint8_t  checksum_id;
    uint8_t  effective_checksum_id;
    uint8_t  compress_id;
    uint8_t  effective_compress_id;
    uint8_t  nblkptr;
    uint8_t  flags;
    uint8_t  has_spill;
    uint8_t  encrypted_bonus;
    uint8_t  _pad[3];
    uint64_t bonus_size;
    uint64_t dnode_size;
    uint64_t dsize;
    uint64_t used_bytes;
    uint64_t lsize;
    uint64_t fill_count;
    double   percent_full;
    uint64_t max_blkid;
    uint64_t min_birth_txg;
    uint64_t max_birth_txg;
} vz_dnode_summary_t;

typedef struct vz_dsl_dir_bonus {
    uint64_t creation_time;
    uint64_t head_dataset_obj;
    uint8_t  head_has_objset;
    uint8_t  _pad[7];
    uint64_t parent_dir_obj;
    uint64_t origin_obj;
    uint64_t child_dir_zapobj;
    uint64_t used_bytes;
    uint64_t compressed_bytes;
    uint64_t uncompressed_bytes;
    uint64_t quota;
    uint64_t reserved;
    uint64_t props_zapobj;
    uint64_t deleg_zapobj;
    uint64_t flags;
    uint64_t clones_obj;
    uint64_t used_head;
    uint64_t used_snap;
    uint64_t used_child;
    uint64_t used_child_rsrv;
    uint64_t used_refrsrv;
} vz_dsl_dir_bonus_t;

typedef struct vz_dsl_dataset_bonus {
    uint8_t     has_objset;
    uint8_t     _pad[7];
    uint64_t    dir_obj;
    uint64_t    prev_snap_obj;
    uint64_t    prev_snap_txg;
    uint64_t    next_snap_obj;
    uint64_t    snapnames_zapobj;
    uint64_t    num_children;
    uint64_t    userrefs_obj;
    uint64_t    creation_time;
    uint64_t    creation_txg;
    uint64_t    deadlist_obj;
    uint64_t    referenced_bytes;
    uint64_t    compressed_bytes;
    uint64_t    uncompressed_bytes;
    uint64_t    unique_bytes;
    uint64_t    fsid_guid;
    uint64_t    guid;
    uint64_t    flags;
    uint64_t    next_clones_obj;
    uint64_t    props_obj;
    vz_blkptr_t bp;
} vz_dsl_dataset_bonus_t;

typedef struct vz_sa_attr_raw {
    uint16_t attr_num;
    uint16_t length;
    uint32_t offset;
    char     name[64];
    uint8_t  is_spill;
    uint8_t  is_variable;
    uint8_t  bswap_type;
    uint8_t  raw_truncated;
    uint8_t  data_is_printable;
    uint8_t  _pad;
    uint16_t safe_len;
    uint16_t raw_bytes_len;
    uint8_t  raw_bytes[256];
    uint8_t  _pad2[6];
} vz_sa_attr_raw_t;

typedef struct vz_sa_bonus {
    uint32_t         magic;
    uint32_t         hdr_size;
    uint64_t         layout_num;
    uint64_t         sa_master_obj;
    uint64_t         sa_registry_obj;
    uint64_t         sa_layouts_obj;
    uint8_t          has_spill_sa;
    uint8_t          on_delete_queue;
    uint8_t          has_mode;
    uint8_t          has_size;
    uint8_t          has_uid;
    uint8_t          has_uid_fuid;
    uint8_t          has_gid;
    uint8_t          has_gid_fuid;
    uint8_t          has_parent;
    uint8_t          has_links;
    uint8_t          has_gen;
    uint8_t          has_atime;
    uint8_t          has_mtime;
    uint8_t          has_ctime;
    uint8_t          has_crtime;
    uint8_t          has_pflags;
    uint8_t          has_projid;
    uint8_t          has_xattr;
    uint8_t          has_rdev;
    uint8_t          has_dacl_count;
    uint8_t          has_scanstamp;
    uint8_t          scanstamp_len;
    uint16_t         _pad;
    uint32_t         spill_magic;
    uint32_t         spill_hdr_size;
    uint32_t         sa_xattr_bytes;
    uint64_t         spill_layout_num;
    uint64_t         spill_size;
    uint64_t         mode;
    uint64_t         size;
    uint64_t         uid;
    uint64_t         gid;
    uint64_t         parent;
    uint64_t         links;
    uint64_t         gen;
    uint64_t         atime[2];
    uint64_t         mtime[2];
    uint64_t         ctime[2];
    uint64_t         crtime[2];
    uint64_t         pflags;
    uint64_t         projid;
    uint64_t         xattr;
    uint64_t         rdev;
    uint64_t         dacl_count;
    uint8_t          scanstamp[32];
    char             uid_fuid[256];
    char             gid_fuid[256];
    char            *path;             /* owned, may be NULL */
    char            *symlink_target;   /* owned, may be NULL */
    nvlist_t        *dxattr_nvl;       /* owned, may be NULL */
    vz_sa_attr_raw_t *attrs;           /* owned array [attrs_len] */
    size_t           attrs_len;
} vz_sa_bonus_t;

typedef struct vz_dnode_detail {
    vz_dnode_summary_t     summary;
    uint8_t                blkptr_count;
    uint8_t                has_spill_blkptr;
    uint8_t                has_dsl_dir_bonus;
    uint8_t                has_dsl_dataset_bonus;
    uint8_t                has_sa_bonus;
    uint8_t                payload_kind;
    uint8_t                _pad[2];
    uint64_t               packed_nvlist_size;
    vz_blkptr_t            blkptrs[3];
    vz_blkptr_t            spill_blkptr;
    vz_dsl_dir_bonus_t     dsl_dir_bonus;
    vz_dsl_dataset_bonus_t dsl_dataset_bonus;
    vz_sa_bonus_t          sa_bonus;
    uint8_t               *bonus_raw;      /* owned [bonus_raw_len], NULL if encrypted/empty */
    size_t                 bonus_raw_len;
} vz_dnode_detail_t;

int vz_objset_open(
    vz_spa_t *spa,
    uint64_t objset_id,
    vz_objset_t **out_os,
    char *err_buf,
    size_t err_buf_len
);
void vz_objset_close(vz_objset_t *os);
uint64_t vz_objset_id_val(const vz_objset_t *os);
uint8_t vz_objset_rootbp_is_hole(const vz_objset_t *os);
int vz_objset_check_zpl_path_target(
    const vz_objset_t *os,
    uint64_t objset_id,
    char *err_buf,
    size_t err_buf_len
);
uint8_t vz_is_directory_object_type(uint32_t type_id);
void vz_objset_get_summary(
    vz_spa_t *spa,
    const vz_objset_t *os,
    uint64_t objset_id,
    vz_objset_summary_t *out
);
int vz_objset_next_object(const vz_objset_t *os, uint64_t *obj_id);
int vz_objset_object_type(const vz_objset_t *os, uint64_t obj_id, uint32_t *out_type_id);
uint8_t vz_objset_special_exists(const vz_objset_t *os, uint64_t obj_id);
int vz_objset_special_type(const vz_objset_t *os, uint64_t obj_id, uint32_t *out_type_id);

int vz_dnode_get_summary(
    const vz_objset_t *os,
    uint64_t obj_id,
    vz_dnode_summary_t *out,
    char *err_buf,
    size_t err_buf_len
);
int vz_dnode_get_detail(
    const vz_objset_t *os,
    uint64_t obj_id,
    vz_dnode_detail_t *out,
    char *err_buf,
    size_t err_buf_len
);
void vz_dnode_detail_free(vz_dnode_detail_t *detail);

typedef struct vz_zap_stats {
    uint8_t  is_microzap;
    uint8_t  _pad[7];
    uint64_t block_size;
    uint64_t num_entries;
    uint64_t num_leafs;
    uint64_t num_blocks;
    uint64_t ptrtbl_len;
    uint64_t ptrtbl_zt_blk;
    uint64_t ptrtbl_zt_numblks;
    uint64_t ptrtbl_zt_shift;
    uint64_t block_type;
    uint64_t magic;
    uint64_t salt;
} vz_zap_stats_t;

typedef struct vz_zap_attr {
    const char *name;          /* borrowed from cursor until next/close */
    uint64_t    uint64_key;
    uint64_t    num_integers;
    uint64_t    first_integer;
    uint8_t     is_uint64_key;
    uint8_t     integer_length;
    uint8_t     _pad[6];
} vz_zap_attr_t;

int vz_zap_get_stats(const vz_objset_t *os, uint64_t obj_id, vz_zap_stats_t *out);
int vz_zap_lookup_u64(
    const vz_objset_t *os,
    uint64_t obj_id,
    const char *name,
    uint64_t *out_val
);
vz_zap_cursor_t *vz_zap_cursor_open(const vz_objset_t *os, uint64_t obj_id);
int vz_zap_cursor_next(vz_zap_cursor_t *zc, vz_zap_attr_t *out);
void vz_zap_cursor_close(vz_zap_cursor_t *zc);
int vz_zap_lookup_bytes(
    const vz_objset_t *os,
    uint64_t obj_id,
    uint8_t is_uint64_key,
    uint64_t uint64_key,
    const char *name,
    uint8_t integer_length,
    uint64_t num_integers,
    void *out_buf
);
uint8_t vz_zap_is_binary_key(const char *name);
uint8_t vz_zap_resolve_link(
    uint32_t dnode_type_id,
    uint64_t objset_id,
    const char *key,
    uint8_t is_uint64_key,
    uint8_t integer_len,
    uint64_t num_integers,
    uint64_t first_val,
    uint64_t *out_link_objset,
    uint64_t *out_link_obj
);

typedef struct vz_bpobj_header {
    uint8_t  has_header;
    uint8_t  truncated;
    uint8_t  _pad[6];
    uint64_t total_blkptrs;
    uint64_t bytes;
    uint64_t comp;
    uint64_t uncomp;
    uint64_t subobjs_obj;
    uint64_t num_subobjs;
    uint64_t num_freed;
} vz_bpobj_header_t;

int vz_dmu_read_bytes(
    const vz_objset_t *os,
    uint64_t obj_id,
    uint64_t offset,
    uint64_t size,
    void *out_buf
);
int vz_read_bpobj(
    const vz_objset_t *os,
    uint64_t obj_id,
    uint32_t bonus_type_id,
    uint64_t fill_count,
    uint64_t max_offset,
    const void *bonus,
    size_t bsize,
    vz_bpobj_header_t *out_hdr,
    vz_blkptr_t *out_bps,
    size_t max_bps,
    size_t *out_bps_len
);

/* ---- 5. Block Trees & Raw/DVA Block Reader ---- */

typedef struct vz_block_tree_header {
    uint64_t    objset_id;
    uint64_t    object_id;
    uint8_t     nlevels;
    uint8_t     indblkshift;
    uint8_t     nblkptr;
    uint8_t     level;
    uint8_t     fill_mismatch;
    uint8_t     has_parent;
    uint8_t     parent_level;
    uint8_t     has_spill;
    uint8_t     has_more;
    uint8_t     _pad[3];
    uint32_t    total_slots;
    uint32_t    non_empty_slots;
    uint32_t    next_offset;
    uint64_t    data_block_size;
    uint64_t    metadata_block_size;
    uint64_t    max_blkid;
    uint64_t    epb;
    uint64_t    fill_sum;
    uint64_t    parent_blkid;
    uint64_t    parent_logical_offset;
    vz_blkptr_t parent_bp;
    vz_blkptr_t spill_blkptr;
} vz_block_tree_header_t;

typedef struct vz_block_tree_entry {
    uint32_t    index;
    uint8_t     level;
    uint8_t     has_children;
    uint8_t     _pad[2];
    uint64_t    blkid;
    uint64_t    logical_offset;
    vz_blkptr_t bp;
} vz_block_tree_entry_t;

int vz_objset_get_blocks(
    vz_spa_t *spa,
    uint64_t objset_id,
    uint64_t obj_id,
    uint8_t has_parent,
    uint8_t parent_level,
    uint64_t parent_blkid,
    uint32_t offset,
    uint32_t limit,
    uint8_t include_holes,
    vz_block_tree_header_t *out_hdr,
    vz_block_tree_entry_t *out_entries,
    size_t entries_cap,
    size_t *out_entries_len,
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

typedef struct vz_computed_cksum {
    char     algorithm[VZ_MAX_ALGO_NAME];
    uint64_t words[4];
} vz_computed_cksum_t;

typedef struct vz_indirect_bp {
    size_t      index;
    vz_blkptr_t bp;
} vz_indirect_bp_t;

typedef struct vz_block_read_result {
    uint8_t             is_dva_source;
    uint8_t             has_vdev;
    uint8_t             is_hole;
    uint8_t             is_embedded;
    uint8_t             is_encrypted;
    uint8_t             decompressed;
    uint8_t             has_expected_cksum;
    uint8_t             has_computed_cksum;
    int8_t              ck_verified;       /* -1 = null, 0 = false, 1 = true */
    uint8_t             computed_all_count;
    uint8_t             _pad[6];
    char                spec[160];
    uint64_t            vdev_id;
    char                vdev_type[VZ_MAX_TYPE_NAME];
    char               *vdev_path;         /* owned, may be NULL */
    vz_blkptr_t         blkptr;
    uint64_t            raw_size;
    uint64_t            decompressed_size;
    char                compress_used[VZ_MAX_ALGO_NAME];
    char                decompress_error[256];
    char                ck_algo[64];
    uint64_t            expected_cksum[4];
    uint64_t            computed_cksum[4];
    char                ck_error[256];
    vz_computed_cksum_t computed_all[8];
    uint64_t            view_offset;
    uint64_t            view_len;
    uint8_t            *raw_slice;         /* owned [raw_slice_len] */
    size_t              raw_slice_len;
    uint8_t            *dec_slice;         /* owned [dec_slice_len], NULL if !decompressed */
    size_t              dec_slice_len;
    vz_indirect_bp_t   *indirect_bps;      /* owned [indirect_len] */
    size_t              indirect_len;
} vz_block_read_result_t;

int vz_block_read_object(
    vz_spa_t *spa,
    uint64_t objset_id,
    uint64_t obj_id,
    uint8_t is_spill,
    uint8_t level,
    uint64_t blkid,
    uint8_t parse_indirect,
    uint64_t view_offset,
    uint64_t view_len,
    vz_block_read_result_t *out,
    char *err_buf,
    size_t err_buf_len
);

int vz_block_read_dva(
    vz_spa_t *spa,
    const char *vdev_spec,
    const vz_block_read_dva_opts_t *opts,
    vz_block_read_result_t *out,
    char *err_buf,
    size_t err_buf_len
);

void vz_block_read_result_free(vz_block_read_result_t *res);

/* ---- 6. Allocation Internals (Metaslabs & Space Maps) ---- */

typedef struct vz_metaslab_group_info {
    char     class_name[64];
    uint64_t aliquot;
    uint8_t  allocatable;
    uint8_t  initialized;
    uint8_t  no_free_space;
    uint8_t  has_fragmentation;
    uint8_t  has_class_fragmentation;
    uint8_t  _pad[3];
    uint64_t ms_ready;
    uint64_t fragmentation;
    uint64_t class_fragmentation;
    uint64_t class_alloc;
    uint64_t class_space;
    uint64_t histogram[VZ_RT_HISTOGRAM_LEN];
    uint64_t class_histogram[VZ_RT_HISTOGRAM_LEN];
} vz_metaslab_group_info_t;

typedef struct vz_metaslab_summary {
    uint64_t id;
    uint64_t offset;
    uint64_t size;
    uint64_t allocated;
    uint64_t free;
    double   utilization_pct;
    double   free_pct;
    uint8_t  has_fragmentation;
    uint8_t  sm_shift;
    uint8_t  has_on_disk_histogram;
    uint8_t  _pad[5];
    uint64_t fragmentation;
    uint64_t sm_object;
    uint64_t sm_length;
    int64_t  sm_alloc;
    uint32_t sm_blksz;
    uint32_t _pad2;
    uint64_t unflushed_txg;
    uint64_t unflushed_allocs;
    uint64_t unflushed_frees;
    uint64_t on_disk_histogram[VZ_SM_HISTOGRAM_LEN];
} vz_metaslab_summary_t;

typedef struct vz_vdev_metaslabs_header {
    char                     pool_name[VZ_MAX_POOL_NAME];
    uint64_t                 vdev_id;
    char                     vdev_type[VZ_MAX_TYPE_NAME];
    uint64_t                 vdev_guid;
    uint8_t                  has_vdev_path;
    uint8_t                  is_concrete;
    uint8_t                  histogram_feature_active;
    uint8_t                  log_spacemap_active;
    uint8_t                  has_metaslab_group;
    uint8_t                  _pad[3];
    char                     vdev_path[1024];
    char                     alloc_bias[32];
    uint64_t                 ashift;
    uint64_t                 asize;
    uint64_t                 alloc;
    uint64_t                 space;
    uint64_t                 metaslab_array;
    uint64_t                 metaslab_shift;
    uint64_t                 metaslab_count;
    uint64_t                 ms_unflushed_phys_obj;
    vz_metaslab_group_info_t metaslab_group;
} vz_vdev_metaslabs_header_t;

typedef struct vz_range_tree_stats {
    uint64_t segments;
    uint64_t largest_allocatable;
    uint64_t free_space;
    double   free_pct;
    uint64_t in_memory_histogram[VZ_RT_HISTOGRAM_LEN];
} vz_range_tree_stats_t;

typedef struct vz_log_sm_summary {
    uint64_t sm_object;
    uint64_t txg;
    uint64_t nblocks;
    uint64_t mscount;
    uint64_t sm_length;
    int64_t  sm_alloc;
    uint32_t sm_blksz;
    uint32_t _pad;
    uint64_t total_entries;
    uint64_t valid_entries;
    uint64_t obsolete_entries;
    uint64_t alloc_entries;
    uint64_t free_entries;
} vz_log_sm_summary_t;

typedef struct vz_log_sm_header {
    char     pool_name[VZ_MAX_POOL_NAME];
    uint64_t sm_object;
    uint64_t log_txg;
    uint64_t nblocks;
    uint64_t mscount;
    uint64_t sm_length;
    int64_t  sm_alloc;
    uint32_t sm_blksz;
    uint32_t _pad;
} vz_log_sm_header_t;

typedef struct vz_raw_sm_entry {
    uint64_t offset;
    uint64_t run;
    uint64_t txg;
    uint64_t sync_pass;
    uint64_t ms_id;
    uint32_t vdev_id;
    uint8_t  is_alloc;
    uint8_t  has_vdev;
    uint8_t  has_ms;
    uint8_t  has_obsolete;
    uint8_t  is_obsolete;
    uint8_t  _pad[7];
} vz_raw_sm_entry_t;

typedef int (*vz_sm_entry_cb_t)(const vz_raw_sm_entry_t *entry, void *ctx);
typedef int (*vz_log_sm_summary_cb_t)(const vz_log_sm_summary_t *summary, void *ctx);

int vz_spa_get_vdev_metaslabs_header(
    vz_spa_t *spa,
    uint64_t vdev_id,
    vz_vdev_metaslabs_header_t *out,
    char *err_buf,
    size_t err_buf_len
);

int vz_spa_get_metaslab_summary(
    vz_spa_t *spa,
    uint64_t vdev_id,
    uint64_t ms_id,
    uint8_t *out_present,
    vz_metaslab_summary_t *out,
    char *err_buf,
    size_t err_buf_len
);

int vz_metaslab_load_range_tree(
    vz_spa_t *spa,
    uint64_t vdev_id,
    uint64_t ms_id,
    uint8_t *out_loaded,
    vz_range_tree_stats_t *out
);

int vz_metaslab_spacemap_iterate(
    vz_spa_t *spa,
    uint64_t vdev_id,
    uint64_t ms_id,
    char *out_pool_name,
    size_t out_pool_name_len,
    vz_metaslab_summary_t *out_ms_summary,
    int64_t *out_sm_alloc,
    vz_sm_entry_cb_t cb,
    void *ctx,
    char *err_buf,
    size_t err_buf_len
);

int vz_spa_iter_log_spacemaps(
    vz_spa_t *spa,
    char *out_pool_name,
    size_t out_pool_name_len,
    uint8_t *out_feature_active,
    vz_log_sm_summary_cb_t cb,
    void *ctx
);

int vz_log_spacemap_iterate(
    vz_spa_t *spa,
    uint64_t sm_obj,
    vz_log_sm_header_t *out_hdr,
    vz_sm_entry_cb_t cb,
    void *ctx,
    char *err_buf,
    size_t err_buf_len
);

#ifdef __cplusplus
}
#endif

#endif /* VZ_COMMON_H */
