export interface DvaInfo {
  vdev: string;
  offset: string;
  offset_hex: string;
  asize: string;
  asize_hex: string;
  grid: string;
  gang: boolean;
}

export interface BlkptrInfo {
  is_hole: boolean;
  is_embedded: boolean;
  is_gang: boolean;
  is_encrypted: boolean;
  is_dedup: boolean;
  byteorder: string;
  level: number;
  type_id: number;
  type_name: string;
  compress_id: number;
  compress_name: string;
  checksum_id: number;
  checksum_name: string;
  lsize: string;
  psize: string;
  asize: string;
  logical_birth: string;
  physical_birth: string;
  fill: string;
  checksum: string;
  dvas: DvaInfo[];
  formatted: string;
}

export interface UberblockInfo {
  slot: number;
  valid: boolean;
  checksum_valid: boolean;
  magic: string;
  version: string;
  txg: string;
  guid_sum: string;
  timestamp: string;
  software_version: string;
  mmp_magic: string;
  mmp_delay: string;
  mmp_config: string;
  checkpoint_txg: string;
  raidz_reflow_state: string;
  raidz_reflow_offset: string;
  rootbp: BlkptrInfo;
}

export interface PoolSummary {
  name: string;
  guid: string;
  guid_hex: string;
  version: string;
  state: number;
  state_name: string;
  config_txg: string;
  root_vdev_children: number;
  min_ashift: number;
  max_ashift: number;
  uberblock: UberblockInfo;
  features_for_read: string[];
  config: Record<string, unknown>;
}

export interface DiscoveredPool {
  name: string;
  guid: string;
  guid_hex: string;
  state: number;
  state_name: string;
  version: string | null;
  txg: string | null;
  source: string;
  search_dir: string | null;
  cachefile: string | null;
  is_open: boolean;
  config: Record<string, unknown>;
}

export interface PoolListResponse {
  pools: DiscoveredPool[];
  image_dirs: string[];
  allow_host_devices: boolean;
}

export interface VdevNode {
  id: string;
  guid: string;
  guid_hex: string;
  type: string;
  role: string;
  is_leaf: boolean;
  state: number;
  state_name: string;
  path: string | null;
  devid: string | null;
  ashift: number;
  asize: string;
  psize: string;
  alloc: string;
  space: string;
  create_txg: string;
  is_log: boolean;
  is_spare: boolean;
  is_l2cache: boolean;
  is_hole: boolean;
  alloc_bias: string;
  metaslab_array: string;
  metaslab_shift: number;
  metaslab_count: string;
  root_zap: string;
  top_zap: string;
  leaf_zap: string;
  read_errors: string;
  write_errors: string;
  checksum_errors: string;
  children: VdevNode[];
}

export interface VdevTreeResponse {
  pool: string;
  guid: string;
  root: VdevNode | null;
  spares: VdevNode[];
  l2cache: VdevNode[];
  config: Record<string, unknown>;
}

export interface VdevLabelInfo {
  index: number;
  offset: string;
  offset_hex: string;
  readable: boolean;
  nvlist_checksum_valid: boolean;
  nvlist: Record<string, unknown> | null;
  uberblocks: UberblockInfo[];
}

export interface LabelInspection {
  path: string;
  file_size: string;
  ashift: number;
  uberblock_shift: number;
  uberblock_size: string;
  uberblock_slots: number;
  active_txg: string;
  labels: VdevLabelInfo[];
}

export interface MosSummary {
  id: string;
  name: string;
  objset_type: string;
  creation_txg: string;
  used_bytes: string;
  compressed_bytes: string;
  uncompressed_bytes: string;
  used_objects: string;
  root_dir_obj: string;
  mos_dir_obj: string;
  free_dir_obj: string;
  leak_dir_obj: string;
  origin_snap_obj: string;
  rootbp: BlkptrInfo;
}

export interface UsedBreakdown {
  head: string;
  snap: string;
  child: string;
  child_rsrv: string;
  refrsrv: string;
}

export interface CloneRef {
  id: string;
  name: string;
}

export interface BookmarkInfo {
  name: string;
  full_name: string;
  guid: string;
  guid_hex: string;
  creation_txg: string;
  creation_time: string;
  redaction_obj: string;
  flags: string;
  referenced_bytes: string;
  compressed_bytes: string;
  uncompressed_bytes: string;
  ivset_guid: string;
}

export interface DatasetInfo {
  id: string;
  name: string;
  short_name: string;
  objset_type: string;
  has_objset: boolean;
  is_snapshot: boolean;
  inconsistent: boolean;
  encrypted: boolean;
  dir_obj: string;
  prev_snap_obj: string;
  prev_snap_txg: string;
  next_snap_obj: string;
  snapnames_zapobj: string;
  deadlist_obj: string;
  next_clones_obj: string;
  props_obj: string;
  userrefs_obj: string;
  bookmarks_obj: string;
  num_children: string;
  creation_time: string;
  creation_txg: string;
  referenced_bytes: string;
  compressed_bytes: string;
  uncompressed_bytes: string;
  unique_bytes: string;
  used_objects: string;
  fsid_guid: string;
  guid: string;
  guid_hex: string;
  flags: string;
  next_clones: CloneRef[];
  rootbp: BlkptrInfo;
}

export interface DslDirNode {
  id: string;
  name: string;
  full_name: string;
  is_internal: boolean;
  parent_dir_obj: string;
  head_dataset_obj: string;
  origin_obj: string;
  origin_name: string | null;
  child_dir_zapobj: string;
  props_zapobj: string;
  deleg_zapobj: string;
  clones_obj: string;
  creation_time: string;
  used_bytes: string;
  compressed_bytes: string;
  uncompressed_bytes: string;
  quota: string;
  reserved: string;
  flags: string;
  used_breakdown: UsedBreakdown;
  clones: CloneRef[];
  head_dataset: DatasetInfo | null;
  snapshots: DatasetInfo[];
  bookmarks: BookmarkInfo[];
  children: DslDirNode[];
}

export interface PoolFeatureInfo {
  name: string;
  guid: string;
  description: string;
  state: 'active' | 'enabled' | 'disabled' | string;
  refcount: string | null;
  enabled_txg: string | null;
  readonly_compat: boolean;
  mos: boolean;
  per_dataset: boolean;
  activate_on_enable: boolean;
}

export interface PoolDatasetsResponse {
  pool: string;
  guid: string;
  mos: MosSummary;
  root_dir: DslDirNode | null;
  features: PoolFeatureInfo[];
}

export interface ObjsetSummary {
  id: string;
  name: string;
  objset_type: string;
  is_mos: boolean;
  is_snapshot: boolean;
  inconsistent: boolean;
  encrypted: boolean;
  creation_txg: string;
  referenced_bytes: string;
  used_objects: string;
  dir_obj: string | null;
  root_znode_obj: string | null;
  mos_root_dir_obj: string | null;
  mos_dir_obj: string | null;
  free_dir_obj: string | null;
  origin_snap_obj: string | null;
  rootbp: BlkptrInfo;
}

export interface DnodeSummary {
  id: string;
  display_id: string;
  is_special: boolean;
  type_id: number;
  type_name: string;
  is_metadata: boolean;
  is_encrypted: boolean;
  bonus_type_id: number;
  bonus_type_name: string;
  bonus_size: string;
  indirection: number;
  indblkshift: number;
  metadata_block_size: string;
  data_block_size: string;
  dnode_size: string;
  extra_slots: number;
  dsize: string;
  used_bytes: string;
  lsize: string;
  fill_count: string;
  percent_full: number;
  checksum_id: number;
  checksum_name: string;
  effective_checksum_name: string;
  compress_id: number;
  compress_name: string;
  effective_compress_name: string;
  nblkptr: number;
  max_blkid: string;
  flags: number;
  flag_names: string[];
  has_spill: boolean;
  encrypted_bonus: boolean;
  min_birth_txg: string;
  max_birth_txg: string;
}

export interface DslDirBonus {
  creation_time: string;
  head_dataset_obj: string;
  head_has_objset: boolean;
  parent_dir_obj: string;
  origin_obj: string;
  child_dir_zapobj: string;
  used_bytes: string;
  compressed_bytes: string;
  uncompressed_bytes: string;
  quota: string;
  reserved: string;
  props_zapobj: string;
  deleg_zapobj: string;
  flags: string;
  clones_obj: string;
  used_breakdown: UsedBreakdown;
}

export interface DslDatasetBonus {
  has_objset: boolean;
  dir_obj: string;
  prev_snap_obj: string;
  prev_snap_txg: string;
  next_snap_obj: string;
  snapnames_zapobj: string;
  num_children: string;
  userrefs_obj: string;
  creation_time: string;
  creation_txg: string;
  deadlist_obj: string;
  referenced_bytes: string;
  compressed_bytes: string;
  uncompressed_bytes: string;
  unique_bytes: string;
  fsid_guid: string;
  guid: string;
  guid_hex: string;
  flags: string;
  next_clones_obj: string;
  props_obj: string;
  bp: BlkptrInfo;
}

export interface SaTimestamp {
  sec: string;
  nsec: string;
}

export interface SaXattrEntry {
  name: string;
  size: number;
  is_printable: boolean;
  string_value: string | null;
  hex_value: string;
  truncated: boolean;
}

export interface SaAttrEntry {
  attr_num: number;
  name: string;
  location: 'bonus' | 'spill' | string;
  offset: number;
  length: number;
  is_variable: boolean;
  byteswap: string;
  value_summary: string;
  raw_hex: string;
  raw_truncated: boolean;
}

export interface SaBonus {
  magic: string;
  layout_num: string;
  hdr_size: number;
  sa_master_obj: string;
  sa_registry_obj: string;
  sa_layouts_obj: string;
  has_spill_sa: boolean;
  spill_magic: string | null;
  spill_layout_num: string | null;
  spill_hdr_size: number | null;
  spill_size: string | null;
  path: string | null;
  on_delete_queue: boolean;
  mode: string | null;
  mode_octal: string | null;
  mode_string: string | null;
  file_type: string | null;
  size: string | null;
  uid: string | null;
  uid_fuid: string | null;
  gid: string | null;
  gid_fuid: string | null;
  parent: string | null;
  links: string | null;
  gen: string | null;
  atime: SaTimestamp | null;
  mtime: SaTimestamp | null;
  ctime: SaTimestamp | null;
  crtime: SaTimestamp | null;
  pflags: string | null;
  pflags_hex: string | null;
  pflag_names: string[];
  projid: string | null;
  xattr: string | null;
  rdev: string | null;
  rdev_hex: string | null;
  dacl_count: string | null;
  symlink_target: string | null;
  scanstamp_hex: string | null;
  sa_xattr_bytes: number;
  sa_xattrs: SaXattrEntry[];
  attributes: SaAttrEntry[];
}

export interface ZapStats {
  is_microzap: boolean;
  block_size: string;
  num_entries: string;
  num_leafs: string;
  num_blocks: string;
  ptrtbl_len: string;
  ptrtbl_zt_blk: string;
  ptrtbl_zt_numblks: string;
  ptrtbl_zt_shift: string;
  block_type: string;
  magic: string;
  salt: string;
}

export interface ZapEntry {
  key: string;
  is_uint64_key: boolean;
  integer_length: number;
  num_integers: string;
  display_kind: 'string' | 'hex' | 'integers' | 'empty' | string;
  string_value: string | null;
  hex_value: string | null;
  values: string[];
  values_truncated: boolean;
  link_objset_id: string | null;
  link_obj_id: string | null;
}

export interface ZplDirEntry {
  name: string;
  object_id: string;
  dirent_type_id: number;
  dirent_type: string;
  raw_hex: string;
}

export interface SaAttrRegEntry {
  name: string;
  raw_hex: string;
  attr_num: number;
  length: number;
  byteswap: number;
}

export interface SaAttrLayoutEntry {
  layout_id: string;
  attrs: number[];
}

export type ObjectPayload =
  | {
      kind: 'zap';
      stats: ZapStats | null;
      entries: ZapEntry[];
      total_entries: string;
      truncated: boolean;
    }
  | {
      kind: 'zpl_dir';
      stats: ZapStats | null;
      entries: ZplDirEntry[];
      total_entries: string;
      truncated: boolean;
    }
  | {
      kind: 'sa_attr_reg';
      stats: ZapStats | null;
      entries: SaAttrRegEntry[];
      total_entries: string;
      truncated: boolean;
    }
  | {
      kind: 'sa_attr_layouts';
      stats: ZapStats | null;
      entries: SaAttrLayoutEntry[];
      total_entries: string;
      truncated: boolean;
    }
  | {
      kind: 'packed_nvlist';
      packed_size: string;
      error: string | null;
      value: Record<string, unknown> | null;
    }
  | {
      kind: 'bpobj';
      has_header: boolean;
      total_blkptrs: string;
      bytes: string;
      comp: string;
      uncomp: string;
      subobjs_obj: string;
      num_subobjs: string;
      num_freed: string;
      truncated: boolean;
      blkptrs: BlkptrInfo[];
    }
  | {
      kind: 'bpobj_subobjs';
      total_count: string;
      truncated: boolean;
      values: string[];
      values_hex: string[];
    }
  | {
      kind: 'object_array';
      total_count: string;
      truncated: boolean;
      values: string[];
      values_hex: string[];
    }
  | {
      kind: 'uint64_array';
      total_count: string;
      truncated: boolean;
      values: string[];
      values_hex: string[];
    }
  | {
      kind: 'raw_preview';
      total_size: string;
      preview_len: number;
      hex: string;
    }
  | { kind: 'encrypted' }
  | { kind: 'none' };

export interface DnodeDetail extends DnodeSummary {
  blkptrs: BlkptrInfo[];
  spill_blkptr: BlkptrInfo | null;
  dsl_dir_bonus: DslDirBonus | null;
  dsl_dataset_bonus: DslDatasetBonus | null;
  sa_bonus: SaBonus | null;
  bonus_hex: string | null;
  payload: ObjectPayload;
}

export interface BlockTreeParent {
  level: number;
  blkid: string;
  logical_offset: string;
  logical_offset_hex: string;
  bp: BlkptrInfo;
}

export interface BlockTreeEntry {
  index: number;
  level: number;
  blkid: string;
  logical_offset: string;
  logical_offset_hex: string;
  has_children: boolean;
  bp: BlkptrInfo;
}

export interface ObjectBlocksResponse {
  objset_id: string;
  object_id: string;
  nlevels: number;
  indblkshift: number;
  data_block_size: string;
  metadata_block_size: string;
  nblkptr: number;
  max_blkid: string;
  epb: string;
  parent: BlockTreeParent | null;
  level: number;
  total_slots: number;
  non_empty_slots: number;
  fill_sum: string;
  fill_mismatch: boolean;
  entries: BlockTreeEntry[];
  spill_blkptr: BlkptrInfo | null;
  has_more: boolean;
  next_offset: number | null;
}

export interface BlockVdevRef {
  id: string;
  type: string;
  path: string | null;
}

export interface ComputedChecksum {
  algorithm: string;
  value: string;
}

export interface BlockChecksumStatus {
  algorithm: string;
  expected: string | null;
  computed: string | null;
  verified: boolean | null;
  error: string | null;
  computed_all: ComputedChecksum[];
}

export interface IndirectBlkptrEntry {
  index: number;
  bp: BlkptrInfo;
}

export interface BlockReadResponse {
  source: 'object_block' | 'dva' | string;
  spec: string;
  vdev_info: BlockVdevRef | null;
  blkptr: BlkptrInfo | null;
  is_hole: boolean;
  is_embedded: boolean;
  is_encrypted: boolean;
  raw_size: string;
  decompressed_size: string;
  decompressed: boolean;
  compress_used: string;
  decompress_error: string | null;
  checksum: BlockChecksumStatus;
  view_offset: string;
  view_len: number;
  raw_hex: string;
  raw_hex_len: number;
  decompressed_hex: string | null;
  decompressed_hex_len: number;
  indirect_blkptrs: IndirectBlkptrEntry[];
}

export interface BlockReadRequest {
  objset_id?: string;
  object_id?: string;
  level?: number;
  blkid?: string;
  is_spill?: boolean;
  spec?: string;
  vdev?: string;
  offset?: string;
  psize?: string;
  lsize?: string;
  compress_id?: number;
  checksum_id?: number;
  expected_checksum?: string;
  byteorder?: string;
  is_gang?: boolean;
  decompress?: boolean;
  verify_checksum?: boolean;
  parse_indirect?: boolean;
  view_offset?: string;
  view_len?: number;
}

export interface ObjectListResponse {
  objset: ObjsetSummary;
  special_objects: DnodeSummary[];
  objects: DnodeSummary[];
  next_cursor: string | null;
  has_more: boolean;
  scanned: number;
  type_filter: string | null;
}

export interface ObjectDetailResponse {
  objset: ObjsetSummary;
  object: DnodeDetail;
}

export interface PathStep {
  name: string;
  object_id: string;
  dirent_type: string;
  type_name: string;
}

export interface PathResolveResponse {
  objset: ObjsetSummary;
  input_path: string;
  normalized_path: string;
  object_id: string;
  steps: PathStep[];
  object: DnodeDetail;
}

// --- Phase 4: Allocation Internals (Metaslabs & Space Maps) ---

export interface HistogramBucket {
  shift: number;
  min_bytes: string;
  max_bytes: string;
  count: string;
}

export interface MetaslabGroupInfo {
  class_name: string;
  aliquot: string;
  allocatable: boolean;
  initialized: boolean;
  no_free_space: boolean;
  ms_ready: string;
  fragmentation: number | null;
  histogram: HistogramBucket[];
  class_fragmentation: number | null;
  class_alloc: string;
  class_space: string;
  class_histogram: HistogramBucket[];
}

export interface MetaslabSummary {
  id: string;
  offset: string;
  offset_hex: string;
  size: string;
  allocated: string;
  free: string;
  utilization_pct: number;
  free_pct: number;
  fragmentation: number | null;
  sm_object: string;
  sm_length: string;
  sm_length_hex: string;
  sm_alloc: string;
  sm_alloc_hex: string;
  sm_shift: number;
  sm_blksz: number;
  unflushed_txg: string;
  unflushed_allocs: string;
  unflushed_frees: string;
  on_disk_histogram: HistogramBucket[];
}

export interface LogSpacemapSummary {
  sm_object: string;
  txg: string;
  nblocks: string;
  mscount: string;
  sm_length: string;
  sm_length_hex: string;
  sm_alloc: string;
  sm_alloc_hex: string;
  sm_blksz: number;
  total_entries: string;
  valid_entries: string;
  obsolete_entries: string;
  alloc_entries: string;
  free_entries: string;
}

export interface VdevMetaslabsResponse {
  pool: string;
  vdev_id: string;
  vdev_type: string;
  vdev_guid: string;
  vdev_guid_hex: string;
  vdev_path: string | null;
  alloc_bias: string;
  is_concrete: boolean;
  ashift: number;
  asize: string;
  alloc: string;
  space: string;
  metaslab_array: string;
  metaslab_shift: number;
  metaslab_count: string;
  ms_unflushed_phys_obj: string;
  histogram_feature_active: boolean;
  log_spacemap_active: boolean;
  metaslab_group: MetaslabGroupInfo | null;
  metaslabs: MetaslabSummary[];
  log_spacemaps: LogSpacemapSummary[];
  log_spacemap_total_entries: string;
  log_spacemap_valid_entries: string;
}

export interface MetaslabRangeTreeStats {
  segments: string;
  largest_allocatable: string;
  free_space: string;
  free_pct: number;
  in_memory_histogram: HistogramBucket[];
}

export interface SpaceMapEntry {
  index: string;
  op: 'alloc' | 'free' | string;
  offset: string;
  offset_hex: string;
  end_offset: string;
  end_offset_hex: string;
  length: string;
  length_hex: string;
  txg: string;
  sync_pass: string;
  vdev_id: string | null;
  metaslab_id: string | null;
  is_obsolete: boolean | null;
}

export interface SpaceMapEntriesCommon {
  offset: number;
  limit: number;
  total_entries: string;
  alloc_entries: string;
  free_entries: string;
  total_alloc_bytes: string;
  total_free_bytes: string;
  net_alloc_bytes: string;
  consistent_with_summary: boolean;
  filtered_total: string;
  filtered_alloc_entries: string;
  filtered_free_entries: string;
  filtered_alloc_bytes: string;
  filtered_free_bytes: string;
  has_more: boolean;
  next_offset: number | null;
  min_txg: string | null;
  max_txg: string | null;
  valid_entries: string | null;
  obsolete_entries: string | null;
  txgs: string[];
  txgs_truncated: boolean;
  entries: SpaceMapEntry[];
}

export interface MetaslabSpacemapResponse extends SpaceMapEntriesCommon {
  pool: string;
  vdev_id: string;
  metaslab: MetaslabSummary;
  range_tree: MetaslabRangeTreeStats | null;
}

export interface PoolLogSpacemapsResponse {
  pool: string;
  feature_active: boolean;
  log_spacemaps: LogSpacemapSummary[];
  total_entries: string;
  valid_entries: string;
  obsolete_entries: string;
}

export interface LogSpacemapEntriesResponse extends SpaceMapEntriesCommon {
  pool: string;
  sm_object: string;
  log_txg: string;
  nblocks: string;
  mscount: string;
  sm_length: string;
  sm_length_hex: string;
  sm_alloc: string;
  sm_alloc_hex: string;
  sm_blksz: number;
}
