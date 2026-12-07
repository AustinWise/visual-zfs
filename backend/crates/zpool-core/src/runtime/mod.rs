mod alloc;
mod block;
mod dmu;
mod dsl;
mod pool;

use std::ffi::{CString, c_char};
use std::marker::PhantomData;
use std::ptr;

use zpool_sys::{
    vz_fini, vz_init, vz_objset_t, vz_spa_close, vz_spa_open, vz_spa_t, vz_zap_attr_t,
    vz_zap_cursor_close, vz_zap_cursor_next, vz_zap_cursor_open, vz_zap_cursor_t,
};

use crate::error::ZpoolError;
use crate::format::{c_buf_to_string, c_ptr_to_opt_string};

pub(crate) use pool::{discover_pools_raw, read_labels_raw};

/// Default ARC cap (256 MiB), matching OpenZFS `zdb`.
pub const DEFAULT_ARC_MAX_BYTES: u64 = 256 * 1024 * 1024;

/// Minimal Linux errno constants used for mapping C shim error codes.
pub(crate) mod libc_errno {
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
    pub(super) ptr: *mut vz_spa_t,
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
        let mut err_buf = [0 as c_char; 512];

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

/// Owned snapshot of a single ZAP attribute yielded by [`ZapCursor`].
pub(super) struct ZapAttrItem {
    pub name: Option<String>,
    pub uint64_key: u64,
    pub is_uint64_key: bool,
    pub integer_length: u8,
    pub num_integers: u64,
    pub first_integer: u64,
}

/// RAII wrapper around `vz_zap_cursor_t` tied to a live `vz_objset_t`.
pub(super) struct ZapCursor<'a> {
    ptr: *mut vz_zap_cursor_t,
    _marker: PhantomData<&'a vz_objset_t>,
}

impl<'a> ZapCursor<'a> {
    pub unsafe fn open(os: *const vz_objset_t, obj_id: u64) -> Option<Self> {
        let ptr = unsafe { vz_zap_cursor_open(os, obj_id) };
        if ptr.is_null() {
            None
        } else {
            Some(Self {
                ptr,
                _marker: PhantomData,
            })
        }
    }

    pub fn next_item(&mut self) -> Option<ZapAttrItem> {
        let mut raw = vz_zap_attr_t::default();
        let rc = unsafe { vz_zap_cursor_next(self.ptr, &mut raw) };
        if rc != 0 {
            return None;
        }
        let name = unsafe { c_ptr_to_opt_string(raw.name) };
        Some(ZapAttrItem {
            name,
            uint64_key: raw.uint64_key,
            is_uint64_key: raw.is_uint64_key != 0,
            integer_length: raw.integer_length,
            num_integers: raw.num_integers,
            first_integer: raw.first_integer,
        })
    }
}

impl Drop for ZapCursor<'_> {
    fn drop(&mut self) {
        if !self.ptr.is_null() {
            unsafe { vz_zap_cursor_close(self.ptr) };
            self.ptr = ptr::null_mut();
        }
    }
}

pub(super) fn to_cstring(s: &str) -> Result<CString, ZpoolError> {
    CString::new(s).map_err(|_| ZpoolError::InvalidInput(format!("interior NUL byte in '{s}'")))
}

pub(super) fn opt_cstring(opt: Option<&str>) -> Result<Option<CString>, ZpoolError> {
    match opt {
        Some(s) if !s.is_empty() => Ok(Some(to_cstring(s)?)),
        _ => Ok(None),
    }
}

pub(super) fn map_errno(code: i32, target: &str, err_buf: &[c_char], is_pool: bool) -> ZpoolError {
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
