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
