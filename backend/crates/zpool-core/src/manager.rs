use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::mpsc::{self, Sender};
use std::thread::{self, JoinHandle};

use serde_json::Value;

use crate::error::ZpoolError;
use crate::models::{
    pool_state_name, BlockReadResponse, DiscoveredPool, LabelInspection,
    LogSpacemapEntriesResponse, MetaslabSpacemapResponse, ObjectBlocksResponse,
    ObjectDetailResponse, ObjectListResponse, PathResolveResponse, PoolDatasetsResponse,
    PoolListResponse, PoolLogSpacemapsResponse, PoolSummary, ReadDvaBlockParams,
    ReadObjectBlockParams, SpacemapQueryParams, VdevMetaslabsResponse, VdevTreeResponse,
};
use crate::runtime::{
    discover_pools_raw, read_labels_raw, LibzpoolGuard, SpaHandle, DEFAULT_ARC_MAX_BYTES,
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
    search_dir: Option<String>,
    cachefile: Option<String>,
}

enum WorkerCmd {
    ListPools {
        extra_search_dir: Option<String>,
        extra_cachefile: Option<String>,
        reply: Sender<Result<PoolListResponse, ZpoolError>>,
    },
    OpenPool {
        name: String,
        search_dir: Option<String>,
        cachefile: Option<String>,
        reply: Sender<Result<PoolSummary, ZpoolError>>,
    },
    ClosePool {
        name: String,
        reply: Sender<Result<bool, ZpoolError>>,
    },
    GetSummary {
        name: String,
        search_dir: Option<String>,
        cachefile: Option<String>,
        reply: Sender<Result<PoolSummary, ZpoolError>>,
    },
    GetVdevs {
        name: String,
        search_dir: Option<String>,
        cachefile: Option<String>,
        reply: Sender<Result<VdevTreeResponse, ZpoolError>>,
    },
    GetDatasets {
        name: String,
        search_dir: Option<String>,
        cachefile: Option<String>,
        reply: Sender<Result<PoolDatasetsResponse, ZpoolError>>,
    },
    ListObjects {
        name: String,
        objset_id: u64,
        after: Option<u64>,
        limit: u32,
        type_filter: Option<String>,
        search_dir: Option<String>,
        cachefile: Option<String>,
        reply: Sender<Result<ObjectListResponse, ZpoolError>>,
    },
    GetObject {
        name: String,
        objset_id: u64,
        obj_id: u64,
        search_dir: Option<String>,
        cachefile: Option<String>,
        reply: Sender<Result<ObjectDetailResponse, ZpoolError>>,
    },
    ResolvePath {
        name: String,
        objset_id: u64,
        path: String,
        search_dir: Option<String>,
        cachefile: Option<String>,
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
        search_dir: Option<String>,
        cachefile: Option<String>,
        reply: Sender<Result<ObjectBlocksResponse, ZpoolError>>,
    },
    ReadObjectBlock {
        name: String,
        params: ReadObjectBlockParams,
        search_dir: Option<String>,
        cachefile: Option<String>,
        reply: Sender<Result<BlockReadResponse, ZpoolError>>,
    },
    ReadDvaBlock {
        name: String,
        params: ReadDvaBlockParams,
        search_dir: Option<String>,
        cachefile: Option<String>,
        reply: Sender<Result<BlockReadResponse, ZpoolError>>,
    },
    ReadLabels {
        path: String,
        reply: Sender<Result<LabelInspection, ZpoolError>>,
    },
    GetVdevMetaslabs {
        name: String,
        vdev_id: u64,
        search_dir: Option<String>,
        cachefile: Option<String>,
        reply: Sender<Result<VdevMetaslabsResponse, ZpoolError>>,
    },
    GetMetaslabSpacemap {
        name: String,
        vdev_id: u64,
        ms_id: u64,
        params: SpacemapQueryParams,
        search_dir: Option<String>,
        cachefile: Option<String>,
        reply: Sender<Result<MetaslabSpacemapResponse, ZpoolError>>,
    },
    GetLogSpacemaps {
        name: String,
        search_dir: Option<String>,
        cachefile: Option<String>,
        reply: Sender<Result<PoolLogSpacemapsResponse, ZpoolError>>,
    },
    GetLogSpacemapEntries {
        name: String,
        sm_obj: u64,
        params: SpacemapQueryParams,
        search_dir: Option<String>,
        cachefile: Option<String>,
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
                    Ok(rt) => {
                        let _ = init_tx.send(Ok(()));
                        rt
                    }
                    Err(e) => {
                        let _ = init_tx.send(Err(e));
                        return;
                    }
                };

                let mut state = WorkerState {
                    config: normalized_cfg,
                    sessions: HashMap::new(),
                };

                while let Ok(cmd) = rx.recv() {
                    match cmd {
                        WorkerCmd::ListPools {
                            extra_search_dir,
                            extra_cachefile,
                            reply,
                        } => {
                            let res = state.list_pools(
                                extra_search_dir.as_deref(),
                                extra_cachefile.as_deref(),
                            );
                            let _ = reply.send(res);
                        }
                        WorkerCmd::OpenPool {
                            name,
                            search_dir,
                            cachefile,
                            reply,
                        } => {
                            let res = state.open_pool(
                                &name,
                                search_dir.as_deref(),
                                cachefile.as_deref(),
                            );
                            let _ = reply.send(res);
                        }
                        WorkerCmd::ClosePool { name, reply } => {
                            let existed = state.sessions.remove(&name).is_some();
                            let _ = reply.send(Ok(existed));
                        }
                        WorkerCmd::GetSummary {
                            name,
                            search_dir,
                            cachefile,
                            reply,
                        } => {
                            let res = state.get_summary(
                                &name,
                                search_dir.as_deref(),
                                cachefile.as_deref(),
                            );
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetVdevs {
                            name,
                            search_dir,
                            cachefile,
                            reply,
                        } => {
                            let res = state.get_vdevs(
                                &name,
                                search_dir.as_deref(),
                                cachefile.as_deref(),
                            );
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetDatasets {
                            name,
                            search_dir,
                            cachefile,
                            reply,
                        } => {
                            let res = state.get_datasets(
                                &name,
                                search_dir.as_deref(),
                                cachefile.as_deref(),
                            );
                            let _ = reply.send(res);
                        }
                        WorkerCmd::ListObjects {
                            name,
                            objset_id,
                            after,
                            limit,
                            type_filter,
                            search_dir,
                            cachefile,
                            reply,
                        } => {
                            let res = state.list_objects(
                                &name,
                                objset_id,
                                after,
                                limit,
                                type_filter.as_deref(),
                                search_dir.as_deref(),
                                cachefile.as_deref(),
                            );
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetObject {
                            name,
                            objset_id,
                            obj_id,
                            search_dir,
                            cachefile,
                            reply,
                        } => {
                            let res = state.get_object(
                                &name,
                                objset_id,
                                obj_id,
                                search_dir.as_deref(),
                                cachefile.as_deref(),
                            );
                            let _ = reply.send(res);
                        }
                        WorkerCmd::ResolvePath {
                            name,
                            objset_id,
                            path,
                            search_dir,
                            cachefile,
                            reply,
                        } => {
                            let res = state.resolve_path(
                                &name,
                                objset_id,
                                &path,
                                search_dir.as_deref(),
                                cachefile.as_deref(),
                            );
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
                            search_dir,
                            cachefile,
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
                                search_dir.as_deref(),
                                cachefile.as_deref(),
                            );
                            let _ = reply.send(res);
                        }
                        WorkerCmd::ReadObjectBlock {
                            name,
                            params,
                            search_dir,
                            cachefile,
                            reply,
                        } => {
                            let res = state.read_object_block(
                                &name,
                                &params,
                                search_dir.as_deref(),
                                cachefile.as_deref(),
                            );
                            let _ = reply.send(res);
                        }
                        WorkerCmd::ReadDvaBlock {
                            name,
                            params,
                            search_dir,
                            cachefile,
                            reply,
                        } => {
                            let res = state.read_dva_block(
                                &name,
                                &params,
                                search_dir.as_deref(),
                                cachefile.as_deref(),
                            );
                            let _ = reply.send(res);
                        }
                        WorkerCmd::ReadLabels { path, reply } => {
                            let res = state.read_labels(&path);
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetVdevMetaslabs {
                            name,
                            vdev_id,
                            search_dir,
                            cachefile,
                            reply,
                        } => {
                            let res = state.get_vdev_metaslabs(
                                &name,
                                vdev_id,
                                search_dir.as_deref(),
                                cachefile.as_deref(),
                            );
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetMetaslabSpacemap {
                            name,
                            vdev_id,
                            ms_id,
                            params,
                            search_dir,
                            cachefile,
                            reply,
                        } => {
                            let res = state.get_metaslab_spacemap(
                                &name,
                                vdev_id,
                                ms_id,
                                &params,
                                search_dir.as_deref(),
                                cachefile.as_deref(),
                            );
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetLogSpacemaps {
                            name,
                            search_dir,
                            cachefile,
                            reply,
                        } => {
                            let res = state.get_log_spacemaps(
                                &name,
                                search_dir.as_deref(),
                                cachefile.as_deref(),
                            );
                            let _ = reply.send(res);
                        }
                        WorkerCmd::GetLogSpacemapEntries {
                            name,
                            sm_obj,
                            params,
                            search_dir,
                            cachefile,
                            reply,
                        } => {
                            let res = state.get_log_spacemap_entries(
                                &name,
                                sm_obj,
                                &params,
                                search_dir.as_deref(),
                                cachefile.as_deref(),
                            );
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

    pub fn list_pools(
        &self,
        search_dir: Option<String>,
        cachefile: Option<String>,
    ) -> Result<PoolListResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::ListPools {
                extra_search_dir: search_dir,
                extra_cachefile: cachefile,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn open_pool(
        &self,
        name: String,
        search_dir: Option<String>,
        cachefile: Option<String>,
    ) -> Result<PoolSummary, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::OpenPool {
                name,
                search_dir,
                cachefile,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn close_pool(&self, name: String) -> Result<bool, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::ClosePool { name, reply })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn get_summary(
        &self,
        name: String,
        search_dir: Option<String>,
        cachefile: Option<String>,
    ) -> Result<PoolSummary, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetSummary {
                name,
                search_dir,
                cachefile,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn get_vdevs(
        &self,
        name: String,
        search_dir: Option<String>,
        cachefile: Option<String>,
    ) -> Result<VdevTreeResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetVdevs {
                name,
                search_dir,
                cachefile,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn get_datasets(
        &self,
        name: String,
        search_dir: Option<String>,
        cachefile: Option<String>,
    ) -> Result<PoolDatasetsResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetDatasets {
                name,
                search_dir,
                cachefile,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    #[allow(clippy::too_many_arguments)]
    pub fn list_objects(
        &self,
        name: String,
        objset_id: u64,
        after: Option<u64>,
        limit: u32,
        type_filter: Option<String>,
        search_dir: Option<String>,
        cachefile: Option<String>,
    ) -> Result<ObjectListResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::ListObjects {
                name,
                objset_id,
                after,
                limit,
                type_filter,
                search_dir,
                cachefile,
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
        search_dir: Option<String>,
        cachefile: Option<String>,
    ) -> Result<ObjectDetailResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetObject {
                name,
                objset_id,
                obj_id,
                search_dir,
                cachefile,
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
        search_dir: Option<String>,
        cachefile: Option<String>,
    ) -> Result<PathResolveResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::ResolvePath {
                name,
                objset_id,
                path,
                search_dir,
                cachefile,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    #[allow(clippy::too_many_arguments)]
    pub fn get_object_blocks(
        &self,
        name: String,
        objset_id: u64,
        obj_id: u64,
        parent: Option<(u8, u64)>,
        offset: u32,
        limit: u32,
        include_holes: bool,
        search_dir: Option<String>,
        cachefile: Option<String>,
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
                search_dir,
                cachefile,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn read_object_block(
        &self,
        name: String,
        params: ReadObjectBlockParams,
        search_dir: Option<String>,
        cachefile: Option<String>,
    ) -> Result<BlockReadResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::ReadObjectBlock {
                name,
                params,
                search_dir,
                cachefile,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn read_dva_block(
        &self,
        name: String,
        params: ReadDvaBlockParams,
        search_dir: Option<String>,
        cachefile: Option<String>,
    ) -> Result<BlockReadResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::ReadDvaBlock {
                name,
                params,
                search_dir,
                cachefile,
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
        search_dir: Option<String>,
        cachefile: Option<String>,
    ) -> Result<VdevMetaslabsResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetVdevMetaslabs {
                name,
                vdev_id,
                search_dir,
                cachefile,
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
        search_dir: Option<String>,
        cachefile: Option<String>,
    ) -> Result<MetaslabSpacemapResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetMetaslabSpacemap {
                name,
                vdev_id,
                ms_id,
                params,
                search_dir,
                cachefile,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn get_log_spacemaps(
        &self,
        name: String,
        search_dir: Option<String>,
        cachefile: Option<String>,
    ) -> Result<PoolLogSpacemapsResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetLogSpacemaps {
                name,
                search_dir,
                cachefile,
                reply,
            })
            .map_err(|_| ZpoolError::WorkerClosed)?;
        rx.recv().map_err(|_| ZpoolError::WorkerClosed)?
    }

    pub fn get_log_spacemap_entries(
        &self,
        name: String,
        sm_obj: u64,
        params: SpacemapQueryParams,
        search_dir: Option<String>,
        cachefile: Option<String>,
    ) -> Result<LogSpacemapEntriesResponse, ZpoolError> {
        let (reply, rx) = mpsc::channel();
        self.tx
            .send(WorkerCmd::GetLogSpacemapEntries {
                name,
                sm_obj,
                params,
                search_dir,
                cachefile,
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

    fn list_pools(
        &self,
        extra_search_dir: Option<&str>,
        extra_cachefile: Option<&str>,
    ) -> Result<PoolListResponse, ZpoolError> {
        let mut by_name: HashMap<String, DiscoveredPool> = HashMap::new();

        // 1. Scan configured image directories (and immediate subdirectories).
        for dir in self.expand_image_dirs() {
            if let Some(dir_str) = dir.to_str() {
                if let Ok(val) = discover_pools_raw(Some(dir_str), None) {
                    self.merge_discovered(&mut by_name, val, "image_dir", Some(dir_str), None);
                }
            }
        }

        // 2. Scan optional extra search_dir (validated against allowed roots).
        if let Some(dir) = extra_search_dir.filter(|s| !s.is_empty()) {
            let valid = self.validate_path(dir)?;
            let dir_str = valid.to_string_lossy().into_owned();
            let val = discover_pools_raw(Some(&dir_str), None)?;
            self.merge_discovered(&mut by_name, val, "image_dir", Some(&dir_str), None);
        }

        // 3. Scan configured or requested cachefile.
        let cachefile_owned: Option<String> = if let Some(cf) =
            extra_cachefile.filter(|s| !s.is_empty())
        {
            let valid = self.validate_path(cf)?;
            Some(valid.to_string_lossy().into_owned())
        } else if let Some(cf) = &self.config.cachefile {
            if cf.exists() {
                Some(cf.to_string_lossy().into_owned())
            } else {
                None
            }
        } else {
            None
        };

        if let Some(cf_str) = cachefile_owned.as_deref() {
            if let Ok(val) = discover_pools_raw(None, Some(cf_str)) {
                self.merge_discovered(&mut by_name, val, "cachefile", None, Some(cf_str));
            }
        }

        // 4. Ensure any already-open pools are included and marked open.
        for (name, session) in &self.sessions {
            if let Some(entry) = by_name.get_mut(name) {
                entry.is_open = true;
            } else if let Ok(summary) = session.spa.summary() {
                by_name.insert(
                    name.clone(),
                    DiscoveredPool {
                        name: summary.name,
                        guid: summary.guid,
                        guid_hex: summary.guid_hex,
                        state: summary.state,
                        state_name: summary.state_name,
                        version: Some(summary.version),
                        txg: Some(summary.uberblock.txg),
                        source: "open".to_string(),
                        search_dir: session.search_dir.clone(),
                        cachefile: session.cachefile.clone(),
                        is_open: true,
                        config: summary.config,
                    },
                );
            }
        }

        let mut pools: Vec<DiscoveredPool> = by_name.into_values().collect();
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

    fn merge_discovered(
        &self,
        out: &mut HashMap<String, DiscoveredPool>,
        raw: Value,
        source: &str,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) {
        let Some(map) = raw.as_object() else {
            return;
        };
        for (pool_name, cfg) in map {
            let guid_str = cfg
                .get("pool_guid")
                .and_then(|v| v.as_str())
                .unwrap_or("0")
                .to_string();
            let guid_num = guid_str.parse::<u64>().unwrap_or(0);
            let state = cfg
                .get("state")
                .and_then(|v| v.as_str())
                .and_then(|s| s.parse::<u64>().ok())
                .unwrap_or(0);
            let version = cfg
                .get("version")
                .and_then(|v| v.as_str())
                .map(|s| s.to_string());
            let txg = cfg
                .get("txg")
                .and_then(|v| v.as_str())
                .map(|s| s.to_string());

            out.insert(
                pool_name.clone(),
                DiscoveredPool {
                    name: pool_name.clone(),
                    guid: guid_str,
                    guid_hex: format!("0x{guid_num:016x}"),
                    state,
                    state_name: pool_state_name(state).to_string(),
                    version,
                    txg,
                    source: source.to_string(),
                    search_dir: search_dir.map(|s| s.to_string()),
                    cachefile: cachefile.map(|s| s.to_string()),
                    is_open: self.sessions.contains_key(pool_name),
                    config: cfg.clone(),
                },
            );
        }
    }

    fn ensure_open(
        &mut self,
        name: &str,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<&OpenSession, ZpoolError> {
        if self.sessions.contains_key(name) {
            return Ok(self.sessions.get(name).unwrap());
        }

        // Validate explicit search_dir or cachefile if given.
        let validated_dir = match search_dir.filter(|s| !s.is_empty()) {
            Some(dir) => Some(self.validate_path(dir)?.to_string_lossy().into_owned()),
            None => None,
        };
        let validated_cache = match cachefile.filter(|s| !s.is_empty()) {
            Some(cf) => Some(self.validate_path(cf)?.to_string_lossy().into_owned()),
            None => None,
        };

        if validated_dir.is_some() || validated_cache.is_some() {
            let spa = SpaHandle::open(name, validated_dir.as_deref(), validated_cache.as_deref())?;
            self.sessions.insert(
                name.to_string(),
                OpenSession {
                    spa,
                    search_dir: validated_dir,
                    cachefile: validated_cache,
                },
            );
            return Ok(self.sessions.get(name).unwrap());
        }

        // Try configured image directories (and immediate subdirectories) first.
        let mut last_err: Option<ZpoolError> = None;
        for dir in self.expand_image_dirs() {
            let dir_str = dir.to_string_lossy().into_owned();
            match SpaHandle::open(name, Some(&dir_str), None) {
                Ok(spa) => {
                    self.sessions.insert(
                        name.to_string(),
                        OpenSession {
                            spa,
                            search_dir: Some(dir_str),
                            cachefile: None,
                        },
                    );
                    return Ok(self.sessions.get(name).unwrap());
                }
                Err(e) => last_err = Some(e),
            }
        }

        // Try configured cachefile if present.
        if let Some(cf) = &self.config.cachefile {
            if cf.exists() {
                let cf_str = cf.to_string_lossy().into_owned();
                match SpaHandle::open(name, None, Some(&cf_str)) {
                    Ok(spa) => {
                        self.sessions.insert(
                            name.to_string(),
                            OpenSession {
                                spa,
                                search_dir: None,
                                cachefile: Some(cf_str),
                            },
                        );
                        return Ok(self.sessions.get(name).unwrap());
                    }
                    Err(e) => last_err = Some(e),
                }
            }
        }

        // Finally, if host devices are allowed, try default spa_open directly.
        if self.config.allow_host_devices {
            match SpaHandle::open(name, None, None) {
                Ok(spa) => {
                    self.sessions.insert(
                        name.to_string(),
                        OpenSession {
                            spa,
                            search_dir: None,
                            cachefile: None,
                        },
                    );
                    return Ok(self.sessions.get(name).unwrap());
                }
                Err(e) => last_err = Some(e),
            }
        }

        Err(last_err.unwrap_or_else(|| ZpoolError::PoolNotFound {
            pool: name.to_string(),
            message: "pool not found in configured image directories or cachefile".to_string(),
        }))
    }

    fn open_pool(
        &mut self,
        name: &str,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<PoolSummary, ZpoolError> {
        let session = self.ensure_open(name, search_dir, cachefile)?;
        session.spa.summary()
    }

    fn get_summary(
        &mut self,
        name: &str,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<PoolSummary, ZpoolError> {
        let session = self.ensure_open(name, search_dir, cachefile)?;
        session.spa.summary()
    }

    fn get_vdevs(
        &mut self,
        name: &str,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<VdevTreeResponse, ZpoolError> {
        let session = self.ensure_open(name, search_dir, cachefile)?;
        session.spa.vdev_tree()
    }

    fn get_datasets(
        &mut self,
        name: &str,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<PoolDatasetsResponse, ZpoolError> {
        let session = self.ensure_open(name, search_dir, cachefile)?;
        session.spa.datasets()
    }

    #[allow(clippy::too_many_arguments)]
    fn list_objects(
        &mut self,
        name: &str,
        objset_id: u64,
        after: Option<u64>,
        limit: u32,
        type_filter: Option<&str>,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<ObjectListResponse, ZpoolError> {
        let session = self.ensure_open(name, search_dir, cachefile)?;
        session
            .spa
            .list_objects(objset_id, after, limit, type_filter)
    }

    fn get_object(
        &mut self,
        name: &str,
        objset_id: u64,
        obj_id: u64,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<ObjectDetailResponse, ZpoolError> {
        let session = self.ensure_open(name, search_dir, cachefile)?;
        session.spa.get_object(objset_id, obj_id)
    }

    fn resolve_path(
        &mut self,
        name: &str,
        objset_id: u64,
        path: &str,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<PathResolveResponse, ZpoolError> {
        let session = self.ensure_open(name, search_dir, cachefile)?;
        session.spa.resolve_path(objset_id, path)
    }

    #[allow(clippy::too_many_arguments)]
    fn get_object_blocks(
        &mut self,
        name: &str,
        objset_id: u64,
        obj_id: u64,
        parent: Option<(u8, u64)>,
        offset: u32,
        limit: u32,
        include_holes: bool,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<ObjectBlocksResponse, ZpoolError> {
        let session = self.ensure_open(name, search_dir, cachefile)?;
        session
            .spa
            .get_object_blocks(objset_id, obj_id, parent, offset, limit, include_holes)
    }

    fn read_object_block(
        &mut self,
        name: &str,
        params: &ReadObjectBlockParams,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<BlockReadResponse, ZpoolError> {
        let session = self.ensure_open(name, search_dir, cachefile)?;
        session.spa.read_object_block(params)
    }

    fn read_dva_block(
        &mut self,
        name: &str,
        params: &ReadDvaBlockParams,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<BlockReadResponse, ZpoolError> {
        let session = self.ensure_open(name, search_dir, cachefile)?;
        session.spa.read_dva_block(params)
    }

    fn read_labels(&self, raw_path: &str) -> Result<LabelInspection, ZpoolError> {
        let valid_path = self.validate_path(raw_path)?;
        let path_str = valid_path.to_string_lossy().into_owned();
        read_labels_raw(&path_str)
    }

    fn get_vdev_metaslabs(
        &mut self,
        name: &str,
        vdev_id: u64,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<VdevMetaslabsResponse, ZpoolError> {
        let session = self.ensure_open(name, search_dir, cachefile)?;
        session.spa.vdev_metaslabs(vdev_id)
    }

    fn get_metaslab_spacemap(
        &mut self,
        name: &str,
        vdev_id: u64,
        ms_id: u64,
        params: &SpacemapQueryParams,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<MetaslabSpacemapResponse, ZpoolError> {
        let session = self.ensure_open(name, search_dir, cachefile)?;
        session.spa.metaslab_spacemap(vdev_id, ms_id, params)
    }

    fn get_log_spacemaps(
        &mut self,
        name: &str,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<PoolLogSpacemapsResponse, ZpoolError> {
        let session = self.ensure_open(name, search_dir, cachefile)?;
        session.spa.log_spacemaps()
    }

    fn get_log_spacemap_entries(
        &mut self,
        name: &str,
        sm_obj: u64,
        params: &SpacemapQueryParams,
        search_dir: Option<&str>,
        cachefile: Option<&str>,
    ) -> Result<LogSpacemapEntriesResponse, ZpoolError> {
        let session = self.ensure_open(name, search_dir, cachefile)?;
        session.spa.log_spacemap_entries(sm_obj, params)
    }
}
