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

export interface DnodeDetail extends DnodeSummary {
  blkptrs: BlkptrInfo[];
  spill_blkptr: BlkptrInfo | null;
  dsl_dir_bonus: DslDirBonus | null;
  dsl_dataset_bonus: DslDatasetBonus | null;
  bonus_hex: string | null;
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
