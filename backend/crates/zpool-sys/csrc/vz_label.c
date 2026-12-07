#define _GNU_SOURCE
#include "vz_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/fs.h>
#endif

#include <sys/zfs_context.h>
#include <sys/spa.h>
#include <sys/vdev.h>
#include <sys/vdev_impl.h>
#include <sys/uberblock_impl.h>
#include <sys/zio_checksum.h>
#include <libnvpair.h>

static int
vz_get_file_size(int fd, uint64_t *out_size)
{
    struct stat st;
    if (fstat(fd, &st) != 0)
        return (errno);

    if (S_ISREG(st.st_mode)) {
        *out_size = (uint64_t)st.st_size;
        return (0);
    }

#ifdef BLKGETSIZE64
    if (S_ISBLK(st.st_mode)) {
        uint64_t blk_bytes = 0;
        if (ioctl(fd, BLKGETSIZE64, &blk_bytes) == 0) {
            *out_size = blk_bytes;
            return (0);
        }
        return (errno);
    }
#endif

    return (EINVAL);
}

static int
vz_pread_full(int fd, void *buf, size_t count, uint64_t offset)
{
    char *dst = (char *)buf;
    size_t done = 0;
    while (done < count) {
        ssize_t n = pread(fd, dst + done, count - done, (off_t)(offset + done));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return (errno);
        }
        if (n == 0)
            return (EIO);
        done += (size_t)n;
    }
    return (0);
}

/*
 * Verify an embedded label checksum (zio_eck_t at the end of a label region:
 * vdev_phys or an uberblock slot).
 */
static boolean_t
vz_verify_label_checksum(const void *data, size_t size, uint64_t expected_offset)
{
    if (size < sizeof (zio_eck_t))
        return (B_FALSE);

    void *copy = malloc(size);
    if (copy == NULL)
        return (B_FALSE);
    memcpy(copy, data, size);

    zio_eck_t *eck = (zio_eck_t *)((char *)copy + size - sizeof (zio_eck_t));
    boolean_t byteswap = (eck->zec_magic == BSWAP_64(ZEC_MAGIC));
    if (eck->zec_magic != ZEC_MAGIC && !byteswap) {
        free(copy);
        return (B_FALSE);
    }

    zio_cksum_t expected = eck->zec_cksum;
    zio_cksum_t verifier;
    ZIO_SET_CHECKSUM(&verifier, expected_offset, 0, 0, 0);
    if (byteswap) {
        expected.zc_word[0] = BSWAP_64(expected.zc_word[0]);
        expected.zc_word[1] = BSWAP_64(expected.zc_word[1]);
        expected.zc_word[2] = BSWAP_64(expected.zc_word[2]);
        expected.zc_word[3] = BSWAP_64(expected.zc_word[3]);
    }

    eck->zec_cksum = verifier;
    if (byteswap) {
        eck->zec_cksum.zc_word[0] = BSWAP_64(eck->zec_cksum.zc_word[0]);
        eck->zec_cksum.zc_word[1] = BSWAP_64(eck->zec_cksum.zc_word[1]);
        eck->zec_cksum.zc_word[2] = BSWAP_64(eck->zec_cksum.zc_word[2]);
        eck->zec_cksum.zc_word[3] = BSWAP_64(eck->zec_cksum.zc_word[3]);
    }

    abd_t *abd = abd_get_from_buf(copy, size);
    zio_cksum_t actual;
    zio_checksum_table[ZIO_CHECKSUM_SHA256].ci_func[byteswap ? 1 : 0](
        abd, size, NULL, &actual);
    abd_free(abd);
    free(copy);

    return (ZIO_CHECKSUM_EQUAL(actual, expected) ? B_TRUE : B_FALSE);
}

static uint64_t
vz_extract_ashift_from_nvlist(nvlist_t *nvl)
{
    if (nvl == NULL)
        return (UBERBLOCK_SHIFT);

    nvlist_t *vdev_tree = NULL;
    if (nvlist_lookup_nvlist(nvl, ZPOOL_CONFIG_VDEV_TREE, &vdev_tree) == 0 &&
        vdev_tree != NULL) {
        uint64_t ashift = 0;
        if (nvlist_lookup_uint64(vdev_tree, ZPOOL_CONFIG_ASHIFT, &ashift) == 0 &&
            ashift > 0) {
            return (ashift);
        }
    }
    return (UBERBLOCK_SHIFT);
}

void
vz_labels_result_free(vz_labels_result_t *res)
{
    if (res == NULL)
        return;

    for (int l = 0; l < VDEV_LABELS; l++) {
        if (res->labels[l].nvlist != NULL) {
            nvlist_free(res->labels[l].nvlist);
            res->labels[l].nvlist = NULL;
        }
        free(res->labels[l].uberblocks);
        res->labels[l].uberblocks = NULL;
        res->labels[l].uberblock_count = 0;
    }
}

int
vz_read_labels(
    const char *path,
    vz_labels_result_t *out,
    char *err_buf,
    size_t err_buf_len)
{
    if (path == NULL || path[0] == '\0' || out == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid path or out pointer");
        return (EINVAL);
    }
    memset(out, 0, sizeof (*out));

    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        int err = errno;
        vz_set_err(err_buf, err_buf_len, "open('%s') failed: %s (%d)",
            path, strerror(err), err);
        return (err);
    }

    uint64_t psize = 0;
    int err = vz_get_file_size(fd, &psize);
    if (err != 0) {
        close(fd);
        vz_set_err(err_buf, err_buf_len, "stat('%s') failed: %s (%d)",
            path, strerror(err), err);
        return (err);
    }

    if (psize < VDEV_LABEL_START_SIZE + VDEV_LABEL_END_SIZE) {
        close(fd);
        vz_set_err(err_buf, err_buf_len,
            "file '%s' is too small (%" PRIu64 " bytes) to contain ZFS vdev labels",
            path, psize);
        return (EINVAL);
    }

    vdev_label_t *labels[VDEV_LABELS] = { NULL, NULL, NULL, NULL };
    nvlist_t *nvls[VDEV_LABELS] = { NULL, NULL, NULL, NULL };
    boolean_t phys_cksum_ok[VDEV_LABELS] = { B_FALSE, B_FALSE, B_FALSE, B_FALSE };
    uint64_t label_offsets[VDEV_LABELS] = { 0, 0, 0, 0 };
    uint64_t detected_ashift = 0;

    for (int l = 0; l < VDEV_LABELS; l++) {
        labels[l] = malloc(sizeof (vdev_label_t));
        if (labels[l] == NULL) {
            err = ENOMEM;
            goto cleanup;
        }

        label_offsets[l] = vdev_label_offset(psize, l, 0);
        if (vz_pread_full(fd, labels[l], sizeof (vdev_label_t), label_offsets[l]) != 0) {
            free(labels[l]);
            labels[l] = NULL;
            continue;
        }

        uint64_t phys_off = vdev_label_offset(psize, l,
            offsetof(vdev_label_t, vl_vdev_phys));
        phys_cksum_ok[l] = vz_verify_label_checksum(
            &labels[l]->vl_vdev_phys, sizeof (vdev_phys_t), phys_off);

        if (nvlist_unpack(labels[l]->vl_vdev_phys.vp_nvlist,
            sizeof (labels[l]->vl_vdev_phys.vp_nvlist), &nvls[l], 0) != 0) {
            nvls[l] = NULL;
        } else if (detected_ashift == 0) {
            detected_ashift = vz_extract_ashift_from_nvlist(nvls[l]);
        }
    }

    close(fd);
    fd = -1;

    uint64_t ub_shift = detected_ashift;
    if (ub_shift < UBERBLOCK_SHIFT)
        ub_shift = UBERBLOCK_SHIFT;
    if (ub_shift > MAX_UBERBLOCK_SHIFT)
        ub_shift = MAX_UBERBLOCK_SHIFT;

    uint64_t ub_size = 1ULL << ub_shift;
    uint32_t ub_count = (uint32_t)(VDEV_UBERBLOCK_RING >> ub_shift);

    uint64_t best_txg = 0;
    for (int l = 0; l < VDEV_LABELS; l++) {
        if (labels[l] == NULL)
            continue;
        for (uint32_t s = 0; s < ub_count; s++) {
            const char *slot_ptr = labels[l]->vl_uberblock + ((size_t)s << ub_shift);
            const uberblock_t *ub = (const uberblock_t *)slot_ptr;
            if (ub->ub_magic == UBERBLOCK_MAGIC && ub->ub_txg > best_txg) {
                uint64_t ub_off = vdev_label_offset(psize, l,
                    offsetof(vdev_label_t, vl_uberblock) + ((uint64_t)s << ub_shift));
                if (vz_verify_label_checksum(slot_ptr, ub_size, ub_off)) {
                    best_txg = ub->ub_txg;
                }
            }
        }
    }

    out->file_size = psize;
    out->ashift = detected_ashift;
    out->uberblock_shift = ub_shift;
    out->uberblock_size = ub_size;
    out->uberblock_slots = ub_count;
    out->active_txg = best_txg;

    for (int l = 0; l < VDEV_LABELS; l++) {
        vz_vdev_label_t *dst = &out->labels[l];
        dst->index = (uint32_t)l;
        dst->offset = label_offsets[l];
        dst->readable = labels[l] != NULL ? 1 : 0;
        dst->nvlist_checksum_valid = phys_cksum_ok[l] ? 1 : 0;
        dst->nvlist = nvls[l];
        nvls[l] = NULL;

        if (labels[l] != NULL && ub_count > 0) {
            uint32_t valid_ubs = 0;
            for (uint32_t s = 0; s < ub_count; s++) {
                const char *slot_ptr = labels[l]->vl_uberblock + ((size_t)s << ub_shift);
                const uberblock_t *ub = (const uberblock_t *)slot_ptr;
                if (ub->ub_magic == UBERBLOCK_MAGIC)
                    valid_ubs++;
            }

            if (valid_ubs > 0) {
                dst->uberblocks = calloc(valid_ubs, sizeof (vz_uberblock_t));
                if (dst->uberblocks == NULL) {
                    err = ENOMEM;
                    goto cleanup;
                }

                uint32_t out_idx = 0;
                for (uint32_t s = 0; s < ub_count; s++) {
                    const char *slot_ptr = labels[l]->vl_uberblock + ((size_t)s << ub_shift);
                    const uberblock_t *ub = (const uberblock_t *)slot_ptr;
                    if (ub->ub_magic != UBERBLOCK_MAGIC)
                        continue;

                    uint64_t ub_off = vdev_label_offset(psize, l,
                        offsetof(vdev_label_t, vl_uberblock) + ((uint64_t)s << ub_shift));
                    boolean_t cksum_ok = vz_verify_label_checksum(slot_ptr, ub_size, ub_off);
                    vz_decode_uberblock(ub, s, 1, cksum_ok ? 1 : 0,
                        &dst->uberblocks[out_idx++]);
                }
                dst->uberblock_count = out_idx;
            }
        }
    }

    err = 0;

cleanup:
    if (fd >= 0)
        close(fd);
    for (int l = 0; l < VDEV_LABELS; l++) {
        free(labels[l]);
        if (nvls[l] != NULL)
            nvlist_free(nvls[l]);
    }
    if (err != 0) {
        vz_labels_result_free(out);
        if (err_buf != NULL && err_buf[0] == '\0') {
            vz_set_err(err_buf, err_buf_len, "failed reading labels from '%s': %s (%d)",
                path, strerror(err), err);
        }
    }
    return (err);
}
