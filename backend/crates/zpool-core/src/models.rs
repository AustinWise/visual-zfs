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

/// Summary of the Meta Object Set (MOS, objset 0).
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct MosSummary {
    pub id: String,
    pub name: String,
    pub objset_type: String,
    pub creation_txg: String,
    pub used_bytes: String,
    pub compressed_bytes: String,
    pub uncompressed_bytes: String,
    pub used_objects: String,
    pub root_dir_obj: String,
    pub mos_dir_obj: String,
    pub free_dir_obj: String,
    pub leak_dir_obj: String,
    pub origin_snap_obj: String,
    pub rootbp: BlkptrInfo,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct UsedBreakdown {
    pub head: String,
    pub snap: String,
    pub child: String,
    pub child_rsrv: String,
    pub refrsrv: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct CloneRef {
    pub id: String,
    pub name: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct BookmarkInfo {
    pub name: String,
    pub full_name: String,
    pub guid: String,
    pub guid_hex: String,
    pub creation_txg: String,
    pub creation_time: String,
    pub redaction_obj: String,
    pub flags: String,
    pub referenced_bytes: String,
    pub compressed_bytes: String,
    pub uncompressed_bytes: String,
    pub ivset_guid: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct DatasetInfo {
    pub id: String,
    pub name: String,
    pub short_name: String,
    pub objset_type: String,
    pub has_objset: bool,
    pub is_snapshot: bool,
    pub inconsistent: bool,
    pub encrypted: bool,
    pub dir_obj: String,
    pub prev_snap_obj: String,
    pub prev_snap_txg: String,
    pub next_snap_obj: String,
    pub snapnames_zapobj: String,
    pub deadlist_obj: String,
    pub next_clones_obj: String,
    pub props_obj: String,
    pub userrefs_obj: String,
    pub bookmarks_obj: String,
    pub num_children: String,
    pub creation_time: String,
    pub creation_txg: String,
    pub referenced_bytes: String,
    pub compressed_bytes: String,
    pub uncompressed_bytes: String,
    pub unique_bytes: String,
    pub used_objects: String,
    pub fsid_guid: String,
    pub guid: String,
    pub guid_hex: String,
    pub flags: String,
    pub next_clones: Vec<CloneRef>,
    pub rootbp: BlkptrInfo,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct DslDirNode {
    pub id: String,
    pub name: String,
    pub full_name: String,
    pub is_internal: bool,
    pub parent_dir_obj: String,
    pub head_dataset_obj: String,
    pub origin_obj: String,
    pub origin_name: Option<String>,
    pub child_dir_zapobj: String,
    pub props_zapobj: String,
    pub deleg_zapobj: String,
    pub clones_obj: String,
    pub creation_time: String,
    pub used_bytes: String,
    pub compressed_bytes: String,
    pub uncompressed_bytes: String,
    pub quota: String,
    pub reserved: String,
    pub flags: String,
    pub used_breakdown: UsedBreakdown,
    pub clones: Vec<CloneRef>,
    pub head_dataset: Option<DatasetInfo>,
    pub snapshots: Vec<DatasetInfo>,
    pub bookmarks: Vec<BookmarkInfo>,
    pub children: Vec<DslDirNode>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct PoolFeatureInfo {
    pub name: String,
    pub guid: String,
    pub description: String,
    pub state: String,
    pub refcount: Option<String>,
    pub enabled_txg: Option<String>,
    pub readonly_compat: bool,
    pub mos: bool,
    pub per_dataset: bool,
    pub activate_on_enable: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct PoolDatasetsResponse {
    pub pool: String,
    pub guid: String,
    pub mos: MosSummary,
    pub root_dir: Option<DslDirNode>,
    pub features: Vec<PoolFeatureInfo>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ObjsetSummary {
    pub id: String,
    pub name: String,
    pub objset_type: String,
    pub is_mos: bool,
    pub is_snapshot: bool,
    pub inconsistent: bool,
    pub encrypted: bool,
    pub creation_txg: String,
    pub referenced_bytes: String,
    pub used_objects: String,
    pub dir_obj: Option<String>,
    pub root_znode_obj: Option<String>,
    pub mos_root_dir_obj: Option<String>,
    pub mos_dir_obj: Option<String>,
    pub free_dir_obj: Option<String>,
    pub origin_snap_obj: Option<String>,
    pub rootbp: BlkptrInfo,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct DnodeSummary {
    pub id: String,
    pub display_id: String,
    pub is_special: bool,
    pub type_id: u32,
    pub type_name: String,
    pub is_metadata: bool,
    pub is_encrypted: bool,
    pub bonus_type_id: u32,
    pub bonus_type_name: String,
    pub bonus_size: String,
    pub indirection: u8,
    pub indblkshift: u8,
    pub metadata_block_size: String,
    pub data_block_size: String,
    pub dnode_size: String,
    pub extra_slots: u8,
    pub dsize: String,
    pub used_bytes: String,
    pub lsize: String,
    pub fill_count: String,
    pub percent_full: f64,
    pub checksum_id: u8,
    pub checksum_name: String,
    pub effective_checksum_name: String,
    pub compress_id: u8,
    pub compress_name: String,
    pub effective_compress_name: String,
    pub nblkptr: u8,
    pub max_blkid: String,
    pub flags: u8,
    pub flag_names: Vec<String>,
    pub has_spill: bool,
    pub encrypted_bonus: bool,
    pub min_birth_txg: String,
    pub max_birth_txg: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct DslDirBonus {
    pub creation_time: String,
    pub head_dataset_obj: String,
    pub head_has_objset: bool,
    pub parent_dir_obj: String,
    pub origin_obj: String,
    pub child_dir_zapobj: String,
    pub used_bytes: String,
    pub compressed_bytes: String,
    pub uncompressed_bytes: String,
    pub quota: String,
    pub reserved: String,
    pub props_zapobj: String,
    pub deleg_zapobj: String,
    pub flags: String,
    pub clones_obj: String,
    pub used_breakdown: UsedBreakdown,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct DslDatasetBonus {
    pub has_objset: bool,
    pub dir_obj: String,
    pub prev_snap_obj: String,
    pub prev_snap_txg: String,
    pub next_snap_obj: String,
    pub snapnames_zapobj: String,
    pub num_children: String,
    pub userrefs_obj: String,
    pub creation_time: String,
    pub creation_txg: String,
    pub deadlist_obj: String,
    pub referenced_bytes: String,
    pub compressed_bytes: String,
    pub uncompressed_bytes: String,
    pub unique_bytes: String,
    pub fsid_guid: String,
    pub guid: String,
    pub guid_hex: String,
    pub flags: String,
    pub next_clones_obj: String,
    pub props_obj: String,
    pub bp: BlkptrInfo,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct DnodeDetail {
    #[serde(flatten)]
    pub summary: DnodeSummary,
    pub blkptrs: Vec<BlkptrInfo>,
    pub spill_blkptr: Option<BlkptrInfo>,
    pub dsl_dir_bonus: Option<DslDirBonus>,
    pub dsl_dataset_bonus: Option<DslDatasetBonus>,
    pub bonus_hex: Option<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ObjectListResponse {
    pub objset: ObjsetSummary,
    pub special_objects: Vec<DnodeSummary>,
    pub objects: Vec<DnodeSummary>,
    pub next_cursor: Option<String>,
    pub has_more: bool,
    pub scanned: u32,
    pub type_filter: Option<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ObjectDetailResponse {
    pub objset: ObjsetSummary,
    pub object: DnodeDetail,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct PathStep {
    pub name: String,
    pub object_id: String,
    pub dirent_type: String,
    pub type_name: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct PathResolveResponse {
    pub objset: ObjsetSummary,
    pub input_path: String,
    pub normalized_path: String,
    pub object_id: String,
    pub steps: Vec<PathStep>,
    pub object: DnodeDetail,
}

/// Parse an object ID string, supporting `"0"`, unsigned 64-bit integers,
/// and ZFS special signed IDs (`"-1"`, `"-2"`, `"-3"`).
pub fn parse_object_id(raw: &str) -> Result<u64, crate::error::ZpoolError> {
    let trimmed = raw.trim();
    match trimmed {
        "-1" => Ok(u64::MAX),
        "-2" => Ok(u64::MAX - 1),
        "-3" => Ok(u64::MAX - 2),
        _ => trimmed.parse::<u64>().map_err(|_| {
            crate::error::ZpoolError::InvalidInput(format!("invalid object ID '{raw}'"))
        }),
    }
}
