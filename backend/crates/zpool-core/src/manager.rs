use std::collections::{BTreeMap, HashMap};
use std::path::{Path, PathBuf};
use std::sync::mpsc::{self, Sender};
use std::thread::{self, JoinHandle};

use crate::error::ZpoolError;
use crate::models::{
    BlockReadResponse, DiscoveredPool, LabelInspection, LogSpacemapEntriesResponse,
    MetaslabSpacemapResponse, ObjectBlocksResponse, ObjectDetailResponse, ObjectListResponse,
    PathResolveResponse, PoolDatasetsResponse, PoolListResponse, PoolLogSpacemapsResponse,
    PoolSummary, ReadDvaBlockParams, ReadObjectBlockParams, SpacemapQueryParams,
    VdevMetaslabsResponse, VdevTreeResponse,
};
use crate::runtime::{
    DEFAULT_ARC_MAX_BYTES, LibzpoolGuard, SpaHandle, discover_pools_raw, read_labels_raw,
};

#[derive(Debug, Clone)]
pub struct PoolManagerConfig {
    pub arc_max_bytes: u64,
    pub image_dirs: Vec<PathBuf>,
    pub cachefile: Option<PathBuf>,
    pub allow_host_devices: bool,
}

impl Default for PoolManagerConfig {
    fn default() -> Self {
        Self {
            arc_max_bytes: DEFAULT_ARC_MAX_BYTES,
            image_dirs: Vec::new(),
            cachefile: None,
            allow_host_devices: false,
        }
    }
}

struct OpenSession {
    spa: SpaHandle,
    info: DiscoveredPool,
}

enum WorkerCmd {
    ListPools {
        reply: Sender<Result<PoolListResponse, ZpoolError>>,
    },
    GetSummary {
        name: String,
        reply: Sender<Result<PoolSummary, ZpoolError>>,
    },
    GetVdevs {
        name: String,
        reply: Sender<Result<VdevTreeResponse, ZpoolError>>,
    },
    GetDatasets {
        name: String,
        reply: Sender<Result<PoolDatasetsResponse, ZpoolError>>,
    },
    ListObjects {
        name: String,
        objset_id: u64,
        after: Option<u64>,
        limit: u32,
        type_filter: Option<String>,
        reply: Sender<Result<ObjectListResponse, ZpoolError>>,
    },
    GetObject {
        name: String,
        objset_id: u64,
        obj_id: u64,
        reply: Sender<Result<ObjectDetailResponse, ZpoolError>>,
    },
    ResolvePath {
        name: String,
        objset_id: u64,
        path: String,
        reply: Sender<Result<PathResolveResponse, ZpoolError>>,
    },
    GetObjectBlocks {
        name: String,
        objset_id: u64,
        obj_id: u64,
        parent: Option<(u8, u64)>,
        offset: u32,
        limit: u32,
        include_holes: bool,
        reply: Sender<Result<ObjectBlocksResponse, ZpoolError>>,
    },
    ReadObjectBlock {
        name: String,
        params: ReadObjectBlockParams,
        reply: Sender<Result<BlockReadResponse, ZpoolError>>,
    },
    ReadDvaBlock {
        name: String,
        params: ReadDvaBlockParams,
        reply: Sender<Result<BlockReadResponse, ZpoolError>>,
    },
    ReadLabels {
        path: String,
        reply: Sender<Result<LabelInspection, ZpoolError>>,
    },
    GetVdevMetaslabs {
        name: String,
        vdev_id: u64,
        reply: Sender<Result<VdevMetaslabsResponse, ZpoolError>>,
    },
    GetMetaslabSpacemap {
        name: String,
        vdev_id: u64,
        ms_id: u64,
        params: SpacemapQueryParams,
        reply: Sender<Result<MetaslabSpacemapResponse, ZpoolError>>,
    },
    GetLogSpacemaps {
        name: String,
        reply: Sender<Result<PoolLogSpacemapsResponse, ZpoolError>>,
    },
    GetLogSpacemapEntries {
        name: String,
        sm_obj: u64,
        params: SpacemapQueryParams,
        reply: Sender<Result<LogSpacemapEntriesResponse, ZpoolError>>,
    },
    Shutdown,
}

/// Thread-safe manager that owns the dedicated `libzpool` worker thread,
/// open RAII `SpaHandle` sessions, and path access controls.
pub struct PoolManager {
    tx: Sender<WorkerCmd>,
    worker: Option<JoinHandle<()>>,
}

impl PoolManager {
    pub fn start(config: PoolManagerConfig) -> Result<Self, ZpoolError> {
        let canonical_dirs: Vec<PathBuf> = config
            .image_dirs
            .iter()
            .filter_map(|p| p.canonicalize().ok())
            .collect();

        let normalized_cfg = PoolManagerConfig {
            arc_max_bytes: config.arc_max_bytes,
            image_dirs: canonical_dirs,
            cachefile: config.cachefile,
            allow_host_devices: config.allow_host_devices,
        };

        let (tx, rx) = mpsc::channel::<WorkerCmd>();
        let (init_tx, init_rx) = mpsc::channel::<Result<(), ZpoolError>>();

        let worker = thread::Builder::new()
            .name("libzpool-worker".to_string())
            .stack_size(8 * 1024 * 1024)
            .spawn(move || {
                let _runtime = match LibzpoolGuard::init(normalized_cfg.arc_max_bytes) {
                    Ok(rt) => rt,
                    Err(e) => {
                        let _ = init_tx.send(Err(e));
                        return;
                    }
                };

                let mut state = WorkerState {
                    config: normalized_cfg,
                    sessions: HashMap::new(),
                };
                state.load_all_pools();

                let _ = init_tx.send(Ok(()));

                while let Ok(cmd) = rx.recv() {
                    match cmd {
                        WorkerCmd::ListPools { reply } => {
                            let res = state.list_pools();
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetSummary { name, reply } => {
                            let res = state.get_summary(&name);
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetVdevs { name, reply } => {
                            let res = state.get_vdevs(&name);
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetDatasets { name, reply } => {
                            let res = state.get_datasets(&name);
                            let _ = reply.send(res);
                        }
                        WorkerCmd::ListObjects {
                            name,
                            objset_id,
                            after,
                            limit,
                            type_filter,
                            reply,
                        } => {
                            let res = state.list_objects(
                                &name,
                                objset_id,
                                after,
                                limit,
                                type_filter.as_deref(),
                            );
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetObject {
                            name,
                            objset_id,
                            obj_id,
                            reply,
                        } => {
                            let res = state.get_object(&name, objset_id, obj_id);
                            let _ = reply.send(res);
                        }
                        WorkerCmd::ResolvePath {
                            name,
                            objset_id,
                            path,
                            reply,
                        } => {
                            let res = state.resolve_path(&name, objset_id, &path);
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetObjectBlocks {
                            name,
                            objset_id,
                            obj_id,
                            parent,
                            offset,
                            limit,
                            include_holes,
                            reply,
                        } => {
                            let res = state.get_object_blocks(
                                &name,
                                objset_id,
                                obj_id,
                                parent,
                                offset,
                                limit,
                                include_holes,
                            );
                            let _ = reply.send(res);
                        }
                        WorkerCmd::ReadObjectBlock {
                            name,
                            params,
                            reply,
                        } => {
                            let res = state.read_object_block(&name, &params);
                            let _ = reply.send(res);
                        }
                        WorkerCmd::ReadDvaBlock {
                            name,
                            params,
                            reply,
                        } => {
                            let res = state.read_dva_block(&name, &params);
                            let _ = reply.send(res);
                        }
                        WorkerCmd::ReadLabels { path, reply } => {
                            let res = state.read_labels(&path);
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetVdevMetaslabs {
                            name,
                            vdev_id,
                            reply,
                        } => {
                            let res = state.get_vdev_metaslabs(&name, vdev_id);
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetMetaslabSpacemap {
                            name,
                            vdev_id,
                            ms_id,
                            params,
                            reply,
                        } => {
                            let res = state.get_metaslab_spacemap(&name, vdev_id, ms_id, &params);
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetLogSpacemaps { name, reply } => {
                            let res = state.get_log_spacemaps(&name);
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetLogSpacemapEntries {
                            name,
                            sm_obj,
                            params,
                            reply,
                        } => {
                            let res = state.get_log_spacemap_entries(&name, sm_obj, &params);
                            let _ = reply.send(res);
                        }
                        WorkerCmd::Shutdown => break,
                    }
                }

                // Explicitly drop all open SpaHandles BEFORE LibzpoolGuard drops and calls kernel_fini().
                state.sessions.clear();
            })
            .map_err(|e| ZpoolError::InvalidInput(format!("failed to spawn worker thread: {e}")))?;

        match init_rx.recv() {
            Ok(Ok(())) => Ok(Self {
                tx,
                worker: Some(worker),
            }),
            Ok(Err(e)) => {
                let _ = worker.join();
                Err(e)
            }
            Err(_) => {
                let _ = worker.join();
                Err(ZpoolError::WorkerClosed)
            }
        }
    }

    pub fn list_pools(&self) -> Result<PoolListResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::ListPools { reply })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn get_summary(&self, name: String) -> Result<PoolSummary, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetSummary { name, reply })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn get_vdevs(&self, name: String) -> Result<VdevTreeResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetVdevs { name, reply })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn get_datasets(&self, name: String) -> Result<PoolDatasetsResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetDatasets { name, reply })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn list_objects(
        &self,
        name: String,
        objset_id: u64,
        after: Option<u64>,
        limit: u32,
        type_filter: Option<String>,
    ) -> Result<ObjectListResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::ListObjects {
                name,
                objset_id,
                after,
                limit,
                type_filter,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn get_object(
        &self,
        name: String,
        objset_id: u64,
        obj_id: u64,
    ) -> Result<ObjectDetailResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetObject {
                name,
                objset_id,
                obj_id,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn resolve_path(
        &self,
        name: String,
        objset_id: u64,
        path: String,
    ) -> Result<PathResolveResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::ResolvePath {
                name,
                objset_id,
                path,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn get_object_blocks(
        &self,
        name: String,
        objset_id: u64,
        obj_id: u64,
        parent: Option<(u8, u64)>,
        offset: u32,
        limit: u32,
        include_holes: bool,
    ) -> Result<ObjectBlocksResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetObjectBlocks {
                name,
                objset_id,
                obj_id,
                parent,
                offset,
                limit,
                include_holes,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn read_object_block(
        &self,
        name: String,
        params: ReadObjectBlockParams,
    ) -> Result<BlockReadResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::ReadObjectBlock {
                name,
                params,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn read_dva_block(
        &self,
        name: String,
        params: ReadDvaBlockParams,
    ) -> Result<BlockReadResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::ReadDvaBlock {
                name,
                params,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn read_labels(&self, path: String) -> Result<LabelInspection, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::ReadLabels { path, reply })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn get_vdev_metaslabs(
        &self,
        name: String,
        vdev_id: u64,
    ) -> Result<VdevMetaslabsResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetVdevMetaslabs {
                name,
                vdev_id,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn get_metaslab_spacemap(
        &self,
        name: String,
        vdev_id: u64,
        ms_id: u64,
        params: SpacemapQueryParams,
    ) -> Result<MetaslabSpacemapResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetMetaslabSpacemap {
                name,
                vdev_id,
                ms_id,
                params,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn get_log_spacemaps(&self, name: String) -> Result<PoolLogSpacemapsResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetLogSpacemaps { name, reply })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn get_log_spacemap_entries(
        &self,
        name: String,
        sm_obj: u64,
        params: SpacemapQueryParams,
    ) -> Result<LogSpacemapEntriesResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetLogSpacemapEntries {
                name,
                sm_obj,
                params,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }
}

impl Drop for PoolManager {
    fn drop(&mut self) {
        let _ = self.tx.send(WorkerCmd::Shutdown);
        if let Some(handle) = self.worker.take() {
            let _ = handle.join();
        }
    }
}

struct WorkerState {
    config: PoolManagerConfig,
    sessions: HashMap<String, OpenSession>,
}

impl WorkerState {
    fn validate_path(&self, raw_path: &str) -> Result<PathBuf, ZpoolError> {
        let candidate = Path::new(raw_path);
        let canonical = candidate.canonicalize().map_err(|e| {
            if e.kind() == std::io::ErrorKind::NotFound {
                ZpoolError::InvalidInput(format!("path does not exist: {raw_path}"))
            } else if e.kind() == std::io::ErrorKind::PermissionDenied {
                ZpoolError::PermissionDenied {
                    target: raw_path.to_string(),
                    message: e.to_string(),
                }
            } else {
                ZpoolError::InvalidInput(format!("cannot resolve path '{raw_path}': {e}"))
            }
        })?;

        if self.config.allow_host_devices {
            return Ok(canonical);
        }

        if let Some(cf) = &self.config.cachefile {
            if let Ok(cf_canon) = cf.canonicalize() {
                if canonical == cf_canon {
                    return Ok(canonical);
                }
            }
        }

        for allowed in &self.config.image_dirs {
            if canonical == *allowed || canonical.starts_with(allowed) {
                return Ok(canonical);
            }
        }

        Err(ZpoolError::PathNotAllowed(format!(
            "'{raw_path}' is outside configured image directories (set VISUAL_ZFS_ALLOW_HOST_DEVICES=1 to enable host paths)"
        )))
    }

    fn expand_image_dirs(&self) -> Vec<PathBuf> {
        let mut dirs = Vec::new();
        for root in &self.config.image_dirs {
            dirs.push(root.clone());
            if let Ok(entries) = std::fs::read_dir(root) {
                let mut subdirs: Vec<PathBuf> = entries
                    .filter_map(|e| e.ok().map(|ent| ent.path()))
                    .filter(|p| p.is_dir())
                    .collect();
                subdirs.sort();
                dirs.extend(subdirs);
            }
        }
        dirs
    }

    fn load_all_pools(&mut self) {
        let mut candidates: BTreeMap<String, (String, Option<String>, Option<String>)> =
            BTreeMap::new();

        // 1. Scan configured image directories (and immediate subdirectories).
        for dir in self.expand_image_dirs() {
            if let Some(dir_str) = dir.to_str() {
                if let Ok(val) = discover_pools_raw(Some(dir_str), None) {
                    if let Some(map) = val.as_object() {
                        for name in map.keys() {
                            candidates.entry(name.clone()).or_insert_with(|| {
                                ("image_dir".to_string(), Some(dir_str.to_string()), None)
                            });
                        }
                    }
                }
            }
        }

        // 2. Scan configured cachefile if present.
        if let Some(cf) = &self.config.cachefile {
            if cf.exists() {
                let cf_str = cf.to_string_lossy().into_owned();
                if let Ok(val) = discover_pools_raw(None, Some(&cf_str)) {
                    if let Some(map) = val.as_object() {
                        for name in map.keys() {
                            candidates.entry(name.clone()).or_insert_with(|| {
                                ("cachefile".to_string(), None, Some(cf_str.clone()))
                            });
                        }
                    }
                }
            }
        }

        // 3. If host devices are allowed, scan default host pool locations.
        if self.config.allow_host_devices {
            if let Ok(val) = discover_pools_raw(None, None) {
                if let Some(map) = val.as_object() {
                    for name in map.keys() {
                        candidates
                            .entry(name.clone())
                            .or_insert_with(|| ("host".to_string(), None, None));
                    }
                }
            }
        }

        for (name, (source, search_dir, cachefile)) in candidates {
            match SpaHandle::open(&name, search_dir.as_deref(), cachefile.as_deref()) {
                Ok(spa) => match spa.summary() {
                    Ok(summary) => {
                        let info = DiscoveredPool {
                            name: summary.name,
                            guid: summary.guid,
                            guid_hex: summary.guid_hex,
                            state: summary.state,
                            state_name: summary.state_name,
                            version: Some(summary.version),
                            txg: Some(summary.uberblock.txg),
                            source,
                            search_dir,
                            cachefile,
                            config: summary.config,
                        };
                        self.sessions.insert(name, OpenSession { spa, info });
                    }
                    Err(err) => {
                        eprintln!("visual-zfs: failed to load pool '{name}': {err}");
                    }
                },
                Err(err) => {
                    eprintln!("visual-zfs: failed to load pool '{name}': {err}");
                }
            }
        }
    }

    fn list_pools(&self) -> Result<PoolListResponse, ZpoolError> {
        let mut pools: Vec<DiscoveredPool> =
            self.sessions.values().map(|s| s.info.clone()).collect();
        pools.sort_by(|a, b| a.name.cmp(&b.name));

        Ok(PoolListResponse {
            pools,
            image_dirs: self
                .config
                .image_dirs
                .iter()
                .map(|p| p.to_string_lossy().into_owned())
                .collect(),
            allow_host_devices: self.config.allow_host_devices,
        })
    }

    fn get_session(&self, name: &str) -> Result<&OpenSession, ZpoolError> {
        self.sessions
            .get(name)
            .ok_or_else(|| ZpoolError::PoolNotFound {
                pool: name.to_string(),
                message: "pool is not loaded".to_string(),
            })
    }

    fn get_summary(&self, name: &str) -> Result<PoolSummary, ZpoolError> {
        self.get_session(name)?.spa.summary()
    }

    fn get_vdevs(&self, name: &str) -> Result<VdevTreeResponse, ZpoolError> {
        self.get_session(name)?.spa.vdev_tree()
    }

    fn get_datasets(&self, name: &str) -> Result<PoolDatasetsResponse, ZpoolError> {
        self.get_session(name)?.spa.datasets()
    }

    fn list_objects(
        &self,
        name: &str,
        objset_id: u64,
        after: Option<u64>,
        limit: u32,
        type_filter: Option<&str>,
    ) -> Result<ObjectListResponse, ZpoolError> {
        self.get_session(name)?
            .spa
            .list_objects(objset_id, after, limit, type_filter)
    }

    fn get_object(
        &self,
        name: &str,
        objset_id: u64,
        obj_id: u64,
    ) -> Result<ObjectDetailResponse, ZpoolError> {
        self.get_session(name)?.spa.get_object(objset_id, obj_id)
    }

    fn resolve_path(
        &self,
        name: &str,
        objset_id: u64,
        path: &str,
    ) -> Result<PathResolveResponse, ZpoolError> {
        self.get_session(name)?.spa.resolve_path(objset_id, path)
    }

    #[allow(clippy::too_many_arguments)]
    fn get_object_blocks(
        &self,
        name: &str,
        objset_id: u64,
        obj_id: u64,
        parent: Option<(u8, u64)>,
        offset: u32,
        limit: u32,
        include_holes: bool,
    ) -> Result<ObjectBlocksResponse, ZpoolError> {
        self.get_session(name)?.spa.get_object_blocks(
            objset_id,
            obj_id,
            parent,
            offset,
            limit,
            include_holes,
        )
    }

    fn read_object_block(
        &self,
        name: &str,
        params: &ReadObjectBlockParams,
    ) -> Result<BlockReadResponse, ZpoolError> {
        self.get_session(name)?.spa.read_object_block(params)
    }

    fn read_dva_block(
        &self,
        name: &str,
        params: &ReadDvaBlockParams,
    ) -> Result<BlockReadResponse, ZpoolError> {
        self.get_session(name)?.spa.read_dva_block(params)
    }

    fn read_labels(&self, raw_path: &str) -> Result<LabelInspection, ZpoolError> {
        let valid_path = self.validate_path(raw_path)?;
        let path_str = valid_path.to_string_lossy().into_owned();
        read_labels_raw(&path_str)
    }

    fn get_vdev_metaslabs(
        &self,
        name: &str,
        vdev_id: u64,
    ) -> Result<VdevMetaslabsResponse, ZpoolError> {
        self.get_session(name)?.spa.vdev_metaslabs(vdev_id)
    }

    fn get_metaslab_spacemap(
        &self,
        name: &str,
        vdev_id: u64,
        ms_id: u64,
        params: &SpacemapQueryParams,
    ) -> Result<MetaslabSpacemapResponse, ZpoolError> {
        self.get_session(name)?
            .spa
            .metaslab_spacemap(vdev_id, ms_id, params)
    }

    fn get_log_spacemaps(&self, name: &str) -> Result<PoolLogSpacemapsResponse, ZpoolError> {
        self.get_session(name)?.spa.log_spacemaps()
    }

    fn get_log_spacemap_entries(
        &self,
        name: &str,
        sm_obj: u64,
        params: &SpacemapQueryParams,
    ) -> Result<LogSpacemapEntriesResponse, ZpoolError> {
        self.get_session(name)?
            .spa
            .log_spacemap_entries(sm_obj, params)
    }
}
