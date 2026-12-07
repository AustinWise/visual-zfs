#define _GNU_SOURCE
#include "vz_internal.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/zfs_context.h>
#include <sys/spa.h>
#include <sys/spa_impl.h>
#include <sys/dmu.h>
#include <sys/dmu_objset.h>
#include <sys/dsl_pool.h>
#include <sys/dsl_dir.h>
#include <sys/dsl_dataset.h>
#include <sys/dsl_bookmark.h>
#include <sys/zap.h>
#include <sys/zfeature.h>

typedef struct vz_name_obj {
    char *name;
    uint64_t obj;
} vz_name_obj_t;

static int
vz_name_obj_cmp(const void *a, const void *b)
{
    const vz_name_obj_t *na = (const vz_name_obj_t *)a;
    const vz_name_obj_t *nb = (const vz_name_obj_t *)b;
    return (strcmp(na->name, nb->name));
}

static void
vz_free_name_obj_list(vz_name_obj_t *arr, size_t count)
{
    if (arr == NULL)
        return;
    for (size_t i = 0; i < count; i++) {
        free(arr[i].name);
    }
    free(arr);
}

static void
vz_collect_zap_u64_entries(objset_t *mos, uint64_t zap_obj,
    vz_name_obj_t **out_arr, size_t *out_count)
{
    *out_arr = NULL;
    *out_count = 0;
    if (zap_obj == 0)
        return;

    zap_cursor_t zc;
    zap_attribute_t *za = zap_attribute_alloc();
    if (za == NULL)
        return;

    vz_name_obj_t *arr = NULL;
    size_t count = 0;
    size_t cap = 0;

    for (zap_cursor_init(&zc, mos, zap_obj);
        zap_cursor_retrieve(&zc, za) == 0;
        zap_cursor_advance(&zc)) {
        if (za->za_integer_length != 8 || za->za_num_integers < 1)
            continue;
        if (count == cap) {
            size_t new_cap = cap == 0 ? 8 : cap * 2;
            vz_name_obj_t *next = realloc(arr, new_cap * sizeof (*arr));
            if (next == NULL)
                break;
            arr = next;
            cap = new_cap;
        }
        arr[count].name = strdup(za->za_name);
        arr[count].obj = za->za_first_integer;
        if (arr[count].name == NULL)
            break;
        count++;
    }
    zap_cursor_fini(&zc);
    zap_attribute_free(za);

    if (count > 1) {
        qsort(arr, count, sizeof (*arr), vz_name_obj_cmp);
    }
    *out_arr = arr;
    *out_count = count;
}

static boolean_t
vz_is_internal_dir_name(const char *name)
{
    if (name == NULL)
        return (B_FALSE);
    return (name[0] == '$' ||
        strcmp(name, MOS_DIR_NAME) == 0 ||
        strcmp(name, ORIGIN_DIR_NAME) == 0 ||
        strcmp(name, FREE_DIR_NAME) == 0 ||
        strcmp(name, LEAK_DIR_NAME) == 0);
}

static void
vz_write_dataset_json(FILE *fp, dsl_pool_t *dp, objset_t *mos,
    dsl_dataset_t *ds, const char *short_name)
{
    dsl_dataset_phys_t *phys = dsl_dataset_phys(ds);
    char full_name[ZFS_MAX_DATASET_NAME_LEN];
    full_name[0] = '\0';
    dsl_dataset_name(ds, full_name);

    const char *ost_name = "NONE";
    boolean_t encrypted = B_FALSE;
    boolean_t is_origin_dir = (dp->dp_origin_snap != NULL &&
        ds->ds_dir == dp->dp_origin_snap->ds_dir);
    boolean_t has_objset = (!is_origin_dir && !BP_IS_HOLE(&phys->ds_bp));
    if (has_objset) {
        objset_t *os = NULL;
        if (dmu_objset_from_ds(ds, &os) == 0 && os != NULL) {
            ost_name = vz_ost_name(dmu_objset_type(os));
            encrypted = os->os_encrypted;
        }
    }

    uint64_t used_objects = BP_GET_FILL(&phys->ds_bp);
    boolean_t is_snap = dsl_dataset_is_snapshot(ds) ? B_TRUE : B_FALSE;
    boolean_t inconsistent = DS_IS_INCONSISTENT(ds) ? B_TRUE : B_FALSE;

    fprintf(fp, "{\"id\":\"%" PRIu64 "\",\"name\":", ds->ds_object);
    vz_json_write_escaped_str(fp, full_name);
    fputs(",\"short_name\":", fp);
    vz_json_write_escaped_str(fp, short_name != NULL ? short_name : full_name);
    fputs(",\"objset_type\":", fp);
    vz_json_write_escaped_str(fp, ost_name);

    fprintf(fp,
        ",\"has_objset\":%s,\"is_snapshot\":%s,\"inconsistent\":%s,\"encrypted\":%s,"
        "\"dir_obj\":\"%" PRIu64 "\",\"prev_snap_obj\":\"%" PRIu64 "\","
        "\"prev_snap_txg\":\"%" PRIu64 "\",\"next_snap_obj\":\"%" PRIu64 "\","
        "\"snapnames_zapobj\":\"%" PRIu64 "\",\"deadlist_obj\":\"%" PRIu64 "\","
        "\"next_clones_obj\":\"%" PRIu64 "\",\"props_obj\":\"%" PRIu64 "\","
        "\"userrefs_obj\":\"%" PRIu64 "\",\"bookmarks_obj\":\"%" PRIu64 "\","
        "\"num_children\":\"%" PRIu64 "\","
        "\"creation_time\":\"%" PRIu64 "\",\"creation_txg\":\"%" PRIu64 "\","
        "\"referenced_bytes\":\"%" PRIu64 "\",\"compressed_bytes\":\"%" PRIu64 "\","
        "\"uncompressed_bytes\":\"%" PRIu64 "\",\"unique_bytes\":\"%" PRIu64 "\","
        "\"used_objects\":\"%" PRIu64 "\","
        "\"fsid_guid\":\"%" PRIu64 "\",\"guid\":\"%" PRIu64 "\","
        "\"guid_hex\":\"0x%016" PRIx64 "\",\"flags\":\"%" PRIu64 "\","
        "\"next_clones\":[",
        has_objset ? "true" : "false",
        is_snap ? "true" : "false",
        inconsistent ? "true" : "false",
        encrypted ? "true" : "false",
        phys->ds_dir_obj,
        phys->ds_prev_snap_obj,
        phys->ds_prev_snap_txg,
        phys->ds_next_snap_obj,
        phys->ds_snapnames_zapobj,
        phys->ds_deadlist_obj,
        phys->ds_next_clones_obj,
        phys->ds_props_obj,
        phys->ds_userrefs_obj,
        ds->ds_bookmarks_obj,
        phys->ds_num_children,
        phys->ds_creation_time,
        phys->ds_creation_txg,
        phys->ds_referenced_bytes,
        phys->ds_compressed_bytes,
        phys->ds_uncompressed_bytes,
        phys->ds_unique_bytes,
        used_objects,
        phys->ds_fsid_guid,
        phys->ds_guid,
        phys->ds_guid,
        phys->ds_flags);

    if (phys->ds_next_clones_obj != 0) {
        zap_cursor_t zc;
        zap_attribute_t *za = zap_attribute_alloc();
        if (za != NULL) {
            boolean_t first = B_TRUE;
            for (zap_cursor_init(&zc, mos, phys->ds_next_clones_obj);
                zap_cursor_retrieve(&zc, za) == 0;
                zap_cursor_advance(&zc)) {
                uint64_t clone_ds_obj = za->za_first_integer;
                char clone_name[ZFS_MAX_DATASET_NAME_LEN];
                clone_name[0] = '\0';
                dsl_dataset_t *cds = NULL;
                if (dsl_dataset_hold_obj(dp, clone_ds_obj, FTAG, &cds) == 0) {
                    dsl_dataset_name(cds, clone_name);
                    dsl_dataset_rele(cds, FTAG);
                }
                if (!first) fputc(',', fp);
                first = B_FALSE;
                fprintf(fp, "{\"id\":\"%" PRIu64 "\",\"name\":", clone_ds_obj);
                vz_json_write_escaped_str(fp, clone_name[0] != '\0' ? clone_name : za->za_name);
                fputc('}', fp);
            }
            zap_cursor_fini(&zc);
            zap_attribute_free(za);
        }
    }

    fputs("],\"rootbp\":", fp);
    vz_blkptr_t decoded_bp;
    vz_decode_blkptr(&phys->ds_bp, &decoded_bp);
    vz_blkptr_write_json(fp, &decoded_bp);
    fputc('}', fp);
}

static void
vz_write_bookmarks_json(FILE *fp, objset_t *mos, dsl_dataset_t *head_ds,
    const char *ds_full_name)
{
    fputc('[', fp);
    if (head_ds == NULL || head_ds->ds_bookmarks_obj == 0) {
        fputc(']', fp);
        return;
    }

    zap_cursor_t zc;
    zap_attribute_t *za = zap_attribute_alloc();
    if (za == NULL) {
        fputc(']', fp);
        return;
    }

    boolean_t first = B_TRUE;
    for (zap_cursor_init(&zc, mos, head_ds->ds_bookmarks_obj);
        zap_cursor_retrieve(&zc, za) == 0;
        zap_cursor_advance(&zc)) {
        zfs_bookmark_phys_t bm;
        memset(&bm, 0, sizeof (bm));

        if (dsl_bookmark_lookup_impl(head_ds, za->za_name, &bm) != 0) {
            /* Fallback: read raw uint64 array from bookmark ZAP. */
            uint64_t num_ints = za->za_num_integers;
            uint64_t max_ints = sizeof (bm) / sizeof (uint64_t);
            if (num_ints > max_ints)
                num_ints = max_ints;
            if (za->za_integer_length == 8 && num_ints > 0) {
                (void) zap_lookup(mos, head_ds->ds_bookmarks_obj,
                    za->za_name, sizeof (uint64_t), num_ints, &bm);
            }
        }

        char full_bm[ZFS_MAX_DATASET_NAME_LEN];
        (void) snprintf(full_bm, sizeof (full_bm), "%s#%s",
            ds_full_name, za->za_name);

        if (!first) fputc(',', fp);
        first = B_FALSE;

        fputs("{\"name\":", fp);
        vz_json_write_escaped_str(fp, za->za_name);
        fputs(",\"full_name\":", fp);
        vz_json_write_escaped_str(fp, full_bm);
        fprintf(fp,
            ",\"guid\":\"%" PRIu64 "\",\"guid_hex\":\"0x%016" PRIx64 "\","
            "\"creation_txg\":\"%" PRIu64 "\",\"creation_time\":\"%" PRIu64 "\","
            "\"redaction_obj\":\"%" PRIu64 "\",\"flags\":\"%" PRIu64 "\","
            "\"referenced_bytes\":\"%" PRIu64 "\",\"compressed_bytes\":\"%" PRIu64 "\","
            "\"uncompressed_bytes\":\"%" PRIu64 "\",\"ivset_guid\":\"%" PRIu64 "\"}",
            bm.zbm_guid,
            bm.zbm_guid,
            bm.zbm_creation_txg,
            bm.zbm_creation_time,
            bm.zbm_redaction_obj,
            bm.zbm_flags,
            bm.zbm_referenced_bytes_refd,
            bm.zbm_compressed_bytes_refd,
            bm.zbm_uncompressed_bytes_refd,
            bm.zbm_ivset_guid);
    }

    zap_cursor_fini(&zc);
    zap_attribute_free(za);
    fputc(']', fp);
}

static void
vz_write_dsl_dir_json(FILE *fp, dsl_pool_t *dp, objset_t *mos,
    dsl_dir_t *dd, const char *short_name, int depth)
{
    dsl_dir_phys_t *phys = dsl_dir_phys(dd);
    char full_name[ZFS_MAX_DATASET_NAME_LEN];
    full_name[0] = '\0';
    dsl_dir_name(dd, full_name);

    const char *display_short = (short_name != NULL && short_name[0] != '\0')
        ? short_name
        : dd->dd_myname;
    boolean_t is_internal = vz_is_internal_dir_name(display_short);

    char origin_name[ZFS_MAX_DATASET_NAME_LEN];
    origin_name[0] = '\0';
    if (phys->dd_origin_obj != 0) {
        dsl_dataset_t *origin_ds = NULL;
        if (dsl_dataset_hold_obj(dp, phys->dd_origin_obj, FTAG, &origin_ds) == 0) {
            dsl_dataset_name(origin_ds, origin_name);
            dsl_dataset_rele(origin_ds, FTAG);
        }
    }

    fprintf(fp, "{\"id\":\"%" PRIu64 "\",\"name\":", dd->dd_object);
    vz_json_write_escaped_str(fp, display_short);
    fputs(",\"full_name\":", fp);
    vz_json_write_escaped_str(fp, full_name);
    fprintf(fp,
        ",\"is_internal\":%s,"
        "\"parent_dir_obj\":\"%" PRIu64 "\",\"head_dataset_obj\":\"%" PRIu64 "\","
        "\"origin_obj\":\"%" PRIu64 "\",\"origin_name\":",
        is_internal ? "true" : "false",
        phys->dd_parent_obj,
        phys->dd_head_dataset_obj,
        phys->dd_origin_obj);
    if (origin_name[0] != '\0')
        vz_json_write_escaped_str(fp, origin_name);
    else
        fputs("null", fp);

    fprintf(fp,
        ",\"child_dir_zapobj\":\"%" PRIu64 "\",\"props_zapobj\":\"%" PRIu64 "\","
        "\"deleg_zapobj\":\"%" PRIu64 "\",\"clones_obj\":\"%" PRIu64 "\","
        "\"creation_time\":\"%" PRIu64 "\","
        "\"used_bytes\":\"%" PRIu64 "\",\"compressed_bytes\":\"%" PRIu64 "\","
        "\"uncompressed_bytes\":\"%" PRIu64 "\","
        "\"quota\":\"%" PRIu64 "\",\"reserved\":\"%" PRIu64 "\","
        "\"flags\":\"%" PRIu64 "\","
        "\"used_breakdown\":{"
            "\"head\":\"%" PRIu64 "\","
            "\"snap\":\"%" PRIu64 "\","
            "\"child\":\"%" PRIu64 "\","
            "\"child_rsrv\":\"%" PRIu64 "\","
            "\"refrsrv\":\"%" PRIu64 "\""
        "},\"clones\":[",
        phys->dd_child_dir_zapobj,
        phys->dd_props_zapobj,
        phys->dd_deleg_zapobj,
        phys->dd_clones,
        phys->dd_creation_time,
        phys->dd_used_bytes,
        phys->dd_compressed_bytes,
        phys->dd_uncompressed_bytes,
        phys->dd_quota,
        phys->dd_reserved,
        phys->dd_flags,
        phys->dd_used_breakdown[DD_USED_HEAD],
        phys->dd_used_breakdown[DD_USED_SNAP],
        phys->dd_used_breakdown[DD_USED_CHILD],
        phys->dd_used_breakdown[DD_USED_CHILD_RSRV],
        phys->dd_used_breakdown[DD_USED_REFRSRV]);

    /* Clones pointing to snapshots of this dsl_dir */
    if (phys->dd_clones != 0) {
        zap_cursor_t zc;
        zap_attribute_t *za = zap_attribute_alloc();
        if (za != NULL) {
            boolean_t first = B_TRUE;
            for (zap_cursor_init(&zc, mos, phys->dd_clones);
                zap_cursor_retrieve(&zc, za) == 0;
                zap_cursor_advance(&zc)) {
                uint64_t clone_ds_obj = za->za_first_integer;
                char clone_name[ZFS_MAX_DATASET_NAME_LEN];
                clone_name[0] = '\0';
                dsl_dataset_t *cds = NULL;
                if (dsl_dataset_hold_obj(dp, clone_ds_obj, FTAG, &cds) == 0) {
                    dsl_dataset_name(cds, clone_name);
                    dsl_dataset_rele(cds, FTAG);
                }
                if (!first) fputc(',', fp);
                first = B_FALSE;
                fprintf(fp, "{\"id\":\"%" PRIu64 "\",\"name\":", clone_ds_obj);
                vz_json_write_escaped_str(fp, clone_name[0] != '\0' ? clone_name : za->za_name);
                fputc('}', fp);
            }
            zap_cursor_fini(&zc);
            zap_attribute_free(za);
        }
    }

    /* Head dataset, snapshots, and bookmarks */
    dsl_dataset_t *head_ds = NULL;
    fputs("],\"head_dataset\":", fp);
    if (phys->dd_head_dataset_obj != 0 &&
        dsl_dataset_hold_obj(dp, phys->dd_head_dataset_obj, FTAG, &head_ds) == 0) {
        vz_write_dataset_json(fp, dp, mos, head_ds, display_short);
    } else {
        fputs("null", fp);
    }

    fputs(",\"snapshots\":[", fp);
    if (head_ds != NULL && dsl_dataset_phys(head_ds)->ds_snapnames_zapobj != 0) {
        vz_name_obj_t *snaps = NULL;
        size_t snap_count = 0;
        vz_collect_zap_u64_entries(mos,
            dsl_dataset_phys(head_ds)->ds_snapnames_zapobj, &snaps, &snap_count);
        boolean_t first = B_TRUE;
        for (size_t i = 0; i < snap_count; i++) {
            dsl_dataset_t *snap_ds = NULL;
            if (dsl_dataset_hold_obj(dp, snaps[i].obj, FTAG, &snap_ds) == 0) {
                if (!first) fputc(',', fp);
                first = B_FALSE;
                vz_write_dataset_json(fp, dp, mos, snap_ds, snaps[i].name);
                dsl_dataset_rele(snap_ds, FTAG);
            }
        }
        vz_free_name_obj_list(snaps, snap_count);
    }

    fputs("],\"bookmarks\":", fp);
    vz_write_bookmarks_json(fp, mos, head_ds, full_name);

    if (head_ds != NULL) {
        dsl_dataset_rele(head_ds, FTAG);
        head_ds = NULL;
    }

    /* Child dsl_dirs */
    fputs(",\"children\":[", fp);
    if (phys->dd_child_dir_zapobj != 0 && depth < 64) {
        vz_name_obj_t *children = NULL;
        size_t child_count = 0;
        vz_collect_zap_u64_entries(mos, phys->dd_child_dir_zapobj,
            &children, &child_count);
        boolean_t first = B_TRUE;
        for (size_t i = 0; i < child_count; i++) {
            dsl_dir_t *child_dd = NULL;
            if (dsl_dir_hold_obj(dp, children[i].obj, children[i].name,
                FTAG, &child_dd) == 0) {
                if (!first) fputc(',', fp);
                first = B_FALSE;
                vz_write_dsl_dir_json(fp, dp, mos, child_dd,
                    children[i].name, depth + 1);
                dsl_dir_rele(child_dd, FTAG);
            }
        }
        vz_free_name_obj_list(children, child_count);
    }

    fputs("]}", fp);
}

static void
vz_write_features_json(FILE *fp, spa_t *spa)
{
    fputc('[', fp);
    for (spa_feature_t f = 0; f < SPA_FEATURES; f++) {
        if (f > 0) fputc(',', fp);
        zfeature_info_t *fi = &spa_feature_table[f];

        boolean_t enabled = spa_feature_is_enabled(spa, f);
        boolean_t active = spa_feature_is_active(spa, f);
        const char *state = active ? "active" : (enabled ? "enabled" : "disabled");

        uint64_t refcount = 0;
        boolean_t has_refcount = B_FALSE;
        if (enabled && feature_get_refcount(spa, fi, &refcount) == 0) {
            has_refcount = B_TRUE;
        }

        uint64_t enabled_txg = 0;
        boolean_t has_txg = B_FALSE;
        if (enabled && spa->spa_feat_enabled_txg_obj != 0 &&
            zap_lookup(spa->spa_meta_objset, spa->spa_feat_enabled_txg_obj,
                fi->fi_guid, sizeof (uint64_t), 1, &enabled_txg) == 0) {
            has_txg = B_TRUE;
        }

        fputs("{\"name\":", fp);
        vz_json_write_escaped_str(fp, fi->fi_uname);
        fputs(",\"guid\":", fp);
        vz_json_write_escaped_str(fp, fi->fi_guid);
        fputs(",\"description\":", fp);
        vz_json_write_escaped_str(fp, fi->fi_desc);
        fputs(",\"state\":", fp);
        vz_json_write_escaped_str(fp, state);

        if (has_refcount) {
            fprintf(fp, ",\"refcount\":\"%" PRIu64 "\"", refcount);
        } else {
            fputs(",\"refcount\":null", fp);
        }

        if (has_txg) {
            fprintf(fp, ",\"enabled_txg\":\"%" PRIu64 "\"", enabled_txg);
        } else {
            fputs(",\"enabled_txg\":null", fp);
        }

        fprintf(fp,
            ",\"readonly_compat\":%s,\"mos\":%s,\"per_dataset\":%s,"
            "\"activate_on_enable\":%s}",
            (fi->fi_flags & ZFEATURE_FLAG_READONLY_COMPAT) ? "true" : "false",
            (fi->fi_flags & ZFEATURE_FLAG_MOS) ? "true" : "false",
            (fi->fi_flags & ZFEATURE_FLAG_PER_DATASET) ? "true" : "false",
            (fi->fi_flags & ZFEATURE_FLAG_ACTIVATE_ON_ENABLE) ? "true" : "false");
    }
    fputc(']', fp);
}

int
vz_spa_get_datasets_json(
    vz_spa_t *handle,
    char **out_json,
    int *json_len,
    char *err_buf,
    size_t err_buf_len)
{
    if (handle == NULL || handle->spa == NULL || out_json == NULL) {
        vz_set_err(err_buf, err_buf_len, "invalid spa handle or out_json");
        return (EINVAL);
    }
    *out_json = NULL;
    if (json_len != NULL)
        *json_len = 0;

    spa_t *spa = handle->spa;
    dsl_pool_t *dp = spa_get_dsl(spa);
    if (dp == NULL || dp->dp_meta_objset == NULL) {
        vz_set_err(err_buf, err_buf_len, "pool DSL state is unavailable");
        return (EIO);
    }

    char *buf = NULL;
    size_t len = 0;
    FILE *fp = open_memstream(&buf, &len);
    if (fp == NULL) {
        vz_set_err(err_buf, err_buf_len, "open_memstream failed");
        return (ENOMEM);
    }

    objset_t *mos = dp->dp_meta_objset;

    dsl_pool_config_enter(dp, FTAG);

    uint64_t mos_used = 0, mos_comp = 0, mos_uncomp = 0;
    if (dp->dp_mos_dir != NULL) {
        dsl_dir_phys_t *mos_phys = dsl_dir_phys(dp->dp_mos_dir);
        mos_used = mos_phys->dd_used_bytes;
        mos_comp = mos_phys->dd_compressed_bytes;
        mos_uncomp = mos_phys->dd_uncompressed_bytes;
    }
    uint64_t mos_objs = BP_GET_FILL(mos->os_rootbp);

    fputs("{\"pool\":", fp);
    vz_json_write_escaped_str(fp, spa_name(spa));
    fprintf(fp, ",\"guid\":\"%" PRIu64 "\",", spa_guid(spa));

    /* MOS summary */
    fprintf(fp,
        "\"mos\":{"
            "\"id\":\"0\","
            "\"name\":\"mos\","
            "\"objset_type\":\"META\","
            "\"creation_txg\":\"%" PRIu64 "\","
            "\"used_bytes\":\"%" PRIu64 "\","
            "\"compressed_bytes\":\"%" PRIu64 "\","
            "\"uncompressed_bytes\":\"%" PRIu64 "\","
            "\"used_objects\":\"%" PRIu64 "\","
            "\"root_dir_obj\":\"%" PRIu64 "\","
            "\"mos_dir_obj\":\"%" PRIu64 "\","
            "\"free_dir_obj\":\"%" PRIu64 "\","
            "\"leak_dir_obj\":\"%" PRIu64 "\","
            "\"origin_snap_obj\":\"%" PRIu64 "\","
            "\"rootbp\":",
        (uint64_t)TXG_INITIAL,
        mos_used,
        mos_comp,
        mos_uncomp,
        mos_objs,
        dp->dp_root_dir_obj,
        dp->dp_mos_dir != NULL ? dp->dp_mos_dir->dd_object : (uint64_t)0,
        dp->dp_free_dir != NULL ? dp->dp_free_dir->dd_object : (uint64_t)0,
        dp->dp_leak_dir != NULL ? dp->dp_leak_dir->dd_object : (uint64_t)0,
        dp->dp_origin_snap != NULL ? dp->dp_origin_snap->ds_object : (uint64_t)0);

    vz_blkptr_t mos_bp;
    vz_decode_blkptr(mos->os_rootbp, &mos_bp);
    vz_blkptr_write_json(fp, &mos_bp);
    fputs("},\"root_dir\":", fp);

    if (dp->dp_root_dir != NULL) {
        vz_write_dsl_dir_json(fp, dp, mos, dp->dp_root_dir, spa_name(spa), 0);
    } else {
        fputs("null", fp);
    }

    fputs(",\"features\":", fp);
    vz_write_features_json(fp, spa);
    fputc('}', fp);

    dsl_pool_config_exit(dp, FTAG);
    fclose(fp);

    *out_json = buf;
    if (json_len != NULL)
        *json_len = (int)len;
    return (0);
}
