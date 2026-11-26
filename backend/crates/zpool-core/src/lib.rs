use std::ffi::{CStr, CString};
use std::sync::Mutex;

use serde::Serialize;
use thiserror::Error;
use zpool_sys::{vz_fini, vz_get_pool_info, vz_init, vz_pool_info_t};

/// Default ARC cap (256 MiB), matching OpenZFS `zdb`.
pub const DEFAULT_ARC_MAX_BYTES: u64 = 256 * 1024 * 1024;

#[derive(Debug, Error)]
pub enum ZpoolError {
    #[error("failed to initialize libzpool (errno {0})")]
    InitFailed(i32),

    #[error("invalid argument (contains interior NUL byte): {0}")]
    InvalidInput(String),

    #[error("pool '{pool}' not found: {message}")]
    PoolNotFound { pool: String, message: String },

    #[error("permission denied opening pool '{pool}': {message}")]
    PermissionDenied { pool: String, message: String },

    #[error("libzpool error (errno {code}): {message}")]
    Zpool { code: i32, message: String },
}

/// Basic pool metadata returned by the initial `/api/v1/pools/{pool}/summary` endpoint.
///
/// Per the Visual ZFS 64-bit integer convention, all `u64` identifiers, TXGs,
/// and timestamps are serialized as decimal strings so JavaScript/TypeScript
/// clients never lose precision above `Number.MAX_SAFE_INTEGER`.
#[derive(Debug, Clone, Serialize)]
pub struct PoolSummary {
    pub name: String,
    #[serde(serialize_with = "serialize_u64_as_string")]
    pub guid: u64,
    pub guid_hex: String,
    #[serde(serialize_with = "serialize_u64_as_string")]
    pub version: u64,
    pub state: u64,
    pub state_name: &'static str,
    pub uberblock: UberblockSummary,
    pub root_vdev_children: u64,
    pub min_ashift: u64,
    pub max_ashift: u64,
}

#[derive(Debug, Clone, Serialize)]
pub struct UberblockSummary {
    #[serde(serialize_with = "serialize_u64_as_string")]
    pub txg: u64,
    #[serde(serialize_with = "serialize_u64_as_string")]
    pub timestamp: u64,
    #[serde(serialize_with = "serialize_u64_as_string")]
    pub version: u64,
    #[serde(serialize_with = "serialize_u64_as_string")]
    pub guid_sum: u64,
}

fn serialize_u64_as_string<S>(value: &u64, serializer: S) -> Result<S::Ok, S::Error>
where
    S: serde::Serializer,
{
    serializer.serialize_str(&value.to_string())
}

fn pool_state_name(state: u64) -> &'static str {
    match state {
        0 => "ACTIVE",
        1 => "EXPORTED",
        2 => "DESTROYED",
        3 => "SPARE",
        4 => "L2CACHE",
        5 => "UNINITIALIZED",
        6 => "UNAVAIL",
        7 => "POTENTIALLY_ACTIVE",
        _ => "UNKNOWN",
    }
}

/// Manages the process-global `libzpool` lifecycle (`kernel_init` / `kernel_fini`)
/// and serializes pool operations safely.
pub struct LibzpoolRuntime {
    lock: Mutex<()>,
}

impl LibzpoolRuntime {
    /// Initialize `libzpool` in strictly read-only (`SPA_MODE_READ`) mode.
    pub fn init(arc_max_bytes: u64) -> Result<Self, ZpoolError> {
        let rc = unsafe { vz_init(arc_max_bytes) };
        if rc != 0 {
            return Err(ZpoolError::InitFailed(rc));
        }
        Ok(Self {
            lock: Mutex::new(()),
        })
    }

    /// Open a pool read-only and retrieve basic pool & active uberblock metadata.
    pub fn get_pool_info(
        &self,
        pool_name: &str,
        search_dir: Option<&str>,
    ) -> Result<PoolSummary, ZpoolError> {
        let c_pool = CString::new(pool_name)
            .map_err(|_| ZpoolError::InvalidInput(pool_name.to_string()))?;
        let c_search = match search_dir {
            Some(dir) if !dir.is_empty() => Some(
                CString::new(dir).map_err(|_| ZpoolError::InvalidInput(dir.to_string()))?,
            ),
            _ => None,
        };

        let _guard = self.lock.lock().expect("libzpool mutex poisoned");

        let mut raw = vz_pool_info_t::default();
        let mut err_buf = [0i8; 512];

        let rc = unsafe {
            vz_get_pool_info(
                c_pool.as_ptr(),
                c_search.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
                &mut raw,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            let message = unsafe { CStr::from_ptr(err_buf.as_ptr()) }
                .to_string_lossy()
                .into_owned();
            return Err(match rc {
                libc_errno::ENOENT => ZpoolError::PoolNotFound {
                    pool: pool_name.to_string(),
                    message,
                },
                libc_errno::EACCES | libc_errno::EPERM => ZpoolError::PermissionDenied {
                    pool: pool_name.to_string(),
                    message,
                },
                code => ZpoolError::Zpool { code, message },
            });
        }

        let name = unsafe { CStr::from_ptr(raw.name.as_ptr()) }
            .to_string_lossy()
            .into_owned();

        Ok(PoolSummary {
            name,
            guid: raw.guid,
            guid_hex: format!("0x{:016x}", raw.guid),
            version: raw.version,
            state: raw.state,
            state_name: pool_state_name(raw.state),
            uberblock: UberblockSummary {
                txg: raw.ub_txg,
                timestamp: raw.ub_timestamp,
                version: raw.ub_version,
                guid_sum: raw.ub_guid_sum,
            },
            root_vdev_children: raw.root_vdev_children,
            min_ashift: raw.min_ashift,
            max_ashift: raw.max_ashift,
        })
    }
}

impl Drop for LibzpoolRuntime {
    fn drop(&mut self) {
        let _guard = self.lock.lock();
        unsafe {
            vz_fini();
        }
    }
}

/// Minimal Linux errno constants used for mapping C shim error codes.
mod libc_errno {
    pub const EPERM: i32 = 1;
    pub const ENOENT: i32 = 2;
    pub const EACCES: i32 = 13;
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;

    #[test]
    fn loads_simple_pool_image() {
        let test_data_dir = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../../../test-data")
            .canonicalize()
            .expect("test-data directory should exist");
        assert!(
            test_data_dir.join("simple-pool.zfs").is_file(),
            "expected simple-pool.zfs in {}",
            test_data_dir.display()
        );

        let runtime =
            LibzpoolRuntime::init(DEFAULT_ARC_MAX_BYTES).expect("libzpool should initialize");
        let summary = runtime
            .get_pool_info("test-pool", Some(test_data_dir.to_str().unwrap()))
            .expect("should load test-pool from test-data/simple-pool.zfs");

        assert_eq!(summary.name, "test-pool");
        assert_eq!(summary.guid, 8_641_574_198_018_969_262);
        assert_eq!(summary.guid_hex, "0x77ed09f2b51a0eae");
        assert_eq!(summary.version, 5000);
        assert_eq!(summary.state, 0);
        assert_eq!(summary.state_name, "ACTIVE");
        assert_eq!(summary.root_vdev_children, 1);
        assert_eq!(summary.min_ashift, 9);
        assert_eq!(summary.max_ashift, 9);

        assert_eq!(summary.uberblock.txg, 201);
        assert_eq!(summary.uberblock.timestamp, 1_795_735_601);
        assert_eq!(summary.uberblock.version, 5000);
        assert_eq!(summary.uberblock.guid_sum, 16_108_559_729_969_385_394);
    }
}
