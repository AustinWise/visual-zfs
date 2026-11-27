use serde::{Deserialize, Serialize};
use serde_json::Value;

/// Decoded Data Virtual Address (DVA) inside a `blkptr_t`.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct DvaInfo {
    pub vdev: String,
    pub offset: String,
    pub offset_hex: String,
    pub asize: String,
    pub asize_hex: String,
    pub grid: String,
    pub gang: bool,
}

/// Decoded ZFS `blkptr_t` structure.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct BlkptrInfo {
    pub is_hole: bool,
    pub is_embedded: bool,
    pub is_gang: bool,
    pub is_encrypted: bool,
    pub is_dedup: bool,
    pub byteorder: String,
    pub level: u8,
    pub type_id: u8,
    pub type_name: String,
    pub compress_id: u8,
    pub compress_name: String,
    pub checksum_id: u8,
    pub checksum_name: String,
    pub lsize: String,
    pub psize: String,
    pub asize: String,
    pub logical_birth: String,
    pub physical_birth: String,
    pub fill: String,
    pub checksum: String,
    pub dvas: Vec<DvaInfo>,
    pub formatted: String,
}

/// Decoded ZFS `uberblock_t` (either active SPA uberblock or a label ring slot).
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct UberblockInfo {
    pub slot: u32,
    pub valid: bool,
    pub checksum_valid: bool,
    pub magic: String,
    pub version: String,
    pub txg: String,
    pub guid_sum: String,
    pub timestamp: String,
    pub software_version: String,
    pub mmp_magic: String,
    pub mmp_delay: String,
    pub mmp_config: String,
    pub checkpoint_txg: String,
    pub raidz_reflow_state: String,
    pub raidz_reflow_offset: String,
    pub rootbp: BlkptrInfo,
}

/// Pool summary returned by `GET /api/v1/pools/{pool}/summary` and `POST /api/v1/pools/open`.
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct PoolSummary {
    pub name: String,
    pub guid: String,
    pub guid_hex: String,
    pub version: String,
    pub state: u64,
    pub state_name: String,
    pub config_txg: String,
    pub root_vdev_children: u64,
    pub min_ashift: u64,
    pub max_ashift: u64,
    pub uberblock: UberblockInfo,
    pub features_for_read: Vec<String>,
    pub config: Value,
}

/// A discovered pool entry returned by `GET /api/v1/pools`.
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct DiscoveredPool {
    pub name: String,
    pub guid: String,
    pub guid_hex: String,
    pub state: u64,
    pub state_name: String,
    pub version: Option<String>,
    pub txg: Option<String>,
    pub source: String,
    pub search_dir: Option<String>,
    pub cachefile: Option<String>,
    pub is_open: bool,
    pub config: Value,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct PoolListResponse {
    pub pools: Vec<DiscoveredPool>,
    pub image_dirs: Vec<String>,
    pub allow_host_devices: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct VdevNode {
    pub id: String,
    pub guid: String,
    pub guid_hex: String,
    #[serde(rename = "type")]
    pub vdev_type: String,
    pub role: String,
    pub is_leaf: bool,
    pub state: u64,
    pub state_name: String,
    pub path: Option<String>,
    pub devid: Option<String>,
    pub ashift: u64,
    pub asize: String,
    pub psize: String,
    pub alloc: String,
    pub space: String,
    pub create_txg: String,
    pub is_log: bool,
    pub is_spare: bool,
    pub is_l2cache: bool,
    pub is_hole: bool,
    pub alloc_bias: String,
    pub metaslab_array: String,
    pub metaslab_shift: u64,
    pub metaslab_count: String,
    pub root_zap: String,
    pub top_zap: String,
    pub leaf_zap: String,
    pub read_errors: String,
    pub write_errors: String,
    pub checksum_errors: String,
    pub children: Vec<VdevNode>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct VdevTreeResponse {
    pub pool: String,
    pub guid: String,
    pub root: Option<VdevNode>,
    pub spares: Vec<VdevNode>,
    pub l2cache: Vec<VdevNode>,
    pub config: Value,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct VdevLabelInfo {
    pub index: u32,
    pub offset: String,
    pub offset_hex: String,
    pub readable: bool,
    pub nvlist_checksum_valid: bool,
    pub nvlist: Value,
    pub uberblocks: Vec<UberblockInfo>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct LabelInspection {
    pub path: String,
    pub file_size: String,
    pub ashift: u64,
    pub uberblock_shift: u64,
    pub uberblock_size: String,
    pub uberblock_slots: u32,
    pub active_txg: String,
    pub labels: Vec<VdevLabelInfo>,
}

pub fn pool_state_name(state: u64) -> &'static str {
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
