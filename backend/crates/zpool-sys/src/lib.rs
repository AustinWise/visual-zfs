#![allow(non_camel_case_types)]

use std::ffi::{c_char, c_int};

pub const VZ_MAX_POOL_NAME: usize = 256;
pub const VZ_MAX_TYPE_NAME: usize = 64;
pub const VZ_MAX_ALGO_NAME: usize = 32;
pub const VZ_MAX_BP_STR: usize = 512;

#[repr(C)]
pub struct vz_spa_t {
    _private: [u8; 0],
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct vz_dva_t {
    pub vdev: u64,
    pub offset: u64,
    pub asize: u64,
    pub grid: u64,
    pub gang: u8,
    pub _pad: [u8; 7],
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct vz_blkptr_t {
    pub is_hole: u8,
    pub is_embedded: u8,
    pub is_gang: u8,
    pub is_encrypted: u8,
    pub is_dedup: u8,
    pub byteorder: u8,
    pub level: u8,
    pub type_id: u8,
    pub compress_id: u8,
    pub checksum_id: u8,
    pub ndvas: u8,
    pub _pad: [u8; 5],
    pub lsize: u64,
    pub psize: u64,
    pub asize: u64,
    pub logical_birth: u64,
    pub physical_birth: u64,
    pub fill: u64,
    pub cksum: [u64; 4],
    pub dvas: [vz_dva_t; 3],
    pub type_name: [c_char; VZ_MAX_TYPE_NAME],
    pub compress_name: [c_char; VZ_MAX_ALGO_NAME],
    pub checksum_name: [c_char; VZ_MAX_ALGO_NAME],
    pub formatted: [c_char; VZ_MAX_BP_STR],
}

impl Default for vz_blkptr_t {
    fn default() -> Self {
        // SAFETY: all fields are zero-initializable primitives/arrays.
        unsafe { std::mem::zeroed() }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct vz_uberblock_t {
    pub slot: u32,
    pub valid: u8,
    pub checksum_valid: u8,
    pub _pad: [u8; 2],
    pub magic: u64,
    pub version: u64,
    pub txg: u64,
    pub guid_sum: u64,
    pub timestamp: u64,
    pub software_version: u64,
    pub mmp_magic: u64,
    pub mmp_delay: u64,
    pub mmp_config: u64,
    pub checkpoint_txg: u64,
    pub raidz_reflow_state: u64,
    pub raidz_reflow_offset: u64,
    pub rootbp: vz_blkptr_t,
}

impl Default for vz_uberblock_t {
    fn default() -> Self {
        unsafe { std::mem::zeroed() }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct vz_pool_info_t {
    pub name: [c_char; VZ_MAX_POOL_NAME],
    pub guid: u64,
    pub version: u64,
    pub state: u64,
    pub root_vdev_children: u64,
    pub min_ashift: u64,
    pub max_ashift: u64,
    pub config_txg: u64,
    pub uberblock: vz_uberblock_t,
}

impl Default for vz_pool_info_t {
    fn default() -> Self {
        unsafe { std::mem::zeroed() }
    }
}

extern "C" {
    pub fn vz_init(arc_max_bytes: u64) -> c_int;
    pub fn vz_fini();
    pub fn vz_free_str(str: *mut c_char);

    pub fn vz_discover_pools_json(
        search_dir: *const c_char,
        cachefile: *const c_char,
        out_json: *mut *mut c_char,
        err_buf: *mut c_char,
        err_buf_len: usize,
    ) -> c_int;

    pub fn vz_spa_open(
        pool_name: *const c_char,
        search_dir: *const c_char,
        cachefile: *const c_char,
        out_spa: *mut *mut vz_spa_t,
        err_buf: *mut c_char,
        err_buf_len: usize,
    ) -> c_int;

    pub fn vz_spa_close(spa: *mut vz_spa_t);

    pub fn vz_spa_get_summary(
        spa: *mut vz_spa_t,
        out: *mut vz_pool_info_t,
        out_config_json: *mut *mut c_char,
        err_buf: *mut c_char,
        err_buf_len: usize,
    ) -> c_int;

    pub fn vz_spa_get_vdev_tree_json(
        spa: *mut vz_spa_t,
        out_json: *mut *mut c_char,
        err_buf: *mut c_char,
        err_buf_len: usize,
    ) -> c_int;

    pub fn vz_read_labels_json(
        path: *const c_char,
        out_json: *mut *mut c_char,
        err_buf: *mut c_char,
        err_buf_len: usize,
    ) -> c_int;
}
