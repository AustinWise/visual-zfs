#define _GNU_SOURCE
#include "vz_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <sys/dmu.h>
#include <sys/zio_checksum.h>
#include <sys/zio_compress.h>

void
vz_set_err(char *err_buf, size_t err_buf_len, const char *fmt, ...)
{
    if (err_buf == NULL || err_buf_len == 0)
        return;

    va_list ap;
    va_start(ap, fmt);
    (void) vsnprintf(err_buf, err_buf_len, fmt, ap);
    va_end(ap);
}

const char *
vz_ot_name(uint32_t type_id)
{
    dmu_object_type_t type = (dmu_object_type_t)type_id;
    if (DMU_OT_IS_VALID(type)) {
        if (type & DMU_OT_NEWTYPE) {
            return (dmu_ot_byteswap[DMU_OT_BYTESWAP(type)].ob_name);
        }
        if (dmu_ot[type].ot_name != NULL) {
            return (dmu_ot[type].ot_name);
        }
    }
    return ("unknown");
}

const char *
vz_ost_name(uint32_t ost_id)
{
    static const char *const names[DMU_OST_NUMTYPES] = {
        "NONE", "META", "ZPL", "ZVOL", "OTHER", "ANY"
    };
    if (ost_id < DMU_OST_NUMTYPES)
        return (names[ost_id]);
    return ("UNKNOWN");
}

const char *
vz_compress_name(uint8_t compress_id)
{
    if (compress_id < ZIO_COMPRESS_FUNCTIONS &&
        zio_compress_table[compress_id].ci_name != NULL) {
        return (zio_compress_table[compress_id].ci_name);
    }
    return ("unknown");
}

const char *
vz_checksum_name(uint8_t checksum_id)
{
    if (checksum_id < ZIO_CHECKSUM_FUNCTIONS &&
        zio_checksum_table[checksum_id].ci_name != NULL) {
        return (zio_checksum_table[checksum_id].ci_name);
    }
    return ("unknown");
}

void
vz_decode_blkptr(const blkptr_t *bp, vz_blkptr_t *out)
{
    memset(out, 0, sizeof (*out));
    if (bp == NULL)
        return;

    out->is_hole = BP_IS_HOLE(bp) ? 1 : 0;
    out->is_embedded = BP_IS_EMBEDDED(bp) ? 1 : 0;
    out->is_gang = (!out->is_hole && !out->is_embedded && BP_IS_GANG(bp)) ? 1 : 0;
    out->is_encrypted = BP_IS_ENCRYPTED(bp) ? 1 : 0;
    out->is_dedup = BP_GET_DEDUP(bp) ? 1 : 0;
    out->byteorder = (uint8_t)BP_GET_BYTEORDER(bp);
    out->level = (uint8_t)BP_GET_LEVEL(bp);
    out->type_id = (uint8_t)BP_GET_TYPE(bp);
    out->compress_id = (uint8_t)BP_GET_COMPRESS(bp);
    out->checksum_id = (uint8_t)BP_GET_CHECKSUM(bp);

    out->lsize = BP_GET_LSIZE(bp);
    out->psize = BP_GET_PSIZE(bp);
    out->asize = BP_GET_ASIZE(bp);
    out->logical_birth = BP_GET_LOGICAL_BIRTH(bp);
    out->physical_birth = BP_GET_PHYSICAL_BIRTH(bp);
    out->fill = BP_GET_FILL(bp);

    if (!out->is_embedded && !out->is_hole) {
        out->ndvas = (uint8_t)BP_GET_NDVAS(bp);
        if (out->ndvas > 3)
            out->ndvas = 3;
        for (int i = 0; i < out->ndvas; i++) {
            const dva_t *dva = &bp->blk_dva[i];
            out->dvas[i].vdev = DVA_GET_VDEV(dva);
            out->dvas[i].offset = DVA_GET_OFFSET(dva);
            out->dvas[i].asize = DVA_GET_ASIZE(dva);
            out->dvas[i].grid = BF64_GET(dva->dva_word[0], 24, 8);
            out->dvas[i].gang = DVA_GET_GANG(dva) ? 1 : 0;
        }
        for (int i = 0; i < 4; i++) {
            out->cksum[i] = bp->blk_cksum.zc_word[i];
        }
    }

    (void) snprintf(out->type_name, sizeof (out->type_name), "%s",
        vz_ot_name((uint32_t)out->type_id));

    if (out->compress_id < ZIO_COMPRESS_FUNCTIONS &&
        zio_compress_table[out->compress_id].ci_name != NULL) {
        (void) snprintf(out->compress_name, sizeof (out->compress_name), "%s",
            zio_compress_table[out->compress_id].ci_name);
    } else {
        (void) snprintf(out->compress_name, sizeof (out->compress_name), "compress_%u",
            (unsigned)out->compress_id);
    }

    if (out->checksum_id < ZIO_CHECKSUM_FUNCTIONS &&
        zio_checksum_table[out->checksum_id].ci_name != NULL) {
        (void) snprintf(out->checksum_name, sizeof (out->checksum_name), "%s",
            zio_checksum_table[out->checksum_id].ci_name);
    } else {
        (void) snprintf(out->checksum_name, sizeof (out->checksum_name), "checksum_%u",
            (unsigned)out->checksum_id);
    }

    snprintf_blkptr(out->formatted, sizeof (out->formatted), bp);
}

void
vz_decode_uberblock(const uberblock_t *ub, uint32_t slot, uint8_t valid,
    uint8_t checksum_valid, vz_uberblock_t *out)
{
    memset(out, 0, sizeof (*out));
    out->slot = slot;
    out->valid = valid;
    out->checksum_valid = checksum_valid;
    if (ub == NULL)
        return;

    out->magic = ub->ub_magic;
    out->version = ub->ub_version;
    out->txg = ub->ub_txg;
    out->guid_sum = ub->ub_guid_sum;
    out->timestamp = ub->ub_timestamp;
    out->software_version = ub->ub_software_version;
    out->mmp_magic = ub->ub_mmp_magic;
    out->mmp_delay = ub->ub_mmp_delay;
    out->mmp_config = ub->ub_mmp_config;
    out->checkpoint_txg = ub->ub_checkpoint_txg;
    out->raidz_reflow_state = RRSS_GET_STATE(ub);
    out->raidz_reflow_offset = RRSS_GET_OFFSET(ub);
    vz_decode_blkptr(&ub->ub_rootbp, &out->rootbp);
}
