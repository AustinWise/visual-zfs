#ifndef VZ_INTERNAL_H
#define VZ_INTERNAL_H

#include "vz_common.h"

#include <stdio.h>
#include <sys/zfs_context.h>
#include <sys/spa.h>
#include <sys/dmu.h>
#include <sys/dmu_objset.h>
#include <sys/dsl_dataset.h>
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

int vz_open_objset(spa_t *spa, uint64_t objset_id, vz_os_handle_t *out,
    char *err_buf, size_t err_buf_len);
void vz_close_objset(vz_os_handle_t *h);
boolean_t vz_special_object_exists(objset_t *os, uint64_t obj_id);

void vz_set_err(char *err_buf, size_t err_buf_len, const char *fmt, ...);
void vz_json_write_escaped_str(FILE *fp, const char *s);
void vz_json_write_hex_str(FILE *fp, const uint8_t *data, size_t len);
void vz_nvlist_write_json(FILE *fp, nvlist_t *nvl);
char *vz_nvlist_to_json(nvlist_t *nvl, int *out_len);

const char *vz_ot_name(dmu_object_type_t type);
const char *vz_ost_name(dmu_objset_type_t type);
const char *vz_compress_name(uint8_t compress_id);
const char *vz_checksum_name(uint8_t checksum_id);

void vz_decode_blkptr(const blkptr_t *bp, vz_blkptr_t *out);
void vz_decode_uberblock(const uberblock_t *ub, uint32_t slot, uint8_t valid,
    uint8_t checksum_valid, vz_uberblock_t *out);
void vz_blkptr_write_json(FILE *fp, const vz_blkptr_t *bp);
void vz_uberblock_write_json(FILE *fp, const vz_uberblock_t *ub);

#endif /* VZ_INTERNAL_H */
