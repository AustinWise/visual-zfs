use std::ffi::c_char;
use std::ptr;

use zpool_sys::{
    nvlist_t, vz_discover_pools, vz_labels_result_free, vz_labels_result_t, vz_pool_info_t,
    vz_read_labels, vz_spa_clone_config, vz_spa_config_enter_read, vz_spa_config_exit_read,
    vz_spa_get_summary, vz_spa_guid_val, vz_spa_l2cache_at, vz_spa_l2cache_count, vz_spa_name_ptr,
    vz_spa_root_vdev, vz_spa_spare_at, vz_spa_spares_count, vz_spa_t, vz_vdev_child_at,
    vz_vdev_get_info, vz_vdev_info_t, vz_vdev_t,
};

use crate::error::ZpoolError;
use crate::format::{c_buf_to_string, c_ptr_to_opt_string, c_ptr_to_string, convert_uberblock};
use crate::models::{
    LabelInspection, PoolSummary, VdevLabelInfo, VdevNode, VdevTreeResponse, pool_state_name,
};
use crate::nvlist::{NvList, OwnedNvList};

use super::{SpaHandle, map_errno, opt_cstring, to_cstring};

struct SpaConfigReadGuard {
    spa: *mut vz_spa_t,
}

impl SpaConfigReadGuard {
    fn enter(spa: *mut vz_spa_t) -> Self {
        unsafe { vz_spa_config_enter_read(spa) };
        Self { spa }
    }
}

impl Drop for SpaConfigReadGuard {
    fn drop(&mut self) {
        unsafe { vz_spa_config_exit_read(self.spa) };
    }
}

struct LabelsResultGuard(vz_labels_result_t);

impl Drop for LabelsResultGuard {
    fn drop(&mut self) {
        unsafe { vz_labels_result_free(&mut self.0) };
    }
}

impl SpaHandle {
    pub fn summary(&self) -> Result<PoolSummary, ZpoolError> {
        let mut raw = vz_pool_info_t::default();
        let mut cfg_ptr: *mut nvlist_t = ptr::null_mut();
        let mut err_buf = [0 as c_char; 512];

        let rc = unsafe {
            vz_spa_get_summary(
                self.ptr,
                &mut raw,
                &mut cfg_ptr,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        let owned_cfg = unsafe { OwnedNvList::from_raw(cfg_ptr) };
        if rc != 0 {
            return Err(map_errno(rc, "spa", &err_buf, false));
        }

        let config = owned_cfg.map(|c| c.to_nvlist());
        let features_for_read = config
            .as_ref()
            .and_then(|c| c.get_nvlist("features_for_read"))
            .map(|feats| {
                let mut keys: Vec<String> = feats.keys().map(str::to_owned).collect();
                keys.sort();
                keys
            })
            .unwrap_or_default();

        Ok(PoolSummary {
            name: c_buf_to_string(&raw.name),
            guid: raw.guid.to_string(),
            guid_hex: format!("0x{:016x}", raw.guid),
            version: raw.version.to_string(),
            state: raw.state,
            state_name: pool_state_name(raw.state).to_string(),
            config_txg: raw.config_txg.to_string(),
            root_vdev_children: raw.root_vdev_children,
            min_ashift: raw.min_ashift,
            max_ashift: raw.max_ashift,
            uberblock: convert_uberblock(&raw.uberblock),
            features_for_read,
            config,
        })
    }

    pub fn vdev_tree(&self) -> Result<VdevTreeResponse, ZpoolError> {
        let _lock = SpaConfigReadGuard::enter(self.ptr);

        let pool = unsafe { c_ptr_to_string(vz_spa_name_ptr(self.ptr)) };
        let guid = unsafe { vz_spa_guid_val(self.ptr) };

        let root_ptr = unsafe { vz_spa_root_vdev(self.ptr) };
        let root = if root_ptr.is_null() {
            None
        } else {
            Some(unsafe { build_vdev_node(root_ptr, "root") })
        };

        let spares_len = unsafe { vz_spa_spares_count(self.ptr) };
        let mut spares = Vec::with_capacity(spares_len);
        for i in 0..spares_len {
            let vd = unsafe { vz_spa_spare_at(self.ptr, i) };
            if !vd.is_null() {
                spares.push(unsafe { build_vdev_node(vd, "spare") });
            }
        }

        let l2_len = unsafe { vz_spa_l2cache_count(self.ptr) };
        let mut l2cache = Vec::with_capacity(l2_len);
        for i in 0..l2_len {
            let vd = unsafe { vz_spa_l2cache_at(self.ptr, i) };
            if !vd.is_null() {
                l2cache.push(unsafe { build_vdev_node(vd, "cache") });
            }
        }

        let mut cfg_ptr: *mut nvlist_t = ptr::null_mut();
        let _ = unsafe { vz_spa_clone_config(self.ptr, &mut cfg_ptr) };
        let config = unsafe { OwnedNvList::from_raw(cfg_ptr) }.map(|c| c.to_nvlist());

        Ok(VdevTreeResponse {
            pool,
            guid: guid.to_string(),
            root,
            spares,
            l2cache,
            config,
        })
    }
}

unsafe fn build_vdev_node(vd: *const vz_vdev_t, role: &str) -> VdevNode {
    let mut info = vz_vdev_info_t::default();
    unsafe { vz_vdev_get_info(vd, &mut info) };

    let mut children = Vec::with_capacity(info.children_count as usize);
    for idx in 0..info.children_count {
        let child_ptr = unsafe { vz_vdev_child_at(vd, idx) };
        if child_ptr.is_null() {
            continue;
        }
        let mut child_info = vz_vdev_info_t::default();
        unsafe { vz_vdev_get_info(child_ptr, &mut child_info) };

        let child_role = if child_info.is_log != 0 {
            "log"
        } else if child_info.is_alloc_special != 0 {
            "special"
        } else if child_info.is_alloc_dedup != 0 {
            "dedup"
        } else if role != "root" {
            role
        } else {
            "data"
        };

        children.push(unsafe { build_vdev_node(child_ptr, child_role) });
    }

    VdevNode {
        id: info.id.to_string(),
        guid: info.guid.to_string(),
        guid_hex: format!("0x{:016x}", info.guid),
        vdev_type: unsafe { c_ptr_to_string(info.vdev_type) },
        role: role.to_string(),
        is_leaf: info.is_leaf != 0,
        state: info.state,
        state_name: unsafe { c_ptr_to_string(info.state_name) },
        path: unsafe { c_ptr_to_opt_string(info.path) },
        devid: unsafe { c_ptr_to_opt_string(info.devid) },
        ashift: info.ashift,
        asize: info.asize.to_string(),
        psize: info.psize.to_string(),
        alloc: info.alloc.to_string(),
        space: info.space.to_string(),
        create_txg: info.create_txg.to_string(),
        is_log: info.is_log != 0,
        is_spare: info.is_spare != 0,
        is_l2cache: info.is_l2cache != 0,
        is_hole: info.is_hole != 0,
        alloc_bias: unsafe { c_ptr_to_string(info.alloc_bias) },
        metaslab_array: info.metaslab_array.to_string(),
        metaslab_shift: info.metaslab_shift,
        metaslab_count: info.metaslab_count.to_string(),
        root_zap: info.root_zap.to_string(),
        top_zap: info.top_zap.to_string(),
        leaf_zap: info.leaf_zap.to_string(),
        read_errors: info.read_errors.to_string(),
        write_errors: info.write_errors.to_string(),
        checksum_errors: info.checksum_errors.to_string(),
        children,
    }
}

pub(crate) fn discover_pools_raw(
    search_dir: Option<&str>,
    cachefile: Option<&str>,
) -> Result<Option<NvList>, ZpoolError> {
    let c_search = opt_cstring(search_dir)?;
    let c_cache = opt_cstring(cachefile)?;
    let mut pools_ptr: *mut nvlist_t = ptr::null_mut();
    let mut err_buf = [0 as c_char; 512];

    let rc = unsafe {
        vz_discover_pools(
            c_search.as_ref().map_or(ptr::null(), |s| s.as_ptr()),
            c_cache.as_ref().map_or(ptr::null(), |s| s.as_ptr()),
            &mut pools_ptr,
            err_buf.as_mut_ptr(),
            err_buf.len(),
        )
    };

    let owned = unsafe { OwnedNvList::from_raw(pools_ptr) };
    if rc != 0 {
        return Err(map_errno(rc, "discover", &err_buf, false));
    }

    Ok(owned.map(|n| n.to_nvlist()))
}

pub(crate) fn read_labels_raw(path: &str) -> Result<LabelInspection, ZpoolError> {
    let c_path = to_cstring(path)?;
    let mut guard = LabelsResultGuard(vz_labels_result_t::default());
    let mut err_buf = [0 as c_char; 512];

    let rc = unsafe {
        vz_read_labels(
            c_path.as_ptr(),
            &mut guard.0,
            err_buf.as_mut_ptr(),
            err_buf.len(),
        )
    };

    if rc != 0 {
        return Err(map_errno(rc, path, &err_buf, false));
    }

    let res = &guard.0;
    let mut labels = Vec::with_capacity(res.labels.len());
    for lbl in &res.labels {
        let nvlist = if lbl.nvlist.is_null() {
            None
        } else {
            Some(unsafe { NvList::from_raw_ptr(lbl.nvlist) })
        };

        let ubs_slice = if lbl.uberblocks.is_null() || lbl.uberblock_count == 0 {
            &[]
        } else {
            unsafe { std::slice::from_raw_parts(lbl.uberblocks, lbl.uberblock_count as usize) }
        };
        let uberblocks = ubs_slice.iter().map(convert_uberblock).collect();

        labels.push(VdevLabelInfo {
            index: lbl.index,
            offset: lbl.offset.to_string(),
            offset_hex: format!("0x{:x}", lbl.offset),
            readable: lbl.readable != 0,
            nvlist_checksum_valid: lbl.nvlist_checksum_valid != 0,
            nvlist,
            uberblocks,
        });
    }

    Ok(LabelInspection {
        path: path.to_string(),
        file_size: res.file_size.to_string(),
        ashift: res.ashift,
        uberblock_shift: res.uberblock_shift,
        uberblock_size: res.uberblock_size.to_string(),
        uberblock_slots: res.uberblock_slots,
        active_txg: res.active_txg.to_string(),
        labels,
    })
}
