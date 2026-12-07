#define _GNU_SOURCE
#include "vz_internal.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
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

void
vz_json_write_escaped_str(FILE *fp, const char *s)
{
    fputc('"', fp);
    if (s != NULL) {
        for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
            switch (*p) {
            case '"':  fputs("\\\"", fp); break;
            case '\\': fputs("\\\\", fp); break;
            case '\b': fputs("\\b", fp);  break;
            case '\f': fputs("\\f", fp);  break;
            case '\n': fputs("\\n", fp);  break;
            case '\r': fputs("\\r", fp);  break;
            case '\t': fputs("\\t", fp);  break;
            default:
                if (*p < 0x20) {
                    fprintf(fp, "\\u%04x", *p);
                } else {
                    fputc(*p, fp);
                }
                break;
            }
        }
    }
    fputc('"', fp);
}

void
vz_json_write_hex_str(FILE *fp, const uint8_t *data, size_t len)
{
    static const char hex_digits[] = "0123456789abcdef";
    fputc('"', fp);
    if (data != NULL && len > 0) {
        char chunk[512];
        size_t pos = 0;
        for (size_t i = 0; i < len; i++) {
            uint8_t b = data[i];
            chunk[pos++] = hex_digits[(b >> 4) & 0x0f];
            chunk[pos++] = hex_digits[b & 0x0f];
            if (pos >= sizeof (chunk)) {
                (void) fwrite(chunk, 1, pos, fp);
                pos = 0;
            }
        }
        if (pos > 0) {
            (void) fwrite(chunk, 1, pos, fp);
        }
    }
    fputc('"', fp);
}

/*
 * Recursively serialize a ZFS nvlist to JSON.
 * Per Visual ZFS's 64-bit integer convention, all int64/uint64/hrtime values
 * are emitted as decimal strings so JavaScript/TypeScript never loses precision.
 */
void
vz_nvlist_write_json(FILE *fp, nvlist_t *nvl)
{
    if (nvl == NULL) {
        fputs("null", fp);
        return;
    }

    fputc('{', fp);
    nvpair_t *elem = NULL;
    boolean_t first = B_TRUE;

    while ((elem = nvlist_next_nvpair(nvl, elem)) != NULL) {
        if (!first)
            fputc(',', fp);
        first = B_FALSE;

        vz_json_write_escaped_str(fp, nvpair_name(elem));
        fputc(':', fp);

        data_type_t type = nvpair_type(elem);
        switch (type) {
        case DATA_TYPE_BOOLEAN:
            fputs("true", fp);
            break;

        case DATA_TYPE_BOOLEAN_VALUE: {
            boolean_t val = B_FALSE;
            (void) nvpair_value_boolean_value(elem, &val);
            fputs(val ? "true" : "false", fp);
            break;
        }

        case DATA_TYPE_BYTE: {
            uchar_t val = 0;
            (void) nvpair_value_byte(elem, &val);
            fprintf(fp, "%u", (unsigned)val);
            break;
        }

        case DATA_TYPE_INT8: {
            int8_t val = 0;
            (void) nvpair_value_int8(elem, &val);
            fprintf(fp, "%" PRId8, val);
            break;
        }

        case DATA_TYPE_UINT8: {
            uint8_t val = 0;
            (void) nvpair_value_uint8(elem, &val);
            fprintf(fp, "%" PRIu8, val);
            break;
        }

        case DATA_TYPE_INT16: {
            int16_t val = 0;
            (void) nvpair_value_int16(elem, &val);
            fprintf(fp, "%" PRId16, val);
            break;
        }

        case DATA_TYPE_UINT16: {
            uint16_t val = 0;
            (void) nvpair_value_uint16(elem, &val);
            fprintf(fp, "%" PRIu16, val);
            break;
        }

        case DATA_TYPE_INT32: {
            int32_t val = 0;
            (void) nvpair_value_int32(elem, &val);
            fprintf(fp, "%" PRId32, val);
            break;
        }

        case DATA_TYPE_UINT32: {
            uint32_t val = 0;
            (void) nvpair_value_uint32(elem, &val);
            fprintf(fp, "%" PRIu32, val);
            break;
        }

        case DATA_TYPE_INT64: {
            int64_t val = 0;
            (void) nvpair_value_int64(elem, &val);
            fprintf(fp, "\"%" PRId64 "\"", val);
            break;
        }

        case DATA_TYPE_UINT64: {
            uint64_t val = 0;
            (void) nvpair_value_uint64(elem, &val);
            fprintf(fp, "\"%" PRIu64 "\"", val);
            break;
        }

        case DATA_TYPE_HRTIME: {
            hrtime_t val = 0;
            (void) nvpair_value_hrtime(elem, &val);
            fprintf(fp, "\"%" PRId64 "\"", (int64_t)val);
            break;
        }

        case DATA_TYPE_DOUBLE: {
            double val = 0.0;
            (void) nvpair_value_double(elem, &val);
            fprintf(fp, "%.17g", val);
            break;
        }

        case DATA_TYPE_STRING: {
            const char *val = NULL;
            (void) nvpair_value_string(elem, &val);
            vz_json_write_escaped_str(fp, val);
            break;
        }

        case DATA_TYPE_NVLIST: {
            nvlist_t *sub = NULL;
            (void) nvpair_value_nvlist(elem, &sub);
            vz_nvlist_write_json(fp, sub);
            break;
        }

        case DATA_TYPE_NVLIST_ARRAY: {
            nvlist_t **arr = NULL;
            uint_t count = 0;
            (void) nvpair_value_nvlist_array(elem, &arr, &count);
            fputc('[', fp);
            for (uint_t i = 0; i < count; i++) {
                if (i > 0) fputc(',', fp);
                vz_nvlist_write_json(fp, arr[i]);
            }
            fputc(']', fp);
            break;
        }

        case DATA_TYPE_STRING_ARRAY: {
            const char **arr = NULL;
            uint_t count = 0;
            (void) nvpair_value_string_array(elem, &arr, &count);
            fputc('[', fp);
            for (uint_t i = 0; i < count; i++) {
                if (i > 0) fputc(',', fp);
                vz_json_write_escaped_str(fp, arr[i]);
            }
            fputc(']', fp);
            break;
        }

        case DATA_TYPE_UINT64_ARRAY: {
            uint64_t *arr = NULL;
            uint_t count = 0;
            (void) nvpair_value_uint64_array(elem, &arr, &count);
            fputc('[', fp);
            for (uint_t i = 0; i < count; i++) {
                if (i > 0) fputc(',', fp);
                fprintf(fp, "\"%" PRIu64 "\"", arr[i]);
            }
            fputc(']', fp);
            break;
        }

        case DATA_TYPE_INT64_ARRAY: {
            int64_t *arr = NULL;
            uint_t count = 0;
            (void) nvpair_value_int64_array(elem, &arr, &count);
            fputc('[', fp);
            for (uint_t i = 0; i < count; i++) {
                if (i > 0) fputc(',', fp);
                fprintf(fp, "\"%" PRId64 "\"", arr[i]);
            }
            fputc(']', fp);
            break;
        }

        case DATA_TYPE_UINT32_ARRAY: {
            uint32_t *arr = NULL;
            uint_t count = 0;
            (void) nvpair_value_uint32_array(elem, &arr, &count);
            fputc('[', fp);
            for (uint_t i = 0; i < count; i++) {
                if (i > 0) fputc(',', fp);
                fprintf(fp, "%" PRIu32, arr[i]);
            }
            fputc(']', fp);
            break;
        }

        case DATA_TYPE_INT32_ARRAY: {
            int32_t *arr = NULL;
            uint_t count = 0;
            (void) nvpair_value_int32_array(elem, &arr, &count);
            fputc('[', fp);
            for (uint_t i = 0; i < count; i++) {
                if (i > 0) fputc(',', fp);
                fprintf(fp, "%" PRId32, arr[i]);
            }
            fputc(']', fp);
            break;
        }

        case DATA_TYPE_UINT16_ARRAY: {
            uint16_t *arr = NULL;
            uint_t count = 0;
            (void) nvpair_value_uint16_array(elem, &arr, &count);
            fputc('[', fp);
            for (uint_t i = 0; i < count; i++) {
                if (i > 0) fputc(',', fp);
                fprintf(fp, "%" PRIu16, arr[i]);
            }
            fputc(']', fp);
            break;
        }

        case DATA_TYPE_INT16_ARRAY: {
            int16_t *arr = NULL;
            uint_t count = 0;
            (void) nvpair_value_int16_array(elem, &arr, &count);
            fputc('[', fp);
            for (uint_t i = 0; i < count; i++) {
                if (i > 0) fputc(',', fp);
                fprintf(fp, "%" PRId16, arr[i]);
            }
            fputc(']', fp);
            break;
        }

        case DATA_TYPE_UINT8_ARRAY: {
            uint8_t *arr = NULL;
            uint_t count = 0;
            (void) nvpair_value_uint8_array(elem, &arr, &count);
            fputc('[', fp);
            for (uint_t i = 0; i < count; i++) {
                if (i > 0) fputc(',', fp);
                fprintf(fp, "%" PRIu8, arr[i]);
            }
            fputc(']', fp);
            break;
        }

        case DATA_TYPE_INT8_ARRAY: {
            int8_t *arr = NULL;
            uint_t count = 0;
            (void) nvpair_value_int8_array(elem, &arr, &count);
            fputc('[', fp);
            for (uint_t i = 0; i < count; i++) {
                if (i > 0) fputc(',', fp);
                fprintf(fp, "%" PRId8, arr[i]);
            }
            fputc(']', fp);
            break;
        }

        case DATA_TYPE_BYTE_ARRAY: {
            uchar_t *arr = NULL;
            uint_t count = 0;
            (void) nvpair_value_byte_array(elem, &arr, &count);
            fputc('[', fp);
            for (uint_t i = 0; i < count; i++) {
                if (i > 0) fputc(',', fp);
                fprintf(fp, "%u", (unsigned)arr[i]);
            }
            fputc(']', fp);
            break;
        }

        case DATA_TYPE_BOOLEAN_ARRAY: {
            boolean_t *arr = NULL;
            uint_t count = 0;
            (void) nvpair_value_boolean_array(elem, &arr, &count);
            fputc('[', fp);
            for (uint_t i = 0; i < count; i++) {
                if (i > 0) fputc(',', fp);
                fputs(arr[i] ? "true" : "false", fp);
            }
            fputc(']', fp);
            break;
        }

        default:
            fputs("null", fp);
            break;
        }
    }

    fputc('}', fp);
}

char *
vz_nvlist_to_json(nvlist_t *nvl, int *out_len)
{
    char *buf = NULL;
    size_t len = 0;
    FILE *fp = open_memstream(&buf, &len);
    if (fp == NULL)
        return (NULL);

    vz_nvlist_write_json(fp, nvl);
    fclose(fp);
    if (out_len != NULL)
        *out_len = (int)len;
    return (buf);
}

const char *
vz_ot_name(dmu_object_type_t type)
{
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
vz_ost_name(dmu_objset_type_t type)
{
    static const char *const names[DMU_OST_NUMTYPES] = {
        "NONE", "META", "ZPL", "ZVOL", "OTHER", "ANY"
    };
    if ((unsigned)type < DMU_OST_NUMTYPES)
        return (names[type]);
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
        vz_ot_name((dmu_object_type_t)out->type_id));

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

void
vz_blkptr_write_json(FILE *fp, const vz_blkptr_t *bp)
{
    fprintf(fp,
        "{\"is_hole\":%s,\"is_embedded\":%s,\"is_gang\":%s,"
        "\"is_encrypted\":%s,\"is_dedup\":%s,\"byteorder\":\"%s\","
        "\"level\":%u,\"type_id\":%u,\"type_name\":",
        bp->is_hole ? "true" : "false",
        bp->is_embedded ? "true" : "false",
        bp->is_gang ? "true" : "false",
        bp->is_encrypted ? "true" : "false",
        bp->is_dedup ? "true" : "false",
        bp->byteorder ? "little-endian" : "big-endian",
        (unsigned)bp->level,
        (unsigned)bp->type_id);
    vz_json_write_escaped_str(fp, bp->type_name);

    fprintf(fp, ",\"compress_id\":%u,\"compress_name\":", (unsigned)bp->compress_id);
    vz_json_write_escaped_str(fp, bp->compress_name);

    fprintf(fp, ",\"checksum_id\":%u,\"checksum_name\":", (unsigned)bp->checksum_id);
    vz_json_write_escaped_str(fp, bp->checksum_name);

    fprintf(fp,
        ",\"lsize\":\"%" PRIu64 "\",\"psize\":\"%" PRIu64 "\",\"asize\":\"%" PRIu64 "\","
        "\"logical_birth\":\"%" PRIu64 "\",\"physical_birth\":\"%" PRIu64 "\","
        "\"fill\":\"%" PRIu64 "\","
        "\"checksum\":\"%016" PRIx64 ":%016" PRIx64 ":%016" PRIx64 ":%016" PRIx64 "\","
        "\"dvas\":[",
        bp->lsize, bp->psize, bp->asize,
        bp->logical_birth, bp->physical_birth,
        bp->fill,
        bp->cksum[0], bp->cksum[1], bp->cksum[2], bp->cksum[3]);

    for (uint8_t i = 0; i < bp->ndvas; i++) {
        if (i > 0) fputc(',', fp);
        fprintf(fp,
            "{\"vdev\":\"%" PRIu64 "\",\"offset\":\"%" PRIu64 "\","
            "\"offset_hex\":\"0x%" PRIx64 "\",\"asize\":\"%" PRIu64 "\","
            "\"asize_hex\":\"0x%" PRIx64 "\",\"grid\":\"%" PRIu64 "\",\"gang\":%s}",
            bp->dvas[i].vdev,
            bp->dvas[i].offset,
            bp->dvas[i].offset,
            bp->dvas[i].asize,
            bp->dvas[i].asize,
            bp->dvas[i].grid,
            bp->dvas[i].gang ? "true" : "false");
    }

    fputs("],\"formatted\":", fp);
    vz_json_write_escaped_str(fp, bp->formatted);
    fputc('}', fp);
}

void
vz_uberblock_write_json(FILE *fp, const vz_uberblock_t *ub)
{
    fprintf(fp,
        "{\"slot\":%u,\"valid\":%s,\"checksum_valid\":%s,"
        "\"magic\":\"0x%016" PRIx64 "\",\"version\":\"%" PRIu64 "\","
        "\"txg\":\"%" PRIu64 "\",\"guid_sum\":\"%" PRIu64 "\","
        "\"timestamp\":\"%" PRIu64 "\",\"software_version\":\"%" PRIu64 "\","
        "\"mmp_magic\":\"0x%016" PRIx64 "\",\"mmp_delay\":\"%" PRIu64 "\","
        "\"mmp_config\":\"%" PRIu64 "\",\"checkpoint_txg\":\"%" PRIu64 "\","
        "\"raidz_reflow_state\":\"%" PRIu64 "\",\"raidz_reflow_offset\":\"%" PRIu64 "\","
        "\"rootbp\":",
        ub->slot,
        ub->valid ? "true" : "false",
        ub->checksum_valid ? "true" : "false",
        ub->magic,
        ub->version,
        ub->txg,
        ub->guid_sum,
        ub->timestamp,
        ub->software_version,
        ub->mmp_magic,
        ub->mmp_delay,
        ub->mmp_config,
        ub->checkpoint_txg,
        ub->raidz_reflow_state,
        ub->raidz_reflow_offset);
    vz_blkptr_write_json(fp, &ub->rootbp);
    fputc('}', fp);
}
