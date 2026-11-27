#ifndef VZ_INTERNAL_H
#define VZ_INTERNAL_H

#include "vz_common.h"

#include <stdio.h>
#include <sys/zfs_context.h>
#include <sys/spa.h>
#include <sys/uberblock_impl.h>
#include <libnvpair.h>

void vz_set_err(char *err_buf, size_t err_buf_len, const char *fmt, ...);
void vz_json_write_escaped_str(FILE *fp, const char *s);
void vz_nvlist_write_json(FILE *fp, nvlist_t *nvl);
char *vz_nvlist_to_json(nvlist_t *nvl);

void vz_decode_blkptr(const blkptr_t *bp, vz_blkptr_t *out);
void vz_decode_uberblock(const uberblock_t *ub, uint32_t slot, uint8_t valid,
    uint8_t checksum_valid, vz_uberblock_t *out);
void vz_blkptr_write_json(FILE *fp, const vz_blkptr_t *bp);
void vz_uberblock_write_json(FILE *fp, const vz_uberblock_t *ub);

#endif /* VZ_INTERNAL_H */
