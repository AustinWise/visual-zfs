#![allow(non_camel_case_types)]

use std::ffi::{c_char, c_int};

pub const VZ_MAX_POOL_NAME: usize = 256;

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct vz_pool_info_t {
    pub name: [c_char; VZ_MAX_POOL_NAME],
    pub guid: u64,
    pub version: u64,
    pub state: u64,
    pub ub_txg: u64,
    pub ub_timestamp: u64,
    pub ub_version: u64,
    pub ub_guid_sum: u64,
    pub root_vdev_children: u64,
    pub min_ashift: u64,
    pub max_ashift: u64,
}

impl Default for vz_pool_info_t {
    fn default() -> Self {
        Self {
            name: [0; VZ_MAX_POOL_NAME],
            guid: 0,
            version: 0,
            state: 0,
            ub_txg: 0,
            ub_timestamp: 0,
            ub_version: 0,
            ub_guid_sum: 0,
            root_vdev_children: 0,
            min_ashift: 0,
            max_ashift: 0,
        }
    }
}

extern "C" {
    pub fn vz_init(arc_max_bytes: u64) -> c_int;
    pub fn vz_fini();
    pub fn vz_get_pool_info(
        pool_name: *const c_char,
        search_dir: *const c_char,
        out: *mut vz_pool_info_t,
        err_buf: *mut c_char,
        err_buf_len: usize,
    ) -> c_int;
}
