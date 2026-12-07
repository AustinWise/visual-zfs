#define _GNU_SOURCE
#include "vz_internal.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/zfs_context.h>
#include <sys/spa.h>
#include <sys/spa_impl.h>
#include <sys/vdev.h>
#include <sys/vdev_impl.h>
#include <sys/dmu.h>
#include <sys/dmu_objset.h>
#include <sys/dnode.h>
#include <sys/arc.h>
#include <sys/abd.h>
#include <sys/blkptr.h>
#include <sys/zio.h>
#include <sys/zio_checksum.h>
#include <sys/zio_compress.h>

#define VZ_DEFAULT_VIEW_LEN  (64ULL * 1024ULL)
#define VZ_MAX_VIEW_LEN      (256ULL * 1024ULL)
#define VZ_MAX_INDIRECT_EMIT 1024U

static const char VZ_BLK_DN_TAG[] = "vz_blk_dnode";
static const char VZ_BLK_CFG_TAG[] = "vz_blk_cfg";
static const char VZ_BLK_STATE_TAG[] = "vz_blk_state";

static int
vz_hold_dnode(objset_t *os, uint64_t obj_id, dnode_t **out_dn,
    boolean_t *out_held, char *err_buf, size_t err_buf_len)
{
    *out_dn = NULL;
    *out_held = B_FALSE;

    if (obj_id == DMU_META_DNODE_OBJECT) {
        if (!vz_special_object_exists(os, obj_id)) {
            vz_set_err(err_buf, err_buf_len, "meta dnode not present");
            return (ENOENT);
        }
        *out_dn = DMU_META_DNODE(os);
        return (0);
    }
    if (obj_id == DMU_USERUSED_OBJECT ||
        obj_id == DMU_GROUPUSED_OBJECT ||
        obj_id == DMU_PROJECTUSED_OBJECT) {
        if (!vz_special_object_exists(os, obj_id)) {
            vz_set_err(err_buf, err_buf_len, "special accounting object not present");
            return (ENOENT);
        }
        if (obj_id == DMU_USERUSED_OBJECT)
            *out_dn = DMU_USERUSED_DNODE(os);
        else if (obj_id == DMU_GROUPUSED_OBJECT)
            *out_dn = DMU_GROUPUSED_DNODE(os);
        else
            *out_dn = DMU_PROJECTUSED_DNODE(os);
        return (0);
    }

    int err = dnode_hold(os, obj_id, VZ_BLK_DN_TAG, out_dn);
    if (err != 0) {
        vz_set_err(err_buf, err_buf_len,
            "dnode_hold(%" PRIu64 ") failed: %s (%d)",
            obj_id, strerror(err), err);
        return (err);
    }
    *out_held = B_TRUE;
    return (0);
}

static uint64_t
vz_blkid_to_offset(const dnode_phys_t *dnp, uint8_t level, uint64_t blkid)
{
    if (dnp == NULL)
        return (0);
    if (dnp->dn_indblkshift <= SPA_BLKPTRSHIFT && level > 0)
        return (0);

    unsigned epb_shift = (dnp->dn_indblkshift > SPA_BLKPTRSHIFT)
        ? (unsigned)(dnp->dn_indblkshift - SPA_BLKPTRSHIFT)
        : 0;
    unsigned total_shift = (unsigned)level * epb_shift;
    if (total_shift >= 64)
        return (0);

    uint64_t data_blkid = blkid << total_shift;
    uint64_t datablksz = (uint64_t)dnp->dn_datablkszsec << SPA_MINBLOCKSHIFT;
    return (data_blkid * datablksz);
}

static int
vz_find_object_blkptr(spa_t *spa, dnode_t *dn, uint64_t objset_id,
    uint64_t obj_id, uint8_t target_level, uint64_t target_blkid,
    blkptr_t *out_bp, zbookmark_phys_t *out_zb,
    char *err_buf, size_t err_buf_len)
{
    dnode_phys_t *dnp = dn->dn_phys;
    if (dnp == NULL) {
        vz_set_err(err_buf, err_buf_len, "dnode has no physical backing");
        return (ENOENT);
    }

    uint8_t nlevels = dnp->dn_nlevels;
    uint8_t root_level = (nlevels > 0) ? (uint8_t)(nlevels - 1) : 0;

    if (target_level > root_level) {
        vz_set_err(err_buf, err_buf_len,
            "requested level %u exceeds dnode root level %u",
            (unsigned)target_level, (unsigned)root_level);
        return (EINVAL);
    }

    if (target_level == root_level) {
        if (target_blkid >= dnp->dn_nblkptr) {
            vz_set_err(err_buf, err_buf_len,
                "root blkid %" PRIu64 " out of range (nblkptr=%u)",
                target_blkid, (unsigned)dnp->dn_nblkptr);
            return (ENOENT);
        }
        *out_bp = dnp->dn_blkptr[target_blkid];
        SET_BOOKMARK(out_zb, objset_id, obj_id, target_level, target_blkid);
        return (0);
    }

    if (dnp->dn_indblkshift <= SPA_BLKPTRSHIFT) {
        vz_set_err(err_buf, err_buf_len, "invalid indblkshift %u",
            (unsigned)dnp->dn_indblkshift);
        return (EINVAL);
    }

    unsigned epb_shift = (unsigned)(dnp->dn_indblkshift - SPA_BLKPTRSHIFT);
    uint64_t epb = 1ULL << epb_shift;

    uint8_t cur_level = root_level;
    unsigned top_shift = (unsigned)(cur_level - target_level) * epb_shift;
    uint64_t root_slot = (top_shift < 64) ? (target_blkid >> top_shift) : 0;
    if (root_slot >= dnp->dn_nblkptr) {
        vz_set_err(err_buf, err_buf_len,
            "blkid %" PRIu64 " at level %u exceeds dnode root nblkptr=%u",
            target_blkid, (unsigned)target_level, (unsigned)dnp->dn_nblkptr);
        return (ENOENT);
    }

    blkptr_t cur_bp = dnp->dn_blkptr[root_slot];
    uint64_t cur_blkid = root_slot;

    while (cur_level > target_level) {
        if (BP_IS_HOLE(&cur_bp) || BP_IS_EMBEDDED(&cur_bp) || BP_IS_REDACTED(&cur_bp)) {
            vz_set_err(err_buf, err_buf_len,
                "intermediate block at L%u blkid %" PRIu64 " is hole/embedded/redacted",
                (unsigned)cur_level, cur_blkid);
            return (ENOENT);
        }

        zbookmark_phys_t zb;
        SET_BOOKMARK(&zb, objset_id, obj_id, cur_level, cur_blkid);
        arc_flags_t aflags = ARC_FLAG_WAIT;
        arc_buf_t *abuf = NULL;
        int err = arc_read(NULL, spa, &cur_bp, arc_getbuf_func, &abuf,
            ZIO_PRIORITY_ASYNC_READ, ZIO_FLAG_CANFAIL, &aflags, &zb);
        if (err != 0 || abuf == NULL) {
            vz_set_err(err_buf, err_buf_len,
                "arc_read failed for L%u blkid %" PRIu64 ": %s (%d)",
                (unsigned)cur_level, cur_blkid, strerror(err), err);
            return (err != 0 ? err : EIO);
        }

        uint64_t block_epb = BP_GET_LSIZE(&cur_bp) >> SPA_BLKPTRSHIFT;
        cur_level--;
        unsigned shift = (unsigned)(cur_level - target_level) * epb_shift;
        uint64_t next_blkid = (shift < 64) ? (target_blkid >> shift) : 0;
        uint64_t slot = next_blkid & (epb - 1);

        if (slot >= block_epb) {
            arc_buf_destroy(abuf, &abuf);
            vz_set_err(err_buf, err_buf_len,
                "child slot %" PRIu64 " out of range (epb=%" PRIu64 ")",
                slot, block_epb);
            return (ENOENT);
        }

        cur_bp = ((const blkptr_t *)abuf->b_data)[slot];
        cur_blkid = next_blkid;
        arc_buf_destroy(abuf, &abuf);
    }

    *out_bp = cur_bp;
    SET_BOOKMARK(out_zb, objset_id, obj_id, target_level, target_blkid);
    return (0);
}

int
vz_objset_get_blocks(
    vz_spa_t *handle,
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
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || out_hdr == NULL ||
        out_entries_len == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid arguments to vz_objset_get_blocks");
        return (EINVAL);
    }
    memset(out_hdr, 0, sizeof (*out_hdr));
    *out_entries_len = 0;

    if (limit == 0)
        limit = 256;
    if (limit > 1024)
        limit = 1024;
    if ((size_t)limit > entries_cap)
        limit = (uint32_t)entries_cap;

    vz_os_handle_t osh;
    int err = vz_open_objset(handle->spa, objset_id, &osh, err_buf, err_buf_len);
    if (err != 0)
        return (err);

    dnode_t *dn = NULL;
    boolean_t dnode_held = B_FALSE;
    err = vz_hold_dnode(osh.os, obj_id, &dn, &dnode_held, err_buf, err_buf_len);
    if (err != 0) {
        vz_close_objset(&osh);
        return (err);
    }

    dnode_phys_t *dnp = dn->dn_phys;
    if (dnp == NULL) {
        if (dnode_held) dnode_rele(dn, VZ_BLK_DN_TAG);
        vz_close_objset(&osh);
        vz_set_err(err_buf, err_buf_len, "dnode has no physical backing");
        return (ENOENT);
    }

    uint8_t nlevels = dnp->dn_nlevels;
    uint8_t root_level = (nlevels > 0) ? (uint8_t)(nlevels - 1) : 0;
    uint8_t nblkptr = dnp->dn_nblkptr;
    uint8_t indblkshift = dnp->dn_indblkshift;
    uint64_t datablksz = (uint64_t)dnp->dn_datablkszsec << SPA_MINBLOCKSHIFT;
    uint64_t indblksz = (indblkshift < 64) ? (1ULL << indblkshift) : 0;
    uint64_t epb = (indblkshift > SPA_BLKPTRSHIFT)
        ? (1ULL << (indblkshift - SPA_BLKPTRSHIFT)) : 0;
    boolean_t has_spill = (dnp->dn_flags & DNODE_FLAG_SPILL_BLKPTR) ? B_TRUE : B_FALSE;

    out_hdr->objset_id = objset_id;
    out_hdr->object_id = obj_id;
    out_hdr->nlevels = nlevels;
    out_hdr->indblkshift = indblkshift;
    out_hdr->nblkptr = nblkptr;
    out_hdr->data_block_size = datablksz;
    out_hdr->metadata_block_size = indblksz;
    out_hdr->max_blkid = dnp->dn_maxblkid;
    out_hdr->epb = epb;

    if (!has_parent) {
        uint32_t non_empty = 0;
        uint64_t fill_sum = 0;
        size_t emitted = 0;

        for (uint8_t i = 0; i < nblkptr && i < 3; i++) {
            const blkptr_t *bp = &dnp->dn_blkptr[i];
            if (!BP_IS_HOLE(bp) || BP_GET_BIRTH(bp) != 0)
                non_empty++;
            fill_sum += BP_GET_FILL(bp);

            if (out_entries != NULL && emitted < entries_cap) {
                vz_block_tree_entry_t *ent = &out_entries[emitted++];
                memset(ent, 0, sizeof (*ent));
                ent->index = (uint32_t)i;
                ent->level = root_level;
                ent->blkid = i;
                ent->logical_offset = vz_blkid_to_offset(dnp, root_level, i);
                ent->has_children = (root_level > 0 && !BP_IS_HOLE(bp) &&
                    !BP_IS_EMBEDDED(bp) && !BP_IS_REDACTED(bp)) ? 1 : 0;
                vz_decode_blkptr(bp, &ent->bp);
            }
        }

        out_hdr->level = root_level;
        out_hdr->total_slots = nblkptr;
        out_hdr->non_empty_slots = non_empty;
        out_hdr->fill_sum = fill_sum;
        out_hdr->fill_mismatch = 0;
        if (has_spill) {
            out_hdr->has_spill = 1;
            vz_decode_blkptr(DN_SPILL_BLKPTR(dnp), &out_hdr->spill_blkptr);
        }
        *out_entries_len = emitted;
    } else {
        if (parent_level == 0) {
            if (dnode_held) dnode_rele(dn, VZ_BLK_DN_TAG);
            vz_close_objset(&osh);
            vz_set_err(err_buf, err_buf_len, "L0 data blocks have no child block pointers");
            return (EINVAL);
        }

        blkptr_t parent_bp;
        zbookmark_phys_t parent_zb;
        err = vz_find_object_blkptr(handle->spa, dn, objset_id, obj_id,
            parent_level, parent_blkid, &parent_bp, &parent_zb,
            err_buf, err_buf_len);
        if (err != 0) {
            if (dnode_held) dnode_rele(dn, VZ_BLK_DN_TAG);
            vz_close_objset(&osh);
            return (err);
        }

        if (BP_IS_HOLE(&parent_bp) || BP_IS_EMBEDDED(&parent_bp) ||
            BP_IS_REDACTED(&parent_bp)) {
            if (dnode_held) dnode_rele(dn, VZ_BLK_DN_TAG);
            vz_close_objset(&osh);
            vz_set_err(err_buf, err_buf_len,
                "block at L%u blkid %" PRIu64 " is hole/embedded/redacted",
                (unsigned)parent_level, parent_blkid);
            return (EINVAL);
        }

        arc_flags_t aflags = ARC_FLAG_WAIT;
        arc_buf_t *abuf = NULL;
        err = arc_read(NULL, handle->spa, &parent_bp, arc_getbuf_func, &abuf,
            ZIO_PRIORITY_ASYNC_READ, ZIO_FLAG_CANFAIL, &aflags, &parent_zb);
        if (err != 0 || abuf == NULL) {
            if (dnode_held) dnode_rele(dn, VZ_BLK_DN_TAG);
            vz_close_objset(&osh);
            vz_set_err(err_buf, err_buf_len,
                "arc_read failed for L%u blkid %" PRIu64 ": %s (%d)",
                (unsigned)parent_level, parent_blkid, strerror(err), err);
            return (err != 0 ? err : EIO);
        }

        uint32_t block_epb = (uint32_t)(BP_GET_LSIZE(&parent_bp) >> SPA_BLKPTRSHIFT);
        const blkptr_t *cbp = (const blkptr_t *)abuf->b_data;
        uint8_t child_level = (uint8_t)(parent_level - 1);

        uint32_t non_empty = 0;
        uint64_t fill_sum = 0;
        for (uint32_t i = 0; i < block_epb; i++) {
            if (!BP_IS_HOLE(&cbp[i]) || BP_GET_BIRTH(&cbp[i]) != 0)
                non_empty++;
            fill_sum += BP_GET_FILL(&cbp[i]);
        }

        out_hdr->has_parent = 1;
        out_hdr->parent_level = parent_level;
        out_hdr->parent_blkid = parent_blkid;
        out_hdr->parent_logical_offset = vz_blkid_to_offset(dnp, parent_level, parent_blkid);
        vz_decode_blkptr(&parent_bp, &out_hdr->parent_bp);

        out_hdr->level = child_level;
        out_hdr->total_slots = block_epb;
        out_hdr->non_empty_slots = non_empty;
        out_hdr->fill_sum = fill_sum;
        out_hdr->fill_mismatch = (fill_sum != BP_GET_FILL(&parent_bp)) ? 1 : 0;

        size_t emitted = 0;
        for (uint32_t i = offset; i < block_epb; i++) {
            const blkptr_t *bp = &cbp[i];
            if (!include_holes && BP_IS_HOLE(bp) && BP_GET_BIRTH(bp) == 0)
                continue;

            if (emitted >= (size_t)limit) {
                out_hdr->has_more = 1;
                out_hdr->next_offset = i;
                break;
            }

            if (out_entries != NULL) {
                uint64_t child_blkid = parent_blkid * (uint64_t)block_epb + i;
                vz_block_tree_entry_t *ent = &out_entries[emitted];
                memset(ent, 0, sizeof (*ent));
                ent->index = i;
                ent->level = child_level;
                ent->blkid = child_blkid;
                ent->logical_offset = vz_blkid_to_offset(dnp, child_level, child_blkid);
                ent->has_children = (child_level > 0 && !BP_IS_HOLE(bp) &&
                    !BP_IS_EMBEDDED(bp) && !BP_IS_REDACTED(bp)) ? 1 : 0;
                vz_decode_blkptr(bp, &ent->bp);
            }
            emitted++;
        }

        arc_buf_destroy(abuf, &abuf);
        *out_entries_len = emitted;
    }

    if (dnode_held)
        dnode_rele(dn, VZ_BLK_DN_TAG);
    vz_close_objset(&osh);
    return (0);
}

/* ---- Block reading & checksum / decompression helpers ---- */

static vdev_t *
vz_lookup_vdev_by_id(vdev_t *root, uint64_t vdev_id)
{
    if (root == NULL)
        return (NULL);
    if (vdev_id < root->vdev_children)
        return (root->vdev_child[vdev_id]);
    return (NULL);
}

static vdev_t *
vz_lookup_vdev_recursive_path(vdev_t *vd, const char *spec)
{
    if (vd == NULL || spec == NULL)
        return (NULL);
    if (vd->vdev_path != NULL && strcmp(vd->vdev_path, spec) == 0)
        return (vd);
    for (uint64_t i = 0; i < vd->vdev_children; i++) {
        vdev_t *found = vz_lookup_vdev_recursive_path(vd->vdev_child[i], spec);
        if (found != NULL)
            return (found);
    }
    return (NULL);
}

static vdev_t *
vz_lookup_vdev(spa_t *spa, const char *vdev_spec, uint64_t fallback_id)
{
    vdev_t *rvd = spa->spa_root_vdev;
    if (rvd == NULL)
        return (NULL);

    if (vdev_spec == NULL || vdev_spec[0] == '\0') {
        return (vz_lookup_vdev_by_id(rvd, fallback_id));
    }

    boolean_t all_digits_or_dot = B_TRUE;
    for (const char *p = vdev_spec; *p != '\0'; p++) {
        if (!isdigit((unsigned char)*p) && *p != '.') {
            all_digits_or_dot = B_FALSE;
            break;
        }
    }

    if (all_digits_or_dot) {
        vdev_t *cur = rvd;
        char *dup = strdup(vdev_spec);
        if (dup == NULL)
            return (NULL);
        char *saveptr = NULL;
        char *tok = strtok_r(dup, ".", &saveptr);
        while (tok != NULL && cur != NULL) {
            char *endp = NULL;
            unsigned long long idx = strtoull(tok, &endp, 10);
            if (endp == tok || *endp != '\0' || idx >= cur->vdev_children) {
                cur = NULL;
                break;
            }
            cur = cur->vdev_child[idx];
            tok = strtok_r(NULL, ".", &saveptr);
        }
        free(dup);
        if (cur != NULL && cur != rvd)
            return (cur);
    }

    return (vz_lookup_vdev_recursive_path(rvd, vdev_spec));
}

static boolean_t
vz_compute_cksum(spa_t *spa, enum zio_checksum ck, abd_t *abd, uint64_t size,
    int byteswap, zio_cksum_t *out)
{
    memset(out, 0, sizeof (*out));
    if (ck >= ZIO_CHECKSUM_FUNCTIONS)
        return (B_FALSE);

    zio_checksum_info_t *ci = &zio_checksum_table[ck];
    if (ci->ci_func[byteswap ? 1 : 0] == NULL)
        return (B_FALSE);
    if (ci->ci_flags & ZCHECKSUM_FLAG_EMBEDDED)
        return (B_FALSE);
    if (ck == ZIO_CHECKSUM_OFF || ck == ZIO_CHECKSUM_NOPARITY ||
        ck == ZIO_CHECKSUM_INHERIT || ck == ZIO_CHECKSUM_ON)
        return (B_FALSE);

    blkptr_t dummy;
    BP_ZERO(&dummy);
    BP_SET_BYTEORDER(&dummy, byteswap ? !ZFS_HOST_BYTEORDER : ZFS_HOST_BYTEORDER);
    (void) zio_checksum_error_impl(spa, &dummy, ck, abd, size, 0, NULL);

    ci->ci_func[byteswap ? 1 : 0](abd, size, spa->spa_cksum_tmpls[ck], out);
    return (B_TRUE);
}

static boolean_t
vz_try_decompress(abd_t *pabd, uint64_t lsize, uint64_t psize,
    enum zio_compress cfunc, void *lbuf, void *lbuf2)
{
    memset(lbuf, 0x00, lsize);
    memset(lbuf2, 0xff, lsize);

    abd_t labd, labd2;
    abd_get_from_buf_struct(&labd, lbuf, lsize);
    abd_get_from_buf_struct(&labd2, lbuf2, lsize);

    boolean_t ok = B_FALSE;
    if (zio_decompress_data(cfunc, pabd, &labd, psize, lsize, NULL) == 0 &&
        zio_decompress_data(cfunc, pabd, &labd2, psize, lsize, NULL) == 0 &&
        memcmp(lbuf, lbuf2, lsize) == 0) {
        ok = B_TRUE;
    }

    abd_free(&labd2);
    abd_free(&labd);
    return (ok);
}

static boolean_t
vz_autodetect_decompress(abd_t *pabd, uint64_t psize, uint64_t hint_lsize,
    void **out_buf, uint64_t *out_lsize, enum zio_compress *out_cfunc)
{
    *out_buf = NULL;
    *out_lsize = 0;
    *out_cfunc = ZIO_COMPRESS_OFF;

    static const enum zio_compress candidates[] = {
        ZIO_COMPRESS_LZ4,
        ZIO_COMPRESS_ZSTD,
        ZIO_COMPRESS_GZIP_1,
        ZIO_COMPRESS_LZJB,
        ZIO_COMPRESS_ZLE
    };
    const size_t ncands = sizeof (candidates) / sizeof (candidates[0]);

    uint64_t min_lsize = (hint_lsize > psize) ? hint_lsize : (psize + SPA_MINBLOCKSIZE);
    uint64_t max_lsize = (hint_lsize > psize) ? hint_lsize : (128ULL * 1024ULL);
    if (max_lsize > SPA_MAXBLOCKSIZE)
        max_lsize = SPA_MAXBLOCKSIZE;
    if (min_lsize > max_lsize)
        return (B_FALSE);

    void *lbuf = malloc((size_t)max_lsize);
    void *lbuf2 = malloc((size_t)max_lsize);
    if (lbuf == NULL || lbuf2 == NULL) {
        free(lbuf);
        free(lbuf2);
        return (B_FALSE);
    }

    for (size_t pass = 0; pass < 2; pass++) {
        for (uint64_t ls = min_lsize; ls <= max_lsize; ls += SPA_MINBLOCKSIZE) {
            if (hint_lsize == 0 && pass == 0 && !ISP2(ls))
                continue;
            if (hint_lsize == 0 && pass == 1 && ISP2(ls))
                continue;

            for (size_t c = 0; c < ncands - 1; c++) {
                if (vz_try_decompress(pabd, ls, psize, candidates[c], lbuf, lbuf2)) {
                    free(lbuf2);
                    *out_buf = lbuf;
                    *out_lsize = ls;
                    *out_cfunc = candidates[c];
                    return (B_TRUE);
                }
            }
        }
        if (hint_lsize > psize)
            break;
    }

    for (uint64_t ls = min_lsize; ls <= max_lsize; ls += SPA_MINBLOCKSIZE) {
        if (hint_lsize == 0 && !ISP2(ls))
            continue;
        if (vz_try_decompress(pabd, ls, psize, ZIO_COMPRESS_ZLE, lbuf, lbuf2)) {
            free(lbuf2);
            *out_buf = lbuf;
            *out_lsize = ls;
            *out_cfunc = ZIO_COMPRESS_ZLE;
            return (B_TRUE);
        }
    }

    free(lbuf);
    free(lbuf2);
    return (B_FALSE);
}

static void
vz_collect_indirect_bps(const uint8_t *buf, size_t len,
    vz_indirect_bp_t **out_arr, size_t *out_len)
{
    *out_arr = NULL;
    *out_len = 0;
    if (buf == NULL || len < sizeof (blkptr_t))
        return;

    size_t count = len / sizeof (blkptr_t);
    const blkptr_t *bps = (const blkptr_t *)buf;

    size_t non_empty = 0;
    for (size_t i = 0; i < count && non_empty < VZ_MAX_INDIRECT_EMIT; i++) {
        if (BP_IS_HOLE(&bps[i]) && BP_GET_BIRTH(&bps[i]) == 0)
            continue;
        non_empty++;
    }
    if (non_empty == 0)
        return;

    vz_indirect_bp_t *arr = calloc(non_empty, sizeof (*arr));
    if (arr == NULL)
        return;

    size_t emitted = 0;
    for (size_t i = 0; i < count && emitted < non_empty; i++) {
        if (BP_IS_HOLE(&bps[i]) && BP_GET_BIRTH(&bps[i]) == 0)
            continue;
        arr[emitted].index = i;
        vz_decode_blkptr(&bps[i], &arr[emitted].bp);
        emitted++;
    }
    *out_arr = arr;
    *out_len = emitted;
}

static void
vz_fill_vdev_ref(vdev_t *vd, vz_block_read_result_t *out)
{
    if (vd == NULL)
        return;
    out->has_vdev = 1;
    out->vdev_id = vd->vdev_id;
    const char *vtype = (vd->vdev_ops != NULL && vd->vdev_ops->vdev_op_type[0] != '\0')
        ? vd->vdev_ops->vdev_op_type
        : "unknown";
    (void) snprintf(out->vdev_type, sizeof (out->vdev_type), "%s", vtype);
    if (vd->vdev_path != NULL)
        out->vdev_path = strdup(vd->vdev_path);
}

static size_t
vz_slice_bounds(uint64_t total_len, uint64_t view_offset, uint64_t view_len,
    size_t *out_start)
{
    if (view_len == 0)
        view_len = VZ_DEFAULT_VIEW_LEN;
    if (view_len > VZ_MAX_VIEW_LEN)
        view_len = VZ_MAX_VIEW_LEN;

    if (view_offset >= total_len) {
        *out_start = 0;
        return (0);
    }
    uint64_t avail = total_len - view_offset;
    uint64_t take = avail < view_len ? avail : view_len;
    *out_start = (size_t)view_offset;
    return ((size_t)take);
}

static uint8_t *
vz_copy_slice(const uint8_t *src, size_t start, size_t slice_len)
{
    if (src == NULL || slice_len == 0)
        return (NULL);
    uint8_t *dst = malloc(slice_len);
    if (dst != NULL)
        memcpy(dst, src + start, slice_len);
    return (dst);
}

void
vz_block_read_result_free(vz_block_read_result_t *res)
{
    if (res == NULL)
        return;
    free(res->vdev_path);
    res->vdev_path = NULL;
    free(res->raw_slice);
    res->raw_slice = NULL;
    res->raw_slice_len = 0;
    free(res->dec_slice);
    res->dec_slice = NULL;
    res->dec_slice_len = 0;
    free(res->indirect_bps);
    res->indirect_bps = NULL;
    res->indirect_len = 0;
}

int
vz_block_read_object(
    vz_spa_t *handle,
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
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || out == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid spa handle or out pointer");
        return (EINVAL);
    }
    memset(out, 0, sizeof (*out));
    out->ck_verified = -1;

    if (view_len == 0)
        view_len = VZ_DEFAULT_VIEW_LEN;
    if (view_len > VZ_MAX_VIEW_LEN)
        view_len = VZ_MAX_VIEW_LEN;

    vz_os_handle_t osh;
    int err = vz_open_objset(handle->spa, objset_id, &osh, err_buf, err_buf_len);
    if (err != 0)
        return (err);

    dnode_t *dn = NULL;
    boolean_t dnode_held = B_FALSE;
    err = vz_hold_dnode(osh.os, obj_id, &dn, &dnode_held, err_buf, err_buf_len);
    if (err != 0) {
        vz_close_objset(&osh);
        return (err);
    }

    blkptr_t bp;
    zbookmark_phys_t zb;
    if (is_spill) {
        if (dn->dn_phys == NULL || !(dn->dn_phys->dn_flags & DNODE_FLAG_SPILL_BLKPTR)) {
            if (dnode_held) dnode_rele(dn, VZ_BLK_DN_TAG);
            vz_close_objset(&osh);
            vz_set_err(err_buf, err_buf_len, "object %" PRIu64 " has no spill block", obj_id);
            return (ENOENT);
        }
        bp = *DN_SPILL_BLKPTR(dn->dn_phys);
        SET_BOOKMARK(&zb, objset_id, obj_id, 0, DMU_SPILL_BLKID);
    } else {
        err = vz_find_object_blkptr(handle->spa, dn, objset_id, obj_id,
            level, blkid, &bp, &zb, err_buf, err_buf_len);
        if (err != 0) {
            if (dnode_held) dnode_rele(dn, VZ_BLK_DN_TAG);
            vz_close_objset(&osh);
            return (err);
        }
    }

    if (dnode_held) dnode_rele(dn, VZ_BLK_DN_TAG);
    vz_close_objset(&osh);

    spa_t *spa = handle->spa;
    vz_decode_blkptr(&bp, &out->blkptr);

    out->is_dva_source = 0;
    if (is_spill) {
        (void) snprintf(out->spec, sizeof (out->spec), "objset %" PRIu64 " obj %" PRIu64 " spill",
            objset_id, obj_id);
    } else {
        (void) snprintf(out->spec, sizeof (out->spec), "objset %" PRIu64 " obj %" PRIu64 " L%u blkid %" PRIu64,
            objset_id, obj_id, (unsigned)level, blkid);
    }

    uint8_t *raw_buf = NULL;
    uint64_t raw_size = 0;
    uint8_t *dec_buf = NULL;
    uint64_t dec_size = 0;
    boolean_t decompressed = B_FALSE;

    (void) snprintf(out->compress_used, sizeof (out->compress_used), "%s",
        out->blkptr.compress_name);
    (void) snprintf(out->ck_algo, sizeof (out->ck_algo), "%s",
        out->blkptr.checksum_name);

    if (BP_IS_HOLE(&bp)) {
        (void) snprintf(out->ck_algo, sizeof (out->ck_algo), "none (hole)");
    } else if (BP_IS_EMBEDDED(&bp)) {
        raw_size = BPE_GET_PSIZE(&bp);
        dec_size = BPE_GET_LSIZE(&bp);
        (void) snprintf(out->ck_algo, sizeof (out->ck_algo), "embedded (covered by parent)");

        if (raw_size > 0) {
            raw_buf = calloc(1, (size_t)raw_size);
            if (raw_buf != NULL)
                decode_embedded_bp_compressed(&bp, raw_buf);
        }
        if (dec_size > 0 && BPE_GET_ETYPE(&bp) == BP_EMBEDDED_TYPE_DATA) {
            dec_buf = calloc(1, (size_t)dec_size);
            if (dec_buf != NULL) {
                int derr = decode_embedded_bp(&bp, dec_buf, (int)dec_size);
                if (derr == 0) {
                    decompressed = B_TRUE;
                } else {
                    (void) snprintf(out->decompress_error, sizeof (out->decompress_error),
                        "decode_embedded_bp failed: %s (%d)", strerror(derr), derr);
                    free(dec_buf);
                    dec_buf = NULL;
                    dec_size = 0;
                }
            }
        }
    } else {
        uint64_t psize = BP_GET_PSIZE(&bp);
        uint64_t lsize = BP_GET_LSIZE(&bp);
        enum zio_compress comp = (enum zio_compress)BP_GET_COMPRESS(&bp);
        enum zio_checksum cksum = (enum zio_checksum)BP_GET_CHECKSUM(&bp);

        if (BP_GET_NDVAS(&bp) > 0) {
            spa_config_enter(spa, SCL_CONFIG, VZ_BLK_CFG_TAG, RW_READER);
            vdev_t *vd_ref = vz_lookup_vdev_by_id(spa->spa_root_vdev,
                DVA_GET_VDEV(&bp.blk_dva[0]));
            vz_fill_vdev_ref(vd_ref, out);
            spa_config_exit(spa, SCL_CONFIG, VZ_BLK_CFG_TAG);
        }

        if (psize == 0 || psize > SPA_MAXBLOCKSIZE || lsize > SPA_MAXBLOCKSIZE) {
            vz_block_read_result_free(out);
            vz_set_err(err_buf, err_buf_len,
                "block sizes out of bounds (psize=%" PRIu64 ", lsize=%" PRIu64 ")",
                psize, lsize);
            return (EINVAL);
        }

        abd_t *pabd = abd_alloc_for_io(psize, B_FALSE);
        spa_config_enter(spa, SCL_STATE, VZ_BLK_STATE_TAG, RW_READER);
        zio_t *zio = zio_root(spa, NULL, NULL, ZIO_FLAG_CANFAIL);
        zio_nowait(zio_read(zio, spa, &bp, pabd, psize, NULL, NULL,
            ZIO_PRIORITY_SYNC_READ, ZIO_FLAG_CANFAIL | ZIO_FLAG_RAW, &zb));
        err = zio_wait(zio);
        spa_config_exit(spa, SCL_STATE, VZ_BLK_STATE_TAG);

        if (err != 0) {
            abd_free(pabd);
            vz_block_read_result_free(out);
            vz_set_err(err_buf, err_buf_len,
                "raw zio_read failed: %s (%d)", strerror(err), err);
            return (err);
        }

        raw_size = psize;
        raw_buf = malloc((size_t)psize);
        if (raw_buf != NULL)
            abd_copy_to_buf(raw_buf, pabd, psize);

        out->has_expected_cksum = 1;
        for (int i = 0; i < 4; i++)
            out->expected_cksum[i] = bp.blk_cksum.zc_word[i];

        if (BP_IS_GANG(&bp)) {
            (void) snprintf(out->ck_algo, sizeof (out->ck_algo), "gang");
        } else if (cksum != ZIO_CHECKSUM_OFF && cksum < ZIO_CHECKSUM_FUNCTIONS) {
            int ck_err = zio_checksum_error_impl(spa, &bp, cksum, pabd, psize, 0, NULL);
            out->ck_verified = (ck_err == 0) ? 1 : 0;
            if (ck_err != 0) {
                (void) snprintf(out->ck_error, sizeof (out->ck_error),
                    "checksum mismatch (%s, errno %d)", strerror(ck_err), ck_err);
            }
            zio_cksum_t actual;
            if (vz_compute_cksum(spa, cksum, pabd, psize,
                BP_SHOULD_BYTESWAP(&bp), &actual)) {
                out->has_computed_cksum = 1;
                for (int i = 0; i < 4; i++)
                    out->computed_cksum[i] = actual.zc_word[i];
            }
        }

        if (BP_IS_ENCRYPTED(&bp)) {
            (void) snprintf(out->decompress_error, sizeof (out->decompress_error),
                "block is encrypted; cannot decrypt without dataset key");
        } else if (BP_IS_GANG(&bp)) {
            abd_t *labd = abd_alloc_for_io(lsize, B_FALSE);
            spa_config_enter(spa, SCL_STATE, VZ_BLK_STATE_TAG, RW_READER);
            zio_t *lzio = zio_root(spa, NULL, NULL, ZIO_FLAG_CANFAIL);
            zio_nowait(zio_read(lzio, spa, &bp, labd, lsize, NULL, NULL,
                ZIO_PRIORITY_SYNC_READ, ZIO_FLAG_CANFAIL, &zb));
            int lerr = zio_wait(lzio);
            spa_config_exit(spa, SCL_STATE, VZ_BLK_STATE_TAG);
            if (lerr == 0) {
                dec_buf = malloc((size_t)lsize);
                if (dec_buf != NULL) {
                    abd_copy_to_buf(dec_buf, labd, lsize);
                    dec_size = lsize;
                    decompressed = B_TRUE;
                    out->ck_verified = 1;
                }
            } else {
                (void) snprintf(out->decompress_error, sizeof (out->decompress_error),
                    "gang block read failed: %s (%d)", strerror(lerr), lerr);
                if (lerr == ECKSUM)
                    out->ck_verified = 0;
            }
            abd_free(labd);
        } else if (comp == ZIO_COMPRESS_OFF || comp == ZIO_COMPRESS_EMPTY) {
            dec_size = lsize;
            dec_buf = calloc(1, (size_t)lsize);
            if (dec_buf != NULL && raw_buf != NULL) {
                size_t copy_n = (raw_size < lsize) ? (size_t)raw_size : (size_t)lsize;
                memcpy(dec_buf, raw_buf, copy_n);
                decompressed = B_TRUE;
            }
        } else {
            dec_buf = calloc(1, (size_t)lsize);
            if (dec_buf != NULL) {
                abd_t labd;
                abd_get_from_buf_struct(&labd, dec_buf, lsize);
                int derr = zio_decompress_data(comp, pabd, &labd, psize, lsize, NULL);
                abd_free(&labd);
                if (derr == 0) {
                    dec_size = lsize;
                    decompressed = B_TRUE;
                } else {
                    (void) snprintf(out->decompress_error, sizeof (out->decompress_error),
                        "zio_decompress_data(%s) failed: %s (%d)",
                        vz_compress_name((uint8_t)comp), strerror(derr), derr);
                    free(dec_buf);
                    dec_buf = NULL;
                }
            }
        }

        abd_free(pabd);

        if (decompressed && dec_buf != NULL && BP_SHOULD_BYTESWAP(&bp) &&
            BP_GET_LEVEL(&bp) > 0) {
            byteswap_uint64_array(dec_buf, dec_size);
        }
    }

    size_t raw_start = 0;
    size_t raw_slice_len = vz_slice_bounds(raw_size, view_offset, view_len, &raw_start);
    size_t dec_start = 0;
    size_t dec_slice_len = decompressed
        ? vz_slice_bounds(dec_size, view_offset, view_len, &dec_start)
        : 0;

    out->is_hole = out->blkptr.is_hole;
    out->is_embedded = out->blkptr.is_embedded;
    out->is_encrypted = out->blkptr.is_encrypted;
    out->decompressed = decompressed ? 1 : 0;
    out->raw_size = raw_size;
    out->decompressed_size = dec_size;
    out->view_offset = view_offset;
    out->view_len = view_len;

    out->raw_slice = vz_copy_slice(raw_buf, raw_start, raw_slice_len);
    out->raw_slice_len = out->raw_slice != NULL ? raw_slice_len : 0;
    if (decompressed && dec_buf != NULL) {
        out->dec_slice = vz_copy_slice(dec_buf, dec_start, dec_slice_len);
        out->dec_slice_len = out->dec_slice != NULL ? dec_slice_len : 0;
    }

    if ((parse_indirect != 0 || out->blkptr.level > 0) && decompressed && dec_buf != NULL) {
        vz_collect_indirect_bps(dec_buf, (size_t)dec_size,
            &out->indirect_bps, &out->indirect_len);
    }

    free(raw_buf);
    free(dec_buf);
    return (0);
}

int
vz_block_read_dva(
    vz_spa_t *handle,
    const char *vdev_spec,
    const vz_block_read_dva_opts_t *opts,
    vz_block_read_result_t *out,
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || opts == NULL || out == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid arguments to vz_block_read_dva");
        return (EINVAL);
    }
    memset(out, 0, sizeof (*out));
    out->is_dva_source = 1;
    out->ck_verified = -1;

    uint64_t offset = opts->offset;
    uint64_t psize = opts->psize;
    uint64_t lsize = opts->lsize > 0 ? opts->lsize : psize;
    uint64_t view_offset = opts->view_offset;
    uint64_t view_len = opts->view_len > 0 ? opts->view_len : VZ_DEFAULT_VIEW_LEN;
    if (view_len > VZ_MAX_VIEW_LEN)
        view_len = VZ_MAX_VIEW_LEN;

    if (psize == 0 || psize > SPA_MAXBLOCKSIZE || lsize > SPA_MAXBLOCKSIZE) {
        vz_set_err(err_buf, err_buf_len,
            "invalid block size (psize=%" PRIu64 ", lsize=%" PRIu64 ")", psize, lsize);
        return (EINVAL);
    }
    if (!IS_P2ALIGNED(offset, DEV_BSIZE) || !IS_P2ALIGNED(psize, DEV_BSIZE) ||
        !IS_P2ALIGNED(lsize, DEV_BSIZE)) {
        vz_set_err(err_buf, err_buf_len,
            "offset (0x%" PRIx64 "), psize (0x%" PRIx64 "), and lsize (0x%" PRIx64 ") must be 512-byte aligned",
            offset, psize, lsize);
        return (EINVAL);
    }

    spa_t *spa = handle->spa;
    spa_config_enter(spa, SCL_STATE, VZ_BLK_STATE_TAG, RW_READER);
    vdev_t *vd = vz_lookup_vdev(spa, vdev_spec, opts->vdev_id);
    if (vd == NULL) {
        spa_config_exit(spa, SCL_STATE, VZ_BLK_STATE_TAG);
        vz_set_err(err_buf, err_buf_len,
            "vdev '%s' (id %" PRIu64 ") not found in pool",
            vdev_spec != NULL ? vdev_spec : "", opts->vdev_id);
        return (ENOENT);
    }

    vz_fill_vdev_ref(vd, out);

    blkptr_t blk;
    BP_ZERO(&blk);
    dva_t *dva = &blk.blk_dva[0];
    DVA_SET_VDEV(dva, vd->vdev_id);
    DVA_SET_OFFSET(dva, offset);
    DVA_SET_GANG(dva, opts->is_gang ? 1 : 0);
    DVA_SET_ASIZE(dva, vdev_psize_to_asize(vd, psize));

    BP_SET_BIRTH(&blk, TXG_INITIAL, TXG_INITIAL);
    BP_SET_LSIZE(&blk, lsize);
    BP_SET_PSIZE(&blk, psize);
    BP_SET_COMPRESS(&blk, opts->has_compress_id ? opts->compress_id : ZIO_COMPRESS_OFF);
    BP_SET_CHECKSUM(&blk, opts->has_checksum_id ? opts->checksum_id : ZIO_CHECKSUM_OFF);
    BP_SET_TYPE(&blk, DMU_OT_NONE);
    BP_SET_LEVEL(&blk, 0);
    BP_SET_DEDUP(&blk, 0);
    BP_SET_BYTEORDER(&blk, opts->byteorder ? 1 : 0);

    if (opts->has_expected_cksum) {
        for (int i = 0; i < 4; i++)
            blk.blk_cksum.zc_word[i] = opts->expected_cksum[i];
    }

    abd_t *pabd = abd_alloc_for_io(psize, B_FALSE);
    zio_t *zio = zio_root(spa, NULL, NULL, ZIO_FLAG_CANFAIL);

    if (vd == vd->vdev_top) {
        zio_nowait(zio_read(zio, spa, &blk, pabd, psize, NULL, NULL,
            ZIO_PRIORITY_SYNC_READ, ZIO_FLAG_CANFAIL | ZIO_FLAG_RAW, NULL));
    } else {
        zio_nowait(zio_vdev_child_io(zio, &blk, vd, offset, pabd, psize,
            ZIO_TYPE_READ, ZIO_PRIORITY_SYNC_READ,
            ZIO_FLAG_DONT_PROPAGATE | ZIO_FLAG_DONT_RETRY |
            ZIO_FLAG_CANFAIL | ZIO_FLAG_RAW | ZIO_FLAG_OPTIONAL,
            NULL, NULL));
    }

    uint64_t resolved_vdev_id = vd->vdev_id;
    int err = zio_wait(zio);
    spa_config_exit(spa, SCL_STATE, VZ_BLK_STATE_TAG);

    if (err != 0) {
        abd_free(pabd);
        vz_block_read_result_free(out);
        vz_set_err(err_buf, err_buf_len,
            "vdev read at %" PRIu64 ":0x%" PRIx64 ":0x%" PRIx64 " failed: %s (%d)",
            resolved_vdev_id, offset, psize, strerror(err), err);
        return (err);
    }

    uint8_t *raw_buf = malloc((size_t)psize);
    if (raw_buf == NULL) {
        abd_free(pabd);
        vz_block_read_result_free(out);
        vz_set_err(err_buf, err_buf_len, "out of memory");
        return (ENOMEM);
    }
    abd_copy_to_buf(raw_buf, pabd, psize);

    uint8_t *dec_buf = NULL;
    uint64_t dec_size = 0;
    boolean_t decompressed = B_FALSE;
    const char *compress_used = "off";

    if (opts->decompress) {
        if (opts->has_compress_id) {
            enum zio_compress comp = (enum zio_compress)opts->compress_id;
            compress_used = vz_compress_name(opts->compress_id);
            if (comp == ZIO_COMPRESS_OFF || comp == ZIO_COMPRESS_EMPTY) {
                dec_buf = calloc(1, (size_t)lsize);
                if (dec_buf != NULL) {
                    memcpy(dec_buf, raw_buf, psize < lsize ? (size_t)psize : (size_t)lsize);
                    dec_size = lsize;
                    decompressed = B_TRUE;
                }
            } else {
                dec_buf = calloc(1, (size_t)lsize);
                if (dec_buf != NULL) {
                    abd_t labd;
                    abd_get_from_buf_struct(&labd, dec_buf, lsize);
                    int derr = zio_decompress_data(comp, pabd, &labd, psize, lsize, NULL);
                    abd_free(&labd);
                    if (derr == 0) {
                        dec_size = lsize;
                        decompressed = B_TRUE;
                    } else {
                        (void) snprintf(out->decompress_error, sizeof (out->decompress_error),
                            "zio_decompress_data(%s) failed: %s (%d)",
                            compress_used, strerror(derr), derr);
                        free(dec_buf);
                        dec_buf = NULL;
                    }
                }
            }
        } else {
            enum zio_compress detected = ZIO_COMPRESS_OFF;
            void *auto_buf = NULL;
            uint64_t auto_lsize = 0;
            uint64_t hint_lsize = (opts->lsize > psize) ? opts->lsize : 0;
            if (vz_autodetect_decompress(pabd, psize, hint_lsize,
                &auto_buf, &auto_lsize, &detected)) {
                dec_buf = (uint8_t *)auto_buf;
                dec_size = auto_lsize;
                decompressed = B_TRUE;
                compress_used = vz_compress_name((uint8_t)detected);
            } else {
                (void) snprintf(out->decompress_error, sizeof (out->decompress_error),
                    "unable to auto-detect compression algorithm for block");
            }
        }
    }

    (void) snprintf(out->compress_used, sizeof (out->compress_used), "%s", compress_used);
    (void) snprintf(out->ck_algo, sizeof (out->ck_algo), "%s",
        opts->has_checksum_id ? vz_checksum_name(opts->checksum_id) : "none");

    if (opts->verify_checksum) {
        int byteswap = BP_SHOULD_BYTESWAP(&blk);
        if (opts->has_checksum_id && opts->checksum_id != ZIO_CHECKSUM_OFF &&
            opts->checksum_id < ZIO_CHECKSUM_FUNCTIONS) {
            enum zio_checksum ck = (enum zio_checksum)opts->checksum_id;
            zio_cksum_t actual;
            if (vz_compute_cksum(spa, ck, pabd, psize, byteswap, &actual)) {
                out->has_computed_cksum = 1;
                for (int i = 0; i < 4; i++)
                    out->computed_cksum[i] = actual.zc_word[i];
            }
            if (opts->has_expected_cksum) {
                out->has_expected_cksum = 1;
                for (int i = 0; i < 4; i++)
                    out->expected_cksum[i] = blk.blk_cksum.zc_word[i];
                int ck_err = zio_checksum_error_impl(spa, &blk, ck, pabd, psize, 0, NULL);
                out->ck_verified = (ck_err == 0) ? 1 : 0;
                if (ck_err != 0) {
                    (void) snprintf(out->ck_error, sizeof (out->ck_error),
                        "checksum mismatch (%s, errno %d)", strerror(ck_err), ck_err);
                }
            }
        } else {
            static const enum zio_checksum algos[] = {
                ZIO_CHECKSUM_FLETCHER_2,
                ZIO_CHECKSUM_FLETCHER_4,
                ZIO_CHECKSUM_SHA256,
                ZIO_CHECKSUM_SHA512,
                ZIO_CHECKSUM_SKEIN,
                ZIO_CHECKSUM_BLAKE3
            };
            (void) snprintf(out->ck_algo, sizeof (out->ck_algo), "multi");
            for (size_t i = 0; i < sizeof (algos) / sizeof (algos[0]); i++) {
                zio_cksum_t actual;
                if (vz_compute_cksum(spa, algos[i], pabd, psize, byteswap, &actual)) {
                    vz_computed_cksum_t *slot = &out->computed_all[out->computed_all_count++];
                    (void) snprintf(slot->algorithm, sizeof (slot->algorithm), "%s",
                        vz_checksum_name((uint8_t)algos[i]));
                    for (int w = 0; w < 4; w++)
                        slot->words[w] = actual.zc_word[w];
                }
            }
        }
    }

    abd_free(pabd);

    if (opts->lsize > 0 && opts->lsize != psize) {
        (void) snprintf(out->spec, sizeof (out->spec), "%" PRIu64 ":%" PRIx64 ":%" PRIx64 "/%" PRIx64,
            resolved_vdev_id, offset, lsize, psize);
    } else {
        (void) snprintf(out->spec, sizeof (out->spec), "%" PRIu64 ":%" PRIx64 ":%" PRIx64,
            resolved_vdev_id, offset, psize);
    }

    vz_decode_blkptr(&blk, &out->blkptr);

    size_t raw_start = 0;
    size_t raw_slice_len = vz_slice_bounds(psize, view_offset, view_len, &raw_start);
    size_t dec_start = 0;
    size_t dec_slice_len = decompressed
        ? vz_slice_bounds(dec_size, view_offset, view_len, &dec_start)
        : 0;

    out->decompressed = decompressed ? 1 : 0;
    out->raw_size = psize;
    out->decompressed_size = dec_size;
    out->view_offset = view_offset;
    out->view_len = view_len;

    out->raw_slice = vz_copy_slice(raw_buf, raw_start, raw_slice_len);
    out->raw_slice_len = out->raw_slice != NULL ? raw_slice_len : 0;
    if (decompressed && dec_buf != NULL) {
        out->dec_slice = vz_copy_slice(dec_buf, dec_start, dec_slice_len);
        out->dec_slice_len = out->dec_slice != NULL ? dec_slice_len : 0;
    }

    if (opts->parse_indirect) {
        const uint8_t *target = (decompressed && dec_buf != NULL) ? dec_buf : raw_buf;
        size_t target_len = (decompressed && dec_buf != NULL) ? (size_t)dec_size : (size_t)psize;
        vz_collect_indirect_bps(target, target_len,
            &out->indirect_bps, &out->indirect_len);
    }

    free(raw_buf);
    free(dec_buf);
    return (0);
}
