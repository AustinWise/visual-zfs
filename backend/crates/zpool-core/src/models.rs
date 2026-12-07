use schemars::JsonSchema;
use serde::{Deserialize, Serialize};

use crate::nvlist::{NvList, any_json_schema};

/// Decoded Data Virtual Address (DVA) inside a `blkptr_t`.
#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema, PartialEq, Eq)]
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
#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema, PartialEq, Eq)]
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
#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema, PartialEq, Eq)]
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

/// Pool summary returned by `GET /api/v1/pools/{pool}/summary`.
#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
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
    #[schemars(schema_with = "any_json_schema")]
    pub config: Option<NvList>,
}

/// A ZFS pool loaded at startup, returned by `GET /api/v1/pools`.
#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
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
    #[schemars(schema_with = "any_json_schema")]
    pub config: Option<NvList>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct PoolListResponse {
    pub pools: Vec<DiscoveredPool>,
    pub image_dirs: Vec<String>,
    pub allow_host_devices: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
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

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct VdevTreeResponse {
    pub pool: String,
    pub guid: String,
    pub root: Option<VdevNode>,
    pub spares: Vec<VdevNode>,
    pub l2cache: Vec<VdevNode>,
    #[schemars(schema_with = "any_json_schema")]
    pub config: Option<NvList>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct VdevLabelInfo {
    pub index: u32,
    pub offset: String,
    pub offset_hex: String,
    pub readable: bool,
    pub nvlist_checksum_valid: bool,
    #[schemars(schema_with = "any_json_schema")]
    pub nvlist: Option<NvList>,
    pub uberblocks: Vec<UberblockInfo>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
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
#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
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

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct UsedBreakdown {
    pub head: String,
    pub snap: String,
    pub child: String,
    pub child_rsrv: String,
    pub refrsrv: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct CloneRef {
    pub id: String,
    pub name: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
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

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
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

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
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

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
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

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct PoolDatasetsResponse {
    pub pool: String,
    pub guid: String,
    pub mos: MosSummary,
    pub root_dir: Option<DslDirNode>,
    pub features: Vec<PoolFeatureInfo>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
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

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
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

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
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

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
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

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema, PartialEq, Eq)]
pub struct SaTimestamp {
    pub sec: String,
    pub nsec: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema, PartialEq, Eq)]
pub struct SaXattrEntry {
    pub name: String,
    pub size: usize,
    pub is_printable: bool,
    pub string_value: Option<String>,
    pub hex_value: String,
    pub truncated: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema, PartialEq, Eq)]
pub struct SaAttrEntry {
    pub attr_num: u16,
    pub name: String,
    pub location: String,
    pub offset: u32,
    pub length: u16,
    pub is_variable: bool,
    pub byteswap: String,
    pub value_summary: String,
    pub raw_hex: String,
    pub raw_truncated: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct SaBonus {
    pub magic: String,
    pub layout_num: String,
    pub hdr_size: u32,
    pub sa_master_obj: String,
    pub sa_registry_obj: String,
    pub sa_layouts_obj: String,
    pub has_spill_sa: bool,
    pub spill_magic: Option<String>,
    pub spill_layout_num: Option<String>,
    pub spill_hdr_size: Option<u32>,
    pub spill_size: Option<String>,
    pub path: Option<String>,
    pub on_delete_queue: bool,
    pub mode: Option<String>,
    pub mode_octal: Option<String>,
    pub mode_string: Option<String>,
    pub file_type: Option<String>,
    pub size: Option<String>,
    pub uid: Option<String>,
    pub uid_fuid: Option<String>,
    pub gid: Option<String>,
    pub gid_fuid: Option<String>,
    pub parent: Option<String>,
    pub links: Option<String>,
    pub r#gen: Option<String>,
    pub atime: Option<SaTimestamp>,
    pub mtime: Option<SaTimestamp>,
    pub ctime: Option<SaTimestamp>,
    pub crtime: Option<SaTimestamp>,
    pub pflags: Option<String>,
    pub pflags_hex: Option<String>,
    pub pflag_names: Vec<String>,
    pub projid: Option<String>,
    pub xattr: Option<String>,
    pub rdev: Option<String>,
    pub rdev_hex: Option<String>,
    pub dacl_count: Option<String>,
    pub symlink_target: Option<String>,
    pub scanstamp_hex: Option<String>,
    pub sa_xattr_bytes: usize,
    pub sa_xattrs: Vec<SaXattrEntry>,
    pub attributes: Vec<SaAttrEntry>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct ZapStats {
    pub is_microzap: bool,
    pub block_size: String,
    pub num_entries: String,
    pub num_leafs: String,
    pub num_blocks: String,
    pub ptrtbl_len: String,
    pub ptrtbl_zt_blk: String,
    pub ptrtbl_zt_numblks: String,
    pub ptrtbl_zt_shift: String,
    pub block_type: String,
    pub magic: String,
    pub salt: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct ZapEntry {
    pub key: String,
    pub is_uint64_key: bool,
    pub integer_length: u8,
    pub num_integers: String,
    pub display_kind: String,
    pub string_value: Option<String>,
    pub hex_value: Option<String>,
    pub values: Vec<String>,
    pub values_truncated: bool,
    pub link_objset_id: Option<String>,
    pub link_obj_id: Option<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct ZplDirEntry {
    pub name: String,
    pub object_id: String,
    pub dirent_type_id: u8,
    pub dirent_type: String,
    pub raw_hex: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct SaAttrRegEntry {
    pub name: String,
    pub raw_hex: String,
    pub attr_num: u32,
    pub length: u32,
    pub byteswap: u32,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct SaAttrLayoutEntry {
    pub layout_id: String,
    pub attrs: Vec<u16>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum ObjectPayload {
    Zap {
        stats: Option<ZapStats>,
        entries: Vec<ZapEntry>,
        total_entries: String,
        truncated: bool,
    },
    ZplDir {
        stats: Option<ZapStats>,
        entries: Vec<ZplDirEntry>,
        total_entries: String,
        truncated: bool,
    },
    SaAttrReg {
        stats: Option<ZapStats>,
        entries: Vec<SaAttrRegEntry>,
        total_entries: String,
        truncated: bool,
    },
    SaAttrLayouts {
        stats: Option<ZapStats>,
        entries: Vec<SaAttrLayoutEntry>,
        total_entries: String,
        truncated: bool,
    },
    PackedNvlist {
        packed_size: String,
        error: Option<String>,
        value: Option<NvList>,
    },
    Bpobj {
        has_header: bool,
        total_blkptrs: String,
        bytes: String,
        comp: String,
        uncomp: String,
        subobjs_obj: String,
        num_subobjs: String,
        num_freed: String,
        truncated: bool,
        blkptrs: Vec<BlkptrInfo>,
    },
    BpobjSubobjs {
        total_count: String,
        truncated: bool,
        values: Vec<String>,
        values_hex: Vec<String>,
    },
    ObjectArray {
        total_count: String,
        truncated: bool,
        values: Vec<String>,
        values_hex: Vec<String>,
    },
    Uint64Array {
        total_count: String,
        truncated: bool,
        values: Vec<String>,
        values_hex: Vec<String>,
    },
    RawPreview {
        total_size: String,
        preview_len: usize,
        hex: String,
    },
    Encrypted,
    None,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct DnodeDetail {
    #[serde(flatten)]
    pub summary: DnodeSummary,
    pub blkptrs: Vec<BlkptrInfo>,
    pub spill_blkptr: Option<BlkptrInfo>,
    pub dsl_dir_bonus: Option<DslDirBonus>,
    pub dsl_dataset_bonus: Option<DslDatasetBonus>,
    pub sa_bonus: Option<SaBonus>,
    pub bonus_hex: Option<String>,
    pub payload: ObjectPayload,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct BlockTreeParent {
    pub level: u8,
    pub blkid: String,
    pub logical_offset: String,
    pub logical_offset_hex: String,
    pub bp: BlkptrInfo,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct BlockTreeEntry {
    pub index: u32,
    pub level: u8,
    pub blkid: String,
    pub logical_offset: String,
    pub logical_offset_hex: String,
    pub has_children: bool,
    pub bp: BlkptrInfo,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct ObjectBlocksResponse {
    pub objset_id: String,
    pub object_id: String,
    pub nlevels: u8,
    pub indblkshift: u8,
    pub data_block_size: String,
    pub metadata_block_size: String,
    pub nblkptr: u8,
    pub max_blkid: String,
    pub epb: String,
    pub parent: Option<BlockTreeParent>,
    pub level: u8,
    pub total_slots: u32,
    pub non_empty_slots: u32,
    pub fill_sum: String,
    pub fill_mismatch: bool,
    pub entries: Vec<BlockTreeEntry>,
    pub spill_blkptr: Option<BlkptrInfo>,
    pub has_more: bool,
    pub next_offset: Option<u32>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct BlockVdevRef {
    pub id: String,
    #[serde(rename = "type")]
    pub vdev_type: String,
    pub path: Option<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct ComputedChecksum {
    pub algorithm: String,
    pub value: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct BlockChecksumStatus {
    pub algorithm: String,
    pub expected: Option<String>,
    pub computed: Option<String>,
    pub verified: Option<bool>,
    pub error: Option<String>,
    pub computed_all: Vec<ComputedChecksum>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct IndirectBlkptrEntry {
    pub index: usize,
    pub bp: BlkptrInfo,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct BlockReadResponse {
    pub source: String,
    pub spec: String,
    pub vdev_info: Option<BlockVdevRef>,
    pub blkptr: Option<BlkptrInfo>,
    pub is_hole: bool,
    pub is_embedded: bool,
    pub is_encrypted: bool,
    pub raw_size: String,
    pub decompressed_size: String,
    pub decompressed: bool,
    pub compress_used: String,
    pub decompress_error: Option<String>,
    pub checksum: BlockChecksumStatus,
    pub view_offset: String,
    pub view_len: u64,
    pub raw_hex: String,
    pub raw_hex_len: usize,
    pub decompressed_hex: Option<String>,
    pub decompressed_hex_len: usize,
    pub indirect_blkptrs: Vec<IndirectBlkptrEntry>,
}

/// Parameters for reading a block from an object's block tree.
#[derive(Debug, Clone)]
pub struct ReadObjectBlockParams {
    pub objset_id: u64,
    pub obj_id: u64,
    pub is_spill: bool,
    pub level: u8,
    pub blkid: u64,
    pub parse_indirect: bool,
    pub view_offset: u64,
    pub view_len: u64,
}

/// Parameters for reading an arbitrary block by DVA (`zdb -R` style) or blkptr fields.
#[derive(Debug, Clone)]
pub struct ReadDvaBlockParams {
    pub vdev_spec: Option<String>,
    pub vdev_id: u64,
    pub offset: u64,
    pub psize: u64,
    pub lsize: u64,
    pub decompress: bool,
    pub verify_checksum: bool,
    pub parse_indirect: bool,
    pub compress_id: Option<u8>,
    pub checksum_id: Option<u8>,
    pub expected_cksum: Option<[u64; 4]>,
    pub byteorder_le: bool,
    pub is_gang: bool,
    pub view_offset: u64,
    pub view_len: u64,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct ObjectListResponse {
    pub objset: ObjsetSummary,
    pub special_objects: Vec<DnodeSummary>,
    pub objects: Vec<DnodeSummary>,
    pub next_cursor: Option<String>,
    pub has_more: bool,
    pub scanned: u32,
    pub type_filter: Option<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct ObjectDetailResponse {
    pub objset: ObjsetSummary,
    pub object: DnodeDetail,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct PathStep {
    pub name: String,
    pub object_id: String,
    pub dirent_type: String,
    pub type_name: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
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

/// Parse a `u64` accepting either decimal (`"16384"`) or `0x`-prefixed hex (`"0x4000"`).
pub fn parse_u64_flexible(raw: &str, default_hex: bool) -> Result<u64, crate::error::ZpoolError> {
    let s = raw.trim();
    if let Some(hex) = s.strip_prefix("0x").or_else(|| s.strip_prefix("0X")) {
        u64::from_str_radix(hex, 16)
    } else if default_hex {
        u64::from_str_radix(s, 16)
    } else {
        s.parse::<u64>()
    }
    .map_err(|_| crate::error::ZpoolError::InvalidInput(format!("invalid integer '{raw}'")))
}

/// Parse a 256-bit ZFS checksum string `"xxxx:xxxx:xxxx:xxxx"` into 4 `u64` words.
pub fn parse_checksum_str(raw: &str) -> Result<[u64; 4], crate::error::ZpoolError> {
    let parts: Vec<&str> = raw.trim().split(':').collect();
    if parts.len() != 4 {
        return Err(crate::error::ZpoolError::InvalidInput(format!(
            "checksum must have 4 colon-separated hex words: '{raw}'"
        )));
    }
    let mut words = [0u64; 4];
    for (idx, part) in parts.iter().enumerate() {
        let clean = part
            .trim()
            .strip_prefix("0x")
            .or_else(|| part.trim().strip_prefix("0X"))
            .unwrap_or(part.trim());
        words[idx] = u64::from_str_radix(clean, 16).map_err(|_| {
            crate::error::ZpoolError::InvalidInput(format!("invalid checksum hex word '{part}'"))
        })?;
    }
    Ok(words)
}

/// Parse a `zdb -R` style block specifier:
/// `<vdev>:<hex_offset>:[<hex_lsize>/]<hex_psize>[:<flags>]`
/// where flags can include `d` (decompress), `c` (checksums), `i` (indirect).
pub fn parse_zdb_block_spec(spec: &str) -> Result<ReadDvaBlockParams, crate::error::ZpoolError> {
    let parts: Vec<&str> = spec.trim().split(':').collect();
    if parts.len() < 3 {
        return Err(crate::error::ZpoolError::InvalidInput(format!(
            "block specifier must be 'vdev:offset:[lsize/]psize[:flags]', got '{spec}'"
        )));
    }

    let vdev_str = parts[0].trim();
    if vdev_str.is_empty() {
        return Err(crate::error::ZpoolError::InvalidInput(
            "missing vdev in block specifier".to_string(),
        ));
    }
    let offset = parse_u64_flexible(parts[1], true)?;

    let size_part = parts[2].trim();
    let (lsize, psize) = if let Some((l_str, p_str)) = size_part.split_once('/') {
        (
            parse_u64_flexible(l_str, true)?,
            parse_u64_flexible(p_str, true)?,
        )
    } else {
        let sz = parse_u64_flexible(size_part, true)?;
        (sz, sz)
    };

    let flags = if parts.len() >= 4 {
        parts[3..].join("")
    } else {
        String::new()
    };

    let decompress = flags.contains('d') || lsize != psize;
    let verify_checksum = flags.contains('c');
    let parse_indirect = flags.contains('i');

    Ok(ReadDvaBlockParams {
        vdev_spec: Some(vdev_str.to_string()),
        vdev_id: vdev_str.parse::<u64>().unwrap_or(0),
        offset,
        psize,
        lsize,
        decompress,
        verify_checksum,
        parse_indirect,
        compress_id: None,
        checksum_id: None,
        expected_cksum: None,
        byteorder_le: cfg!(target_endian = "little"),
        is_gang: false,
        view_offset: 0,
        view_len: 0,
    })
}

// --- Phase 4: Allocation Internals (Metaslabs & Space Maps) ---

/// Single power-of-2 bucket in a ZFS space map or range tree histogram.
/// Represents free segments with size in `[2^shift, 2^(shift+1))` bytes.
#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema, PartialEq, Eq)]
pub struct HistogramBucket {
    pub shift: u8,
    pub min_bytes: String,
    pub max_bytes: String,
    pub count: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct MetaslabGroupInfo {
    pub class_name: String,
    pub aliquot: String,
    pub allocatable: bool,
    pub initialized: bool,
    pub no_free_space: bool,
    pub ms_ready: String,
    pub fragmentation: Option<u64>,
    pub histogram: Vec<HistogramBucket>,
    pub class_fragmentation: Option<u64>,
    pub class_alloc: String,
    pub class_space: String,
    pub class_histogram: Vec<HistogramBucket>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct MetaslabSummary {
    pub id: String,
    pub offset: String,
    pub offset_hex: String,
    pub size: String,
    pub allocated: String,
    pub free: String,
    pub utilization_pct: f64,
    pub free_pct: f64,
    pub fragmentation: Option<u64>,
    pub sm_object: String,
    pub sm_length: String,
    pub sm_length_hex: String,
    pub sm_alloc: String,
    pub sm_alloc_hex: String,
    pub sm_shift: u8,
    pub sm_blksz: u32,
    pub unflushed_txg: String,
    pub unflushed_allocs: String,
    pub unflushed_frees: String,
    pub on_disk_histogram: Vec<HistogramBucket>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct LogSpacemapSummary {
    pub sm_object: String,
    pub txg: String,
    pub nblocks: String,
    pub mscount: String,
    pub sm_length: String,
    pub sm_length_hex: String,
    pub sm_alloc: String,
    pub sm_alloc_hex: String,
    pub sm_blksz: u32,
    pub total_entries: String,
    pub valid_entries: String,
    pub obsolete_entries: String,
    pub alloc_entries: String,
    pub free_entries: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct VdevMetaslabsResponse {
    pub pool: String,
    pub vdev_id: String,
    pub vdev_type: String,
    pub vdev_guid: String,
    pub vdev_guid_hex: String,
    pub vdev_path: Option<String>,
    pub alloc_bias: String,
    pub is_concrete: bool,
    pub ashift: u64,
    pub asize: String,
    pub alloc: String,
    pub space: String,
    pub metaslab_array: String,
    pub metaslab_shift: u64,
    pub metaslab_count: String,
    pub ms_unflushed_phys_obj: String,
    pub histogram_feature_active: bool,
    pub log_spacemap_active: bool,
    pub metaslab_group: Option<MetaslabGroupInfo>,
    pub metaslabs: Vec<MetaslabSummary>,
    pub log_spacemaps: Vec<LogSpacemapSummary>,
    pub log_spacemap_total_entries: String,
    pub log_spacemap_valid_entries: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct MetaslabRangeTreeStats {
    pub segments: String,
    pub largest_allocatable: String,
    pub free_space: String,
    pub free_pct: f64,
    pub in_memory_histogram: Vec<HistogramBucket>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct SpaceMapEntry {
    pub index: String,
    pub op: String,
    pub offset: String,
    pub offset_hex: String,
    pub end_offset: String,
    pub end_offset_hex: String,
    pub length: String,
    pub length_hex: String,
    pub txg: String,
    pub sync_pass: String,
    pub vdev_id: Option<String>,
    pub metaslab_id: Option<String>,
    pub is_obsolete: Option<bool>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct MetaslabSpacemapResponse {
    pub pool: String,
    pub vdev_id: String,
    pub metaslab: MetaslabSummary,
    pub range_tree: Option<MetaslabRangeTreeStats>,
    pub offset: u32,
    pub limit: u32,
    pub total_entries: String,
    pub alloc_entries: String,
    pub free_entries: String,
    pub total_alloc_bytes: String,
    pub total_free_bytes: String,
    pub net_alloc_bytes: String,
    pub consistent_with_summary: bool,
    pub filtered_total: String,
    pub filtered_alloc_entries: String,
    pub filtered_free_entries: String,
    pub filtered_alloc_bytes: String,
    pub filtered_free_bytes: String,
    pub has_more: bool,
    pub next_offset: Option<u64>,
    pub min_txg: Option<String>,
    pub max_txg: Option<String>,
    pub valid_entries: Option<String>,
    pub obsolete_entries: Option<String>,
    pub txgs: Vec<String>,
    pub txgs_truncated: bool,
    pub entries: Vec<SpaceMapEntry>,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct PoolLogSpacemapsResponse {
    pub pool: String,
    pub feature_active: bool,
    pub log_spacemaps: Vec<LogSpacemapSummary>,
    pub total_entries: String,
    pub valid_entries: String,
    pub obsolete_entries: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, JsonSchema)]
pub struct LogSpacemapEntriesResponse {
    pub pool: String,
    pub sm_object: String,
    pub log_txg: String,
    pub nblocks: String,
    pub mscount: String,
    pub sm_length: String,
    pub sm_length_hex: String,
    pub sm_alloc: String,
    pub sm_alloc_hex: String,
    pub sm_blksz: u32,
    pub offset: u32,
    pub limit: u32,
    pub total_entries: String,
    pub alloc_entries: String,
    pub free_entries: String,
    pub total_alloc_bytes: String,
    pub total_free_bytes: String,
    pub net_alloc_bytes: String,
    pub consistent_with_summary: bool,
    pub filtered_total: String,
    pub filtered_alloc_entries: String,
    pub filtered_free_entries: String,
    pub filtered_alloc_bytes: String,
    pub filtered_free_bytes: String,
    pub has_more: bool,
    pub next_offset: Option<u64>,
    pub min_txg: Option<String>,
    pub max_txg: Option<String>,
    pub valid_entries: Option<String>,
    pub obsolete_entries: Option<String>,
    pub txgs: Vec<String>,
    pub txgs_truncated: bool,
    pub entries: Vec<SpaceMapEntry>,
}

/// Filter & pagination options for querying metaslab or log space map entries.
#[derive(Debug, Clone, Default)]
pub struct SpacemapQueryParams {
    pub offset: u32,
    pub limit: u32,
    pub op: Option<String>,
    pub txg: Option<u64>,
    pub min_txg: Option<u64>,
    pub max_txg: Option<u64>,
    pub load_range_tree: bool,
    pub vdev_filter: Option<u64>,
    pub ms_filter: Option<u64>,
    pub only_valid: bool,
}
