use std::ffi::{CString, c_char};
use std::ptr;

use zpool_sys::{
    vz_bookmark_info_t, vz_dataset_info_t, vz_dsl_dataset_get_info, vz_dsl_dataset_hold,
    vz_dsl_dataset_name_by_obj, vz_dsl_dataset_rele, vz_dsl_dataset_t, vz_dsl_dir_get_info,
    vz_dsl_dir_hold, vz_dsl_dir_info_t, vz_dsl_dir_rele, vz_dsl_dir_t, vz_dsl_get_mos_summary,
    vz_dsl_is_internal_dir_name, vz_dsl_lock_t, vz_dsl_lookup_bookmark, vz_dsl_mos,
    vz_dsl_pool_enter, vz_dsl_pool_exit, vz_dsl_root_dir, vz_mos_summary_t, vz_objset_t,
    vz_pool_feature_t, vz_spa_feature_count, vz_spa_get_feature, vz_spa_t,
};

use crate::error::ZpoolError;
use crate::format::{c_buf_to_string, c_ptr_to_string, convert_blkptr};
use crate::models::{
    BookmarkInfo, CloneRef, DatasetInfo, DslDirNode, MosSummary, PoolDatasetsResponse,
    PoolFeatureInfo, UsedBreakdown,
};

use super::{SpaHandle, ZapCursor, map_errno};

const MAX_DSL_DIR_DEPTH: usize = 64;

struct DslPoolGuard {
    ptr: *mut vz_dsl_lock_t,
}

impl DslPoolGuard {
    fn enter(spa: *mut vz_spa_t) -> Result<Self, ZpoolError> {
        let mut ptr: *mut vz_dsl_lock_t = ptr::null_mut();
        let mut err_buf = [0 as c_char; 512];
        let rc = unsafe { vz_dsl_pool_enter(spa, &mut ptr, err_buf.as_mut_ptr(), err_buf.len()) };
        if rc != 0 {
            return Err(map_errno(rc, "datasets", &err_buf, false));
        }
        Ok(Self { ptr })
    }
}

impl Drop for DslPoolGuard {
    fn drop(&mut self) {
        if !self.ptr.is_null() {
            unsafe { vz_dsl_pool_exit(self.ptr) };
            self.ptr = ptr::null_mut();
        }
    }
}

struct DslDirGuard {
    ptr: *mut vz_dsl_dir_t,
}

impl DslDirGuard {
    unsafe fn hold(lock: *const vz_dsl_lock_t, dir_obj: u64, name: &str) -> Option<Self> {
        let c_name = CString::new(name).ok()?;
        let mut ptr: *mut vz_dsl_dir_t = ptr::null_mut();
        let rc = unsafe { vz_dsl_dir_hold(lock, dir_obj, c_name.as_ptr(), &mut ptr) };
        if rc == 0 && !ptr.is_null() {
            Some(Self { ptr })
        } else {
            None
        }
    }
}

impl Drop for DslDirGuard {
    fn drop(&mut self) {
        if !self.ptr.is_null() {
            unsafe { vz_dsl_dir_rele(self.ptr) };
            self.ptr = ptr::null_mut();
        }
    }
}

struct DslDatasetGuard {
    ptr: *mut vz_dsl_dataset_t,
}

impl DslDatasetGuard {
    unsafe fn hold(lock: *const vz_dsl_lock_t, ds_obj: u64) -> Option<Self> {
        if ds_obj == 0 {
            return None;
        }
        let mut ptr: *mut vz_dsl_dataset_t = ptr::null_mut();
        let rc = unsafe { vz_dsl_dataset_hold(lock, ds_obj, &mut ptr) };
        if rc == 0 && !ptr.is_null() {
            Some(Self { ptr })
        } else {
            None
        }
    }
}

impl Drop for DslDatasetGuard {
    fn drop(&mut self) {
        if !self.ptr.is_null() {
            unsafe { vz_dsl_dataset_rele(self.ptr) };
            self.ptr = ptr::null_mut();
        }
    }
}

impl SpaHandle {
    pub fn datasets(&self) -> Result<PoolDatasetsResponse, ZpoolError> {
        let lock = DslPoolGuard::enter(self.ptr)?;
        let mos_ptr = unsafe { vz_dsl_mos(lock.ptr) };

        let mut raw_mos = vz_mos_summary_t::default();
        unsafe { vz_dsl_get_mos_summary(lock.ptr, &mut raw_mos) };

        let pool_name = c_buf_to_string(&raw_mos.pool_name);
        let mos = MosSummary {
            id: "0".to_string(),
            name: "mos".to_string(),
            objset_type: "META".to_string(),
            creation_txg: raw_mos.creation_txg.to_string(),
            used_bytes: raw_mos.used_bytes.to_string(),
            compressed_bytes: raw_mos.compressed_bytes.to_string(),
            uncompressed_bytes: raw_mos.uncompressed_bytes.to_string(),
            used_objects: raw_mos.used_objects.to_string(),
            root_dir_obj: raw_mos.root_dir_obj.to_string(),
            mos_dir_obj: raw_mos.mos_dir_obj.to_string(),
            free_dir_obj: raw_mos.free_dir_obj.to_string(),
            leak_dir_obj: raw_mos.leak_dir_obj.to_string(),
            origin_snap_obj: raw_mos.origin_snap_obj.to_string(),
            rootbp: convert_blkptr(&raw_mos.rootbp),
        };

        let root_dd = unsafe { vz_dsl_root_dir(lock.ptr) };
        let root_dir = if root_dd.is_null() {
            None
        } else {
            Some(unsafe { build_dsl_dir_node(lock.ptr, mos_ptr, root_dd, Some(&pool_name), 0) })
        };

        let feat_count = unsafe { vz_spa_feature_count() };
        let mut features = Vec::with_capacity(feat_count);
        for idx in 0..feat_count {
            let mut f = vz_pool_feature_t::default();
            unsafe { vz_spa_get_feature(self.ptr, idx, &mut f) };
            let state = if f.active != 0 {
                "active"
            } else if f.enabled != 0 {
                "enabled"
            } else {
                "disabled"
            };
            features.push(PoolFeatureInfo {
                name: unsafe { c_ptr_to_string(f.name) },
                guid: unsafe { c_ptr_to_string(f.guid) },
                description: unsafe { c_ptr_to_string(f.description) },
                state: state.to_string(),
                refcount: (f.has_refcount != 0).then(|| f.refcount.to_string()),
                enabled_txg: (f.has_enabled_txg != 0).then(|| f.enabled_txg.to_string()),
                readonly_compat: f.readonly_compat != 0,
                mos: f.mos != 0,
                per_dataset: f.per_dataset != 0,
                activate_on_enable: f.activate_on_enable != 0,
            });
        }

        Ok(PoolDatasetsResponse {
            pool: pool_name,
            guid: raw_mos.pool_guid.to_string(),
            mos,
            root_dir,
            features,
        })
    }
}

unsafe fn collect_zap_u64_sorted(mos: *const vz_objset_t, zap_obj: u64) -> Vec<(String, u64)> {
    let Some(mut cur) = (unsafe { ZapCursor::open(mos, zap_obj) }) else {
        return Vec::new();
    };

    let mut items = Vec::new();
    while let Some(attr) = cur.next_item() {
        if attr.integer_length != 8 || attr.num_integers < 1 {
            continue;
        }
        if let Some(name) = attr.name {
            items.push((name, attr.first_integer));
        }
    }
    items.sort_by(|a, b| a.0.cmp(&b.0));
    items
}

unsafe fn collect_clones(
    lock: *const vz_dsl_lock_t,
    mos: *const vz_objset_t,
    clones_zap_obj: u64,
) -> Vec<CloneRef> {
    if clones_zap_obj == 0 {
        return Vec::new();
    }
    let Some(mut cur) = (unsafe { ZapCursor::open(mos, clones_zap_obj) }) else {
        return Vec::new();
    };

    let mut clones = Vec::new();
    while let Some(attr) = cur.next_item() {
        let clone_ds_obj = attr.first_integer;
        let mut name_buf = [0 as c_char; 256];
        let _ = unsafe {
            vz_dsl_dataset_name_by_obj(lock, clone_ds_obj, name_buf.as_mut_ptr(), name_buf.len())
        };
        let resolved = c_buf_to_string(&name_buf);
        let name = if !resolved.is_empty() {
            resolved
        } else {
            attr.name.unwrap_or_default()
        };
        clones.push(CloneRef {
            id: clone_ds_obj.to_string(),
            name,
        });
    }
    clones
}

unsafe fn build_dataset_info(
    lock: *const vz_dsl_lock_t,
    mos: *const vz_objset_t,
    ds: *mut vz_dsl_dataset_t,
    short_name: Option<&str>,
) -> DatasetInfo {
    let mut raw = vz_dataset_info_t::default();
    unsafe { vz_dsl_dataset_get_info(lock, ds, &mut raw) };

    let full_name = c_buf_to_string(&raw.full_name);
    let short = short_name
        .map(str::to_owned)
        .unwrap_or_else(|| full_name.clone());
    let next_clones = unsafe { collect_clones(lock, mos, raw.next_clones_obj) };

    DatasetInfo {
        id: raw.id.to_string(),
        name: full_name,
        short_name: short,
        objset_type: c_buf_to_string(&raw.objset_type),
        has_objset: raw.has_objset != 0,
        is_snapshot: raw.is_snapshot != 0,
        inconsistent: raw.inconsistent != 0,
        encrypted: raw.encrypted != 0,
        dir_obj: raw.dir_obj.to_string(),
        prev_snap_obj: raw.prev_snap_obj.to_string(),
        prev_snap_txg: raw.prev_snap_txg.to_string(),
        next_snap_obj: raw.next_snap_obj.to_string(),
        snapnames_zapobj: raw.snapnames_zapobj.to_string(),
        deadlist_obj: raw.deadlist_obj.to_string(),
        next_clones_obj: raw.next_clones_obj.to_string(),
        props_obj: raw.props_obj.to_string(),
        userrefs_obj: raw.userrefs_obj.to_string(),
        bookmarks_obj: raw.bookmarks_obj.to_string(),
        num_children: raw.num_children.to_string(),
        creation_time: raw.creation_time.to_string(),
        creation_txg: raw.creation_txg.to_string(),
        referenced_bytes: raw.referenced_bytes.to_string(),
        compressed_bytes: raw.compressed_bytes.to_string(),
        uncompressed_bytes: raw.uncompressed_bytes.to_string(),
        unique_bytes: raw.unique_bytes.to_string(),
        used_objects: raw.used_objects.to_string(),
        fsid_guid: raw.fsid_guid.to_string(),
        guid: raw.guid.to_string(),
        guid_hex: format!("0x{:016x}", raw.guid),
        flags: raw.flags.to_string(),
        next_clones,
        rootbp: convert_blkptr(&raw.rootbp),
    }
}

unsafe fn collect_bookmarks(
    lock: *const vz_dsl_lock_t,
    mos: *const vz_objset_t,
    head_ds: *mut vz_dsl_dataset_t,
    bookmarks_obj: u64,
    ds_full_name: &str,
) -> Vec<BookmarkInfo> {
    if head_ds.is_null() || bookmarks_obj == 0 {
        return Vec::new();
    }
    let Some(mut cur) = (unsafe { ZapCursor::open(mos, bookmarks_obj) }) else {
        return Vec::new();
    };

    let mut out = Vec::new();
    while let Some(attr) = cur.next_item() {
        let Some(bm_name) = attr.name else {
            continue;
        };
        let Ok(c_bm_name) = CString::new(bm_name.as_str()) else {
            continue;
        };

        let mut raw = vz_bookmark_info_t::default();
        let _ = unsafe {
            vz_dsl_lookup_bookmark(
                lock,
                head_ds,
                c_bm_name.as_ptr(),
                attr.integer_length,
                attr.num_integers,
                &mut raw,
            )
        };

        let full_name = format!("{ds_full_name}#{bm_name}");
        out.push(BookmarkInfo {
            name: bm_name,
            full_name,
            guid: raw.guid.to_string(),
            guid_hex: format!("0x{:016x}", raw.guid),
            creation_txg: raw.creation_txg.to_string(),
            creation_time: raw.creation_time.to_string(),
            redaction_obj: raw.redaction_obj.to_string(),
            flags: raw.flags.to_string(),
            referenced_bytes: raw.referenced_bytes.to_string(),
            compressed_bytes: raw.compressed_bytes.to_string(),
            uncompressed_bytes: raw.uncompressed_bytes.to_string(),
            ivset_guid: raw.ivset_guid.to_string(),
        });
    }
    out
}

unsafe fn build_dsl_dir_node(
    lock: *const vz_dsl_lock_t,
    mos: *const vz_objset_t,
    dd: *const vz_dsl_dir_t,
    short_name: Option<&str>,
    depth: usize,
) -> DslDirNode {
    let mut raw = vz_dsl_dir_info_t::default();
    unsafe { vz_dsl_dir_get_info(lock, dd, &mut raw) };

    let myname = c_buf_to_string(&raw.dd_myname);
    let display_short = match short_name {
        Some(s) if !s.is_empty() => s.to_owned(),
        _ => myname,
    };
    let full_name = c_buf_to_string(&raw.full_name);

    let is_internal = CString::new(display_short.as_str())
        .map(|cs| unsafe { vz_dsl_is_internal_dir_name(cs.as_ptr()) != 0 })
        .unwrap_or(false);

    let origin_name = (raw.has_origin_name != 0).then(|| c_buf_to_string(&raw.origin_name));
    let clones = unsafe { collect_clones(lock, mos, raw.clones_obj) };

    let head_guard = unsafe { DslDatasetGuard::hold(lock, raw.head_dataset_obj) };
    let mut snapshots = Vec::new();
    let mut bookmarks = Vec::new();

    let head_dataset = if let Some(ref hds) = head_guard {
        let info = unsafe { build_dataset_info(lock, mos, hds.ptr, Some(&display_short)) };
        let snapnames_zap = info.snapnames_zapobj.parse::<u64>().unwrap_or(0);
        let bookmarks_zap = info.bookmarks_obj.parse::<u64>().unwrap_or(0);

        if snapnames_zap != 0 {
            for (snap_name, snap_obj) in unsafe { collect_zap_u64_sorted(mos, snapnames_zap) } {
                if let Some(snap_guard) = unsafe { DslDatasetGuard::hold(lock, snap_obj) } {
                    snapshots.push(unsafe {
                        build_dataset_info(lock, mos, snap_guard.ptr, Some(&snap_name))
                    });
                }
            }
        }

        bookmarks = unsafe { collect_bookmarks(lock, mos, hds.ptr, bookmarks_zap, &full_name) };
        Some(info)
    } else {
        None
    };

    drop(head_guard);

    let mut children = Vec::new();
    if raw.child_dir_zapobj != 0 && depth < MAX_DSL_DIR_DEPTH {
        for (child_name, child_obj) in unsafe { collect_zap_u64_sorted(mos, raw.child_dir_zapobj) }
        {
            if let Some(child_dd) = unsafe { DslDirGuard::hold(lock, child_obj, &child_name) } {
                children.push(unsafe {
                    build_dsl_dir_node(lock, mos, child_dd.ptr, Some(&child_name), depth + 1)
                });
            }
        }
    }

    DslDirNode {
        id: raw.id.to_string(),
        name: display_short,
        full_name,
        is_internal,
        parent_dir_obj: raw.parent_dir_obj.to_string(),
        head_dataset_obj: raw.head_dataset_obj.to_string(),
        origin_obj: raw.origin_obj.to_string(),
        origin_name,
        child_dir_zapobj: raw.child_dir_zapobj.to_string(),
        props_zapobj: raw.props_zapobj.to_string(),
        deleg_zapobj: raw.deleg_zapobj.to_string(),
        clones_obj: raw.clones_obj.to_string(),
        creation_time: raw.creation_time.to_string(),
        used_bytes: raw.used_bytes.to_string(),
        compressed_bytes: raw.compressed_bytes.to_string(),
        uncompressed_bytes: raw.uncompressed_bytes.to_string(),
        quota: raw.quota.to_string(),
        reserved: raw.reserved.to_string(),
        flags: raw.flags.to_string(),
        used_breakdown: UsedBreakdown {
            head: raw.used_head.to_string(),
            snap: raw.used_snap.to_string(),
            child: raw.used_child.to_string(),
            child_rsrv: raw.used_child_rsrv.to_string(),
            refrsrv: raw.used_refrsrv.to_string(),
        },
        clones,
        head_dataset,
        snapshots,
        bookmarks,
        children,
    }
}
