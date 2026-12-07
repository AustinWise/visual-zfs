#ifndef VZ_INTERNAL_H
#define VZ_INTERNAL_H

#include "vz_common.h"

#include <sys/zfs_context.h>
#include <sys/spa.h>
#include <sys/dmu.h>
#include <sys/dmu_objset.h>
#include <sys/dsl_dataset.h>
#include <sys/dsl_pool.h>
#include <sys/uberblock_impl.h>
#include <libnvpair.h>

struct vz_spa {
    spa_t *spa;
};

typedef enum vz_os_mode {
    VZ_OS_MOS = 0,
    VZ_OS_OWNED = 1,
    VZ_OS_HELD = 2
} vz_os_mode_t;

typedef struct vz_os_handle {
    objset_t *os;
    dsl_dataset_t *ds;
    vz_os_mode_t mode;
} vz_os_handle_t;

struct vz_objset {
    spa_t *spa;
    uint64_t objset_id;
    vz_os_handle_t h;
};

struct vz_dsl_lock {
    spa_t *spa;
    dsl_pool_t *dp;
    struct vz_objset mos_wrap;
};

int vz_open_objset(spa_t *spa, uint64_t objset_id, vz_os_handle_t *out,
    char *err_buf, size_t err_buf_len);
void vz_close_objset(vz_os_handle_t *h);
boolean_t vz_special_object_exists(objset_t *os, uint64_t obj_id);

void vz_set_err(char *err_buf, size_t err_buf_len, const char *fmt, ...);

void vz_decode_blkptr(const blkptr_t *bp, vz_blkptr_t *out);
void vz_decode_uberblock(const uberblock_t *ub, uint32_t slot, uint8_t valid,
    uint8_t checksum_valid, vz_uberblock_t *out);

#endif /* VZ_INTERNAL_H */
