use std::ffi::{CStr, CString, c_char, c_int};
use std::ptr;

use serde_json::Value;
use zpool_sys::{
    vz_blkptr_t, vz_block_read_dva_json, vz_block_read_dva_opts_t, vz_block_read_object_json,
    vz_discover_pools_json, vz_fini, vz_free_str, vz_init, vz_objset_get_blocks_json,
    vz_objset_get_object_json, vz_objset_list_objects_json, vz_objset_resolve_path_json,
    vz_pool_info_t, vz_read_labels_json, vz_spa_close, vz_spa_get_datasets_json,
    vz_spa_get_log_spacemap_entries_json, vz_spa_get_log_spacemaps_json,
    vz_spa_get_metaslab_spacemap_json, vz_spa_get_summary, vz_spa_get_vdev_metaslabs_json,
    vz_spa_get_vdev_tree_json, vz_spa_open, vz_spa_t, vz_spacemap_query_t, vz_uberblock_t,
};

use crate::error::ZpoolError;
use crate::models::{
    BlkptrInfo, BlockReadResponse, DvaInfo, LabelInspection, LogSpacemapEntriesResponse,
    MetaslabSpacemapResponse, ObjectBlocksResponse, ObjectDetailResponse, ObjectListResponse,
    PathResolveResponse, PoolDatasetsResponse, PoolLogSpacemapsResponse, PoolSummary,
    ReadDvaBlockParams, ReadObjectBlockParams, SpacemapQueryParams, UberblockInfo,
    VdevMetaslabsResponse, VdevTreeResponse, pool_state_name,
};

/// Default ARC cap (256 MiB), matching OpenZFS `zdb`.
pub const DEFAULT_ARC_MAX_BYTES: u64 = 256 * 1024 * 1024;

/// Minimal Linux errno constants used for mapping C shim error codes.
mod libc_errno {
    pub const EPERM: i32 = 1;
    pub const ENOENT: i32 = 2;
    pub const ESRCH: i32 = 3;
    pub const EACCES: i32 = 13;
    pub const ENOTDIR: i32 = 20;
    pub const EINVAL: i32 = 22;
}

/// Process-global `libzpool` runtime lifecycle guard (`kernel_init` / `kernel_fini`).
pub(crate) struct LibzpoolGuard;

impl LibzpoolGuard {
    pub fn init(arc_max_bytes: u64) -> Result<Self, ZpoolError> {
        let rc = unsafe { vz_init(arc_max_bytes) };
        if rc != 0 {
            return Err(ZpoolError::InitFailed(rc));
        }
        Ok(Self)
    }
}

impl Drop for LibzpoolGuard {
    fn drop(&mut self) {
        unsafe {
            vz_fini();
        }
    }
}

/// RAII handle wrapping an open read-only `spa_t` in `libzpool`.
pub(crate) struct SpaHandle {
    ptr: *mut vz_spa_t,
}

impl SpaHandle {
    pub fn open(
        pool_name: &str,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<Self, ZpoolError> {
        let c_pool = to_cstring(pool_name)?;
        let c_search = opt_cstring(search_dir)?;
        let c_cache = opt_cstring(cachefile)?;

        let mut spa_ptr: *mut vz_spa_t = ptr::null_mut();
        let mut err_buf = [0i8; 512];

        let rc = unsafe {
            vz_spa_open(
                c_pool.as_ptr(),
                c_search.as_ref().map_or(ptr::null(), |s| s.as_ptr()),
                c_cache.as_ref().map_or(ptr::null(), |s| s.as_ptr()),
                &mut spa_ptr,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            return Err(map_errno(rc, pool_name, &err_buf, true));
        }

        Ok(Self { ptr: spa_ptr })
    }

    pub fn summary(&self) -> Result<PoolSummary, ZpoolError> {
        let mut raw = vz_pool_info_t::default();
        let mut cfg_ptr: *mut c_char = ptr::null_mut();
        let mut cfg_len: c_int = 0;
        let mut err_buf = [0i8; 512];

        let rc = unsafe {
            vz_spa_get_summary(
                self.ptr,
                &mut raw,
                &mut cfg_ptr,
                &mut cfg_len,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            if !cfg_ptr.is_null() {
                unsafe { vz_free_str(cfg_ptr) };
            }
            return Err(map_errno(rc, "spa", &err_buf, false));
        }

        let config: Value = if !cfg_ptr.is_null() {
            let json_str = take_c_string(cfg_ptr, cfg_len);
            serde_json::from_str(&json_str)?
        } else {
            Value::Null
        };

        let features_for_read = config
            .get("features_for_read")
            .and_then(|v| v.as_object())
            .map(|obj| {
                let mut keys: Vec<String> = obj.keys().cloned().collect();
                keys.sort();
                keys
            })
            .unwrap_or_default();

        let name = c_buf_to_string(&raw.name);
        Ok(PoolSummary {
            name,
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
        let mut json_ptr: *mut c_char = ptr::null_mut();
        let mut json_len: c_int = 0;
        let mut err_buf = [0i8; 512];

        let rc = unsafe {
            vz_spa_get_vdev_tree_json(
                self.ptr,
                &mut json_ptr,
                &mut json_len,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            if !json_ptr.is_null() {
                unsafe { vz_free_str(json_ptr) };
            }
            return Err(map_errno(rc, "vdevs", &err_buf, false));
        }

        let json_str = take_c_string(json_ptr, json_len);
        let parsed: VdevTreeResponse = serde_json::from_str(&json_str)?;
        Ok(parsed)
    }

    pub fn datasets(&self) -> Result<PoolDatasetsResponse, ZpoolError> {
        let mut json_ptr: *mut c_char = ptr::null_mut();
        let mut json_len: c_int = 0;
        let mut err_buf = [0i8; 512];

        let rc = unsafe {
            vz_spa_get_datasets_json(
                self.ptr,
                &mut json_ptr,
                &mut json_len,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            if !json_ptr.is_null() {
                unsafe { vz_free_str(json_ptr) };
            }
            return Err(map_errno(rc, "datasets", &err_buf, false));
        }

        let json_str = take_c_string(json_ptr, json_len);
        Ok(serde_json::from_str(&json_str)?)
    }

    pub fn list_objects(
        &self,
        objset_id: u64,
        after: Option<u64>,
        limit: u32,
        type_filter: Option<&str>,
    ) -> Result<ObjectListResponse, ZpoolError> {
        let c_filter = opt_cstring(type_filter)?;
        let mut json_ptr: *mut c_char = ptr::null_mut();
        let mut json_len: c_int = 0;
        let mut err_buf = [0i8; 512];

        let rc = unsafe {
            vz_objset_list_objects_json(
                self.ptr,
                objset_id,
                u8::from(after.is_some()),
                after.unwrap_or(0),
                limit,
                c_filter.as_ref().map_or(ptr::null(), |s| s.as_ptr()),
                &mut json_ptr,
                &mut json_len,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            if !json_ptr.is_null() {
                unsafe { vz_free_str(json_ptr) };
            }
            return Err(map_errno(
                rc,
                &format!("objset {objset_id}"),
                &err_buf,
                false,
            ));
        }

        let json_str = take_c_string(json_ptr, json_len);
        Ok(serde_json::from_str(&json_str)?)
    }

    pub fn get_object(
        &self,
        objset_id: u64,
        obj_id: u64,
    ) -> Result<ObjectDetailResponse, ZpoolError> {
        let mut json_ptr: *mut c_char = ptr::null_mut();
        let mut json_len: c_int = 0;
        let mut err_buf = [0i8; 512];

        let rc = unsafe {
            vz_objset_get_object_json(
                self.ptr,
                objset_id,
                obj_id,
                &mut json_ptr,
                &mut json_len,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            if !json_ptr.is_null() {
                unsafe { vz_free_str(json_ptr) };
            }
            return Err(map_errno(
                rc,
                &format!("objset {objset_id} object {obj_id}"),
                &err_buf,
                false,
            ));
        }

        let json_str = take_c_string(json_ptr, json_len);
        Ok(serde_json::from_str(&json_str)?)
    }

    pub fn resolve_path(
        &self,
        objset_id: u64,
        posix_path: &str,
    ) -> Result<PathResolveResponse, ZpoolError> {
        let c_path = to_cstring(posix_path)?;
        let mut json_ptr: *mut c_char = ptr::null_mut();
        let mut json_len: c_int = 0;
        let mut err_buf = [0i8; 512];

        let rc = unsafe {
            vz_objset_resolve_path_json(
                self.ptr,
                objset_id,
                c_path.as_ptr(),
                &mut json_ptr,
                &mut json_len,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            if !json_ptr.is_null() {
                unsafe { vz_free_str(json_ptr) };
            }
            return Err(map_errno(rc, posix_path, &err_buf, false));
        }

        let json_str = take_c_string(json_ptr, json_len);
        Ok(serde_json::from_str(&json_str)?)
    }

    #[allow(clippy::too_many_arguments)]
    pub fn get_object_blocks(
        &self,
        objset_id: u64,
        obj_id: u64,
        parent: Option<(u8, u64)>,
        offset: u32,
        limit: u32,
        include_holes: bool,
    ) -> Result<ObjectBlocksResponse, ZpoolError> {
        let mut json_ptr: *mut c_char = ptr::null_mut();
        let mut json_len: c_int = 0;
        let mut err_buf = [0i8; 512];
        let (has_parent, parent_level, parent_blkid) = match parent {
            Some((lvl, bid)) => (1u8, lvl, bid),
            None => (0u8, 0u8, 0u64),
        };

        let rc = unsafe {
            vz_objset_get_blocks_json(
                self.ptr,
                objset_id,
                obj_id,
                has_parent,
                parent_level,
                parent_blkid,
                offset,
                limit,
                u8::from(include_holes),
                &mut json_ptr,
                &mut json_len,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            if !json_ptr.is_null() {
                unsafe { vz_free_str(json_ptr) };
            }
            return Err(map_errno(
                rc,
                &format!("objset {objset_id} object {obj_id} blocks"),
                &err_buf,
                false,
            ));
        }

        let json_str = take_c_string(json_ptr, json_len);
        Ok(serde_json::from_str(&json_str)?)
    }

    pub fn read_object_block(
        &self,
        params: &ReadObjectBlockParams,
    ) -> Result<BlockReadResponse, ZpoolError> {
        let mut json_ptr: *mut c_char = ptr::null_mut();
        let mut json_len: c_int = 0;
        let mut err_buf = [0i8; 512];

        let rc = unsafe {
            vz_block_read_object_json(
                self.ptr,
                params.objset_id,
                params.obj_id,
                u8::from(params.is_spill),
                params.level,
                params.blkid,
                u8::from(params.parse_indirect),
                params.view_offset,
                params.view_len,
                &mut json_ptr,
                &mut json_len,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            if !json_ptr.is_null() {
                unsafe { vz_free_str(json_ptr) };
            }
            return Err(map_errno(
                rc,
                &format!(
                    "objset {} object {} L{} blkid {}",
                    params.objset_id, params.obj_id, params.level, params.blkid
                ),
                &err_buf,
                false,
            ));
        }

        let json_str = take_c_string(json_ptr, json_len);
        Ok(serde_json::from_str(&json_str)?)
    }

    pub fn read_dva_block(
        &self,
        params: &ReadDvaBlockParams,
    ) -> Result<BlockReadResponse, ZpoolError> {
        let c_vdev = opt_cstring(params.vdev_spec.as_deref())?;
        let mut raw_opts = vz_block_read_dva_opts_t {
            vdev_id: params.vdev_id,
            offset: params.offset,
            psize: params.psize,
            lsize: params.lsize,
            decompress: u8::from(params.decompress),
            verify_checksum: u8::from(params.verify_checksum),
            parse_indirect: u8::from(params.parse_indirect),
            has_compress_id: u8::from(params.compress_id.is_some()),
            compress_id: params.compress_id.unwrap_or(0),
            has_checksum_id: u8::from(params.checksum_id.is_some()),
            checksum_id: params.checksum_id.unwrap_or(0),
            has_expected_cksum: u8::from(params.expected_cksum.is_some()),
            byteorder: u8::from(params.byteorder_le),
            is_gang: u8::from(params.is_gang),
            expected_cksum: params.expected_cksum.unwrap_or([0; 4]),
            view_offset: params.view_offset,
            view_len: params.view_len,
            ..Default::default()
        };

        let mut json_ptr: *mut c_char = ptr::null_mut();
        let mut json_len: c_int = 0;
        let mut err_buf = [0i8; 512];

        let rc = unsafe {
            vz_block_read_dva_json(
                self.ptr,
                c_vdev.as_ref().map_or(ptr::null(), |s| s.as_ptr()),
                &raw_opts as *const vz_block_read_dva_opts_t,
                &mut json_ptr,
                &mut json_len,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };
        let _ = &mut raw_opts;

        if rc != 0 {
            if !json_ptr.is_null() {
                unsafe { vz_free_str(json_ptr) };
            }
            return Err(map_errno(
                rc,
                &format!(
                    "dva {}:0x{:x}:0x{:x}",
                    params.vdev_id, params.offset, params.psize
                ),
                &err_buf,
                false,
            ));
        }

        let json_str = take_c_string(json_ptr, json_len);
        Ok(serde_json::from_str(&json_str)?)
    }

    pub fn vdev_metaslabs(&self, vdev_id: u64) -> Result<VdevMetaslabsResponse, ZpoolError> {
        let mut json_ptr: *mut c_char = ptr::null_mut();
        let mut json_len: c_int = 0;
        let mut err_buf = [0i8; 512];

        let rc = unsafe {
            vz_spa_get_vdev_metaslabs_json(
                self.ptr,
                vdev_id,
                &mut json_ptr,
                &mut json_len,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            if !json_ptr.is_null() {
                unsafe { vz_free_str(json_ptr) };
            }
            return Err(map_errno(rc, &format!("vdev {vdev_id}"), &err_buf, false));
        }

        let json_str = take_c_string(json_ptr, json_len);
        Ok(serde_json::from_str(&json_str)?)
    }

    pub fn metaslab_spacemap(
        &self,
        vdev_id: u64,
        ms_id: u64,
        params: &SpacemapQueryParams,
    ) -> Result<MetaslabSpacemapResponse, ZpoolError> {
        let raw_query = build_spacemap_query(params)?;
        let mut json_ptr: *mut c_char = ptr::null_mut();
        let mut json_len: c_int = 0;
        let mut err_buf = [0i8; 512];

        let rc = unsafe {
            vz_spa_get_metaslab_spacemap_json(
                self.ptr,
                vdev_id,
                ms_id,
                &raw_query as *const vz_spacemap_query_t,
                &mut json_ptr,
                &mut json_len,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            if !json_ptr.is_null() {
                unsafe { vz_free_str(json_ptr) };
            }
            return Err(map_errno(
                rc,
                &format!("vdev {vdev_id} metaslab {ms_id}"),
                &err_buf,
                false,
            ));
        }

        let json_str = take_c_string(json_ptr, json_len);
        Ok(serde_json::from_str(&json_str)?)
    }

    pub fn log_spacemaps(&self) -> Result<PoolLogSpacemapsResponse, ZpoolError> {
        let mut json_ptr: *mut c_char = ptr::null_mut();
        let mut json_len: c_int = 0;
        let mut err_buf = [0i8; 512];

        let rc = unsafe {
            vz_spa_get_log_spacemaps_json(
                self.ptr,
                &mut json_ptr,
                &mut json_len,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            if !json_ptr.is_null() {
                unsafe { vz_free_str(json_ptr) };
            }
            return Err(map_errno(rc, "log_spacemaps", &err_buf, false));
        }

        let json_str = take_c_string(json_ptr, json_len);
        Ok(serde_json::from_str(&json_str)?)
    }

    pub fn log_spacemap_entries(
        &self,
        sm_obj: u64,
        params: &SpacemapQueryParams,
    ) -> Result<LogSpacemapEntriesResponse, ZpoolError> {
        let raw_query = build_spacemap_query(params)?;
        let mut json_ptr: *mut c_char = ptr::null_mut();
        let mut json_len: c_int = 0;
        let mut err_buf = [0i8; 512];

        let rc = unsafe {
            vz_spa_get_log_spacemap_entries_json(
                self.ptr,
                sm_obj,
                &raw_query as *const vz_spacemap_query_t,
                &mut json_ptr,
                &mut json_len,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            if !json_ptr.is_null() {
                unsafe { vz_free_str(json_ptr) };
            }
            return Err(map_errno(
                rc,
                &format!("log spacemap {sm_obj}"),
                &err_buf,
                false,
            ));
        }

        let json_str = take_c_string(json_ptr, json_len);
        Ok(serde_json::from_str(&json_str)?)
    }
}

fn build_spacemap_query(params: &SpacemapQueryParams) -> Result<vz_spacemap_query_t, ZpoolError> {
    let op_filter = match params
        .op
        .as_deref()
        .map(str::trim)
        .filter(|s| !s.is_empty())
    {
        None => 0u8,
        Some(s) if s.eq_ignore_ascii_case("all") => 0u8,
        Some(s) if s.eq_ignore_ascii_case("alloc") || s.eq_ignore_ascii_case("a") => 1u8,
        Some(s) if s.eq_ignore_ascii_case("free") || s.eq_ignore_ascii_case("f") => 2u8,
        Some(other) => {
            return Err(ZpoolError::InvalidInput(format!(
                "invalid space map op filter '{other}' (expected 'alloc', 'free', or 'all')"
            )));
        }
    };

    Ok(vz_spacemap_query_t {
        offset: params.offset,
        limit: params.limit,
        has_txg: u8::from(params.txg.is_some()),
        has_min_txg: u8::from(params.min_txg.is_some()),
        has_max_txg: u8::from(params.max_txg.is_some()),
        op_filter,
        load_range_tree: u8::from(params.load_range_tree),
        has_vdev_filter: u8::from(params.vdev_filter.is_some()),
        has_ms_filter: u8::from(params.ms_filter.is_some()),
        only_valid: u8::from(params.only_valid),
        txg: params.txg.unwrap_or(0),
        min_txg: params.min_txg.unwrap_or(0),
        max_txg: params.max_txg.unwrap_or(0),
        vdev_filter: params.vdev_filter.unwrap_or(0),
        ms_filter: params.ms_filter.unwrap_or(0),
    })
}

impl Drop for SpaHandle {
    fn drop(&mut self) {
        if !self.ptr.is_null() {
            unsafe {
                vz_spa_close(self.ptr);
            }
            self.ptr = ptr::null_mut();
        }
    }
}

pub(crate) fn discover_pools_raw(
    search_dir: Option<&str>,
    cachefile: Option<&str>,
) -> Result<Value, ZpoolError> {
    let c_search = opt_cstring(search_dir)?;
    let c_cache = opt_cstring(cachefile)?;
    let mut json_ptr: *mut c_char = ptr::null_mut();
    let mut json_len: c_int = 0;
    let mut err_buf = [0i8; 512];

    let rc = unsafe {
        vz_discover_pools_json(
            c_search.as_ref().map_or(ptr::null(), |s| s.as_ptr()),
            c_cache.as_ref().map_or(ptr::null(), |s| s.as_ptr()),
            &mut json_ptr,
            &mut json_len,
            err_buf.as_mut_ptr(),
            err_buf.len(),
        )
    };

    if rc != 0 {
        if !json_ptr.is_null() {
            unsafe { vz_free_str(json_ptr) };
        }
        return Err(map_errno(rc, "discover", &err_buf, false));
    }

    let json_str = take_c_string(json_ptr, json_len);
    Ok(serde_json::from_str(&json_str)?)
}

pub(crate) fn read_labels_raw(path: &str) -> Result<LabelInspection, ZpoolError> {
    let c_path = to_cstring(path)?;
    let mut json_ptr: *mut c_char = ptr::null_mut();
    let mut json_len: c_int = 0;
    let mut err_buf = [0i8; 512];

    let rc = unsafe {
        vz_read_labels_json(
            c_path.as_ptr(),
            &mut json_ptr,
            &mut json_len,
            err_buf.as_mut_ptr(),
            err_buf.len(),
        )
    };

    if rc != 0 {
        if !json_ptr.is_null() {
            unsafe { vz_free_str(json_ptr) };
        }
        return Err(map_errno(rc, path, &err_buf, false));
    }

    let json_str = take_c_string(json_ptr, json_len);
    Ok(serde_json::from_str(&json_str)?)
}

fn to_cstring(s: &str) -> Result<CString, ZpoolError> {
    CString::new(s).map_err(|_| ZpoolError::InvalidInput(format!("interior NUL byte in '{s}'")))
}

fn opt_cstring(opt: Option<&str>) -> Result<Option<CString>, ZpoolError> {
    match opt {
        Some(s) if !s.is_empty() => Ok(Some(to_cstring(s)?)),
        _ => Ok(None),
    }
}

fn c_buf_to_string(buf: &[c_char]) -> String {
    unsafe { CStr::from_ptr(buf.as_ptr()) }
        .to_string_lossy()
        .into_owned()
}

fn take_c_string(ptr: *mut c_char, len: c_int) -> String {
    assert!(len >= 0);
    if ptr.is_null() {
        return String::new();
    }
    let s = if len > 0 {
        let bytes = unsafe { std::slice::from_raw_parts(ptr.cast::<u8>(), len as usize) };
        String::from_utf8_lossy(bytes).into_owned()
    } else {
        String::new()
    };
    unsafe { vz_free_str(ptr) };
    s
}

fn map_errno(code: i32, target: &str, err_buf: &[c_char], is_pool: bool) -> ZpoolError {
    let message = c_buf_to_string(err_buf);
    match code {
        libc_errno::ENOENT if is_pool => ZpoolError::PoolNotFound {
            pool: target.to_string(),
            message,
        },
        libc_errno::ENOENT | libc_errno::ESRCH | libc_errno::ENOTDIR => ZpoolError::NotFound {
            target: target.to_string(),
            message,
        },
        libc_errno::EINVAL => ZpoolError::InvalidInput(if message.is_empty() {
            format!("invalid argument for '{target}'")
        } else {
            message
        }),
        libc_errno::EACCES | libc_errno::EPERM => ZpoolError::PermissionDenied {
            target: target.to_string(),
            message,
        },
        _ => ZpoolError::Zpool { code, message },
    }
}

fn convert_blkptr(bp: &vz_blkptr_t) -> BlkptrInfo {
    let ndvas = (bp.ndvas as usize).min(3);
    let mut dvas = Vec::with_capacity(ndvas);
    for dva in &bp.dvas[..ndvas] {
        dvas.push(DvaInfo {
            vdev: dva.vdev.to_string(),
            offset: dva.offset.to_string(),
            offset_hex: format!("0x{:x}", dva.offset),
            asize: dva.asize.to_string(),
            asize_hex: format!("0x{:x}", dva.asize),
            grid: dva.grid.to_string(),
            gang: dva.gang != 0,
        });
    }

    BlkptrInfo {
        is_hole: bp.is_hole != 0,
        is_embedded: bp.is_embedded != 0,
        is_gang: bp.is_gang != 0,
        is_encrypted: bp.is_encrypted != 0,
        is_dedup: bp.is_dedup != 0,
        byteorder: if bp.byteorder != 0 {
            "LE".to_string()
        } else {
            "BE".to_string()
        },
        level: bp.level,
        type_id: bp.type_id,
        type_name: c_buf_to_string(&bp.type_name),
        compress_id: bp.compress_id,
        compress_name: c_buf_to_string(&bp.compress_name),
        checksum_id: bp.checksum_id,
        checksum_name: c_buf_to_string(&bp.checksum_name),
        lsize: bp.lsize.to_string(),
        psize: bp.psize.to_string(),
        asize: bp.asize.to_string(),
        logical_birth: bp.logical_birth.to_string(),
        physical_birth: bp.physical_birth.to_string(),
        fill: bp.fill.to_string(),
        checksum: format!(
            "{:016x}:{:016x}:{:016x}:{:016x}",
            bp.cksum[0], bp.cksum[1], bp.cksum[2], bp.cksum[3]
        ),
        dvas,
        formatted: c_buf_to_string(&bp.formatted),
    }
}

fn convert_uberblock(ub: &vz_uberblock_t) -> UberblockInfo {
    UberblockInfo {
        slot: ub.slot,
        valid: ub.valid != 0,
        checksum_valid: ub.checksum_valid != 0,
        magic: format!("0x{:016x}", ub.magic),
        version: ub.version.to_string(),
        txg: ub.txg.to_string(),
        guid_sum: ub.guid_sum.to_string(),
        timestamp: ub.timestamp.to_string(),
        software_version: ub.software_version.to_string(),
        mmp_magic: format!("0x{:016x}", ub.mmp_magic),
        mmp_delay: ub.mmp_delay.to_string(),
        mmp_config: ub.mmp_config.to_string(),
        checkpoint_txg: ub.checkpoint_txg.to_string(),
        raidz_reflow_state: ub.raidz_reflow_state.to_string(),
        raidz_reflow_offset: ub.raidz_reflow_offset.to_string(),
        rootbp: convert_blkptr(&ub.rootbp),
    }
}
