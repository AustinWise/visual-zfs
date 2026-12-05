mod api;

use std::net::{IpAddr, Ipv4Addr, SocketAddr};
use std::path::PathBuf;
use std::sync::Arc;

use clap::Parser;
use dropshot::{
    ClientErrorStatusCode, ConfigDropshot, ConfigLogging, ConfigLoggingIfExists,
    ConfigLoggingLevel, ErrorStatusCode, HttpError, HttpResponseOk, Path, Query, RequestContext,
    ServerBuilder, TypedBody,
};
use zpool_core::{
     BlockReadResponse, DEFAULT_ARC_MAX_BYTES, LabelInspection, LogSpacemapEntriesResponse,
    MetaslabSpacemapResponse, ObjectBlocksResponse, ObjectDetailResponse, ObjectListResponse,
    PathResolveResponse, PoolDatasetsResponse, PoolListResponse, PoolLogSpacemapsResponse,
    PoolManager, PoolManagerConfig, PoolSummary, ReadDvaBlockParams, ReadObjectBlockParams,
    SpacemapQueryParams, VdevMetaslabsResponse, VdevTreeResponse, ZpoolError, parse_checksum_str,
    parse_object_id, parse_u64_flexible, parse_zdb_block_spec,
};

use crate::api::{
    BlockReadBody, ClosePoolResponse, HealthResponse, LabelsQuery, ListObjectsQuery,
    LogSpacemapPath, LogSpacemapQuery, MetaslabPath, MetaslabSpacemapQuery, ObjectBlocksQuery,
    ObjectPath, ObjsetPath, OpenPoolBody, PoolPath, PoolSourceQuery, ResolvePathQuery, VdevPath,
    VisualZfsApi, openapi_json, visual_zfs_api_mod,
};

#[derive(Clone)]
struct AppState {
    manager: Arc<PoolManager>,
}

enum ServerImpl {}

fn zpool_err_to_http(err: ZpoolError) -> HttpError {
    let message = err.to_string();
    match &err {
        ZpoolError::InvalidInput(_) => {
            HttpError::for_bad_request(Some("InvalidInput".to_string()), message)
        }
        ZpoolError::PoolNotFound { .. } | ZpoolError::NotFound { .. } => {
            HttpError::for_not_found(Some("NotFound".to_string()), message)
        }
        ZpoolError::PathNotAllowed(_) | ZpoolError::PermissionDenied { .. } => {
            HttpError::for_client_error(
                Some("Forbidden".to_string()),
                ClientErrorStatusCode::FORBIDDEN,
                message,
            )
        }
        ZpoolError::InitFailed(_)
        | ZpoolError::Zpool { .. }
        | ZpoolError::JsonParse(_)
        | ZpoolError::WorkerClosed => HttpError {
            status_code: ErrorStatusCode::INTERNAL_SERVER_ERROR,
            error_code: Some("InternalError".to_string()),
            external_message: message.clone(),
            internal_message: message,
            headers: None,
        },
    }
}

async fn run_blocking<T, F>(f: F) -> Result<T, HttpError>
where
    T: Send + 'static,
    F: FnOnce() -> Result<T, ZpoolError> + Send + 'static,
{
    tokio::task::spawn_blocking(f)
        .await
        .map_err(|join_err| {
            let msg = format!("blocking task failed: {join_err}");
            HttpError {
                status_code: ErrorStatusCode::INTERNAL_SERVER_ERROR,
                error_code: Some("InternalError".to_string()),
                external_message: msg.clone(),
                internal_message: msg,
                headers: None,
            }
        })?
        .map_err(zpool_err_to_http)
}

fn parse_opt_u64(raw: Option<&str>, field: &str) -> Result<Option<u64>, HttpError> {
    match raw.map(str::trim).filter(|s| !s.is_empty()) {
        Some(s) => s.parse::<u64>().map(Some).map_err(|_| {
            zpool_err_to_http(ZpoolError::InvalidInput(format!("invalid {field} '{s}'")))
        }),
        None => Ok(None),
    }
}

fn build_metaslab_spacemap_params(
    query: &MetaslabSpacemapQuery,
) -> Result<SpacemapQueryParams, HttpError> {
    Ok(SpacemapQueryParams {
        offset: query.offset.unwrap_or(0),
        limit: query.limit.unwrap_or(200),
        op: query.op.clone(),
        txg: parse_opt_u64(query.txg.as_deref(), "txg")?,
        min_txg: parse_opt_u64(query.min_txg.as_deref(), "min_txg")?,
        max_txg: parse_opt_u64(query.max_txg.as_deref(), "max_txg")?,
        load_range_tree: query.include_range_tree.unwrap_or(true),
        vdev_filter: None,
        ms_filter: None,
        only_valid: false,
    })
}

fn build_log_spacemap_params(query: &LogSpacemapQuery) -> Result<SpacemapQueryParams, HttpError> {
    Ok(SpacemapQueryParams {
        offset: query.offset.unwrap_or(0),
        limit: query.limit.unwrap_or(200),
        op: query.op.clone(),
        txg: parse_opt_u64(query.txg.as_deref(), "txg")?,
        min_txg: parse_opt_u64(query.min_txg.as_deref(), "min_txg")?,
        max_txg: parse_opt_u64(query.max_txg.as_deref(), "max_txg")?,
        load_range_tree: false,
        vdev_filter: parse_opt_u64(query.vdev_id.as_deref(), "vdev_id")?,
        ms_filter: parse_opt_u64(query.metaslab_id.as_deref(), "metaslab_id")?,
        only_valid: query.only_valid.unwrap_or(false),
    })
}

impl VisualZfsApi for ServerImpl {
    type Context = AppState;

    async fn healthz(
        _rqctx: RequestContext<Self::Context>,
    ) -> Result<HttpResponseOk<HealthResponse>, HttpError> {
        Ok(HttpResponseOk(HealthResponse {
            status: "ok".to_string(),
        }))
    }

    async fn list_pools(
        rqctx: RequestContext<Self::Context>,
        query: Query<PoolSourceQuery>,
    ) -> Result<HttpResponseOk<PoolListResponse>, HttpError> {
        let query = query.into_inner();
        let manager = Arc::clone(&rqctx.context().manager);
        let res =
            run_blocking(move || manager.list_pools(query.search_dir, query.cachefile)).await?;
        Ok(HttpResponseOk(res))
    }

    async fn open_pool(
        rqctx: RequestContext<Self::Context>,
        body: TypedBody<OpenPoolBody>,
    ) -> Result<HttpResponseOk<PoolSummary>, HttpError> {
        let body = body.into_inner();
        let manager = Arc::clone(&rqctx.context().manager);
        let res =
            run_blocking(move || manager.open_pool(body.name, body.search_dir, body.cachefile))
                .await?;
        Ok(HttpResponseOk(res))
    }

    async fn close_pool(
        rqctx: RequestContext<Self::Context>,
        path: Path<PoolPath>,
    ) -> Result<HttpResponseOk<ClosePoolResponse>, HttpError> {
        let pool = path.into_inner().pool;
        let manager = Arc::clone(&rqctx.context().manager);
        let pool_clone = pool.clone();
        let closed = run_blocking(move || manager.close_pool(pool_clone)).await?;
        Ok(HttpResponseOk(ClosePoolResponse { pool, closed }))
    }

    async fn get_pool_summary(
        rqctx: RequestContext<Self::Context>,
        path: Path<PoolPath>,
        query: Query<PoolSourceQuery>,
    ) -> Result<HttpResponseOk<PoolSummary>, HttpError> {
        let pool = path.into_inner().pool;
        let query = query.into_inner();
        let manager = Arc::clone(&rqctx.context().manager);
        let res = run_blocking(move || manager.get_summary(pool, query.search_dir, query.cachefile))
            .await?;
        Ok(HttpResponseOk(res))
    }

    async fn get_pool_vdevs(
        rqctx: RequestContext<Self::Context>,
        path: Path<PoolPath>,
        query: Query<PoolSourceQuery>,
    ) -> Result<HttpResponseOk<VdevTreeResponse>, HttpError> {
        let pool = path.into_inner().pool;
        let query = query.into_inner();
        let manager = Arc::clone(&rqctx.context().manager);
        let res =
            run_blocking(move || manager.get_vdevs(pool, query.search_dir, query.cachefile)).await?;
        Ok(HttpResponseOk(res))
    }

    async fn get_pool_datasets(
        rqctx: RequestContext<Self::Context>,
        path: Path<PoolPath>,
        query: Query<PoolSourceQuery>,
    ) -> Result<HttpResponseOk<PoolDatasetsResponse>, HttpError> {
        let pool = path.into_inner().pool;
        let query = query.into_inner();
        let manager = Arc::clone(&rqctx.context().manager);
        let res = run_blocking(move || manager.get_datasets(pool, query.search_dir, query.cachefile))
            .await?;
        Ok(HttpResponseOk(res))
    }

    async fn list_objset_objects(
        rqctx: RequestContext<Self::Context>,
        path: Path<ObjsetPath>,
        query: Query<ListObjectsQuery>,
    ) -> Result<HttpResponseOk<ObjectListResponse>, HttpError> {
        let ObjsetPath {
            pool,
            objset_id: objset_id_str,
        } = path.into_inner();
        let query = query.into_inner();

        let objset_id = objset_id_str.trim().parse::<u64>().map_err(|_| {
            zpool_err_to_http(ZpoolError::InvalidInput(format!(
                "invalid objset_id '{objset_id_str}'"
            )))
        })?;
        let after = match query
            .after
            .as_deref()
            .map(str::trim)
            .filter(|s| !s.is_empty())
        {
            Some(raw) => Some(raw.parse::<u64>().map_err(|_| {
                zpool_err_to_http(ZpoolError::InvalidInput(format!(
                    "invalid cursor 'after={raw}'"
                )))
            })?),
            None => None,
        };
        let limit = query.limit.unwrap_or(100);
        let manager = Arc::clone(&rqctx.context().manager);
        let res = run_blocking(move || {
            manager.list_objects(
                pool,
                objset_id,
                after,
                limit,
                query.obj_type,
                query.search_dir,
                query.cachefile,
            )
        })
        .await?;
        Ok(HttpResponseOk(res))
    }

    async fn get_objset_object(
        rqctx: RequestContext<Self::Context>,
        path: Path<ObjectPath>,
        query: Query<PoolSourceQuery>,
    ) -> Result<HttpResponseOk<ObjectDetailResponse>, HttpError> {
        let ObjectPath {
            pool,
            objset_id: objset_id_str,
            obj_id: obj_id_str,
        } = path.into_inner();
        let query = query.into_inner();

        let objset_id = objset_id_str.trim().parse::<u64>().map_err(|_| {
            zpool_err_to_http(ZpoolError::InvalidInput(format!(
                "invalid objset_id '{objset_id_str}'"
            )))
        })?;
        let obj_id = parse_object_id(&obj_id_str).map_err(zpool_err_to_http)?;
        let manager = Arc::clone(&rqctx.context().manager);
        let res = run_blocking(move || {
            manager.get_object(pool, objset_id, obj_id, query.search_dir, query.cachefile)
        })
        .await?;
        Ok(HttpResponseOk(res))
    }

    async fn get_objset_object_blocks(
        rqctx: RequestContext<Self::Context>,
        path: Path<ObjectPath>,
        query: Query<ObjectBlocksQuery>,
    ) -> Result<HttpResponseOk<ObjectBlocksResponse>, HttpError> {
        let ObjectPath {
            pool,
            objset_id: objset_id_str,
            obj_id: obj_id_str,
        } = path.into_inner();
        let query = query.into_inner();

        let objset_id = objset_id_str.trim().parse::<u64>().map_err(|_| {
            zpool_err_to_http(ZpoolError::InvalidInput(format!(
                "invalid objset_id '{objset_id_str}'"
            )))
        })?;
        let obj_id = parse_object_id(&obj_id_str).map_err(zpool_err_to_http)?;
        let parent = match (query.level, query.blkid.as_deref()) {
            (Some(lvl), Some(bid_str)) => {
                let bid = bid_str.trim().parse::<u64>().map_err(|_| {
                    zpool_err_to_http(ZpoolError::InvalidInput(format!(
                        "invalid blkid '{bid_str}'"
                    )))
                })?;
                Some((lvl, bid))
            }
            (Some(lvl), None) => Some((lvl, 0)),
            (None, Some(_)) => {
                return Err(zpool_err_to_http(ZpoolError::InvalidInput(
                    "query parameter 'blkid' requires 'level'".to_string(),
                )));
            }
            (None, None) => None,
        };
        let offset = query.offset.unwrap_or(0);
        let limit = query.limit.unwrap_or(256);
        let include_holes = query.include_holes.unwrap_or(false);

        let manager = Arc::clone(&rqctx.context().manager);
        let res = run_blocking(move || {
            manager.get_object_blocks(
                pool,
                objset_id,
                obj_id,
                parent,
                offset,
                limit,
                include_holes,
                query.search_dir,
                query.cachefile,
            )
        })
        .await?;
        Ok(HttpResponseOk(res))
    }

    async fn resolve_objset_path(
        rqctx: RequestContext<Self::Context>,
        path: Path<ObjsetPath>,
        query: Query<ResolvePathQuery>,
    ) -> Result<HttpResponseOk<PathResolveResponse>, HttpError> {
        let ObjsetPath {
            pool,
            objset_id: objset_id_str,
        } = path.into_inner();
        let query = query.into_inner();

        let objset_id = objset_id_str.trim().parse::<u64>().map_err(|_| {
            zpool_err_to_http(ZpoolError::InvalidInput(format!(
                "invalid objset_id '{objset_id_str}'"
            )))
        })?;
        let manager = Arc::clone(&rqctx.context().manager);
        let res = run_blocking(move || {
            manager.resolve_path(
                pool,
                objset_id,
                query.path,
                query.search_dir,
                query.cachefile,
            )
        })
        .await?;
        Ok(HttpResponseOk(res))
    }

    async fn read_pool_block(
        rqctx: RequestContext<Self::Context>,
        path: Path<PoolPath>,
        body: TypedBody<BlockReadBody>,
    ) -> Result<HttpResponseOk<BlockReadResponse>, HttpError> {
        let pool = path.into_inner().pool;
        let body = body.into_inner();

        let view_offset = match body
            .view_offset
            .as_deref()
            .map(str::trim)
            .filter(|s| !s.is_empty())
        {
            Some(raw) => parse_u64_flexible(raw, false).map_err(zpool_err_to_http)?,
            None => 0,
        };
        let view_len = body.view_len.unwrap_or(64 * 1024);
        let manager = Arc::clone(&rqctx.context().manager);

        if let (Some(os_str), Some(obj_str)) =
            (body.objset_id.as_deref(), body.object_id.as_deref())
        {
            let objset_id = os_str.trim().parse::<u64>().map_err(|_| {
                zpool_err_to_http(ZpoolError::InvalidInput(format!(
                    "invalid objset_id '{os_str}'"
                )))
            })?;
            let obj_id = parse_object_id(obj_str).map_err(zpool_err_to_http)?;
            let blkid = match body
                .blkid
                .as_deref()
                .map(str::trim)
                .filter(|s| !s.is_empty())
            {
                Some(raw) => parse_u64_flexible(raw, false).map_err(zpool_err_to_http)?,
                None => 0,
            };
            let params = ReadObjectBlockParams {
                objset_id,
                obj_id,
                is_spill: body.is_spill.unwrap_or(false),
                level: body.level.unwrap_or(0),
                blkid,
                parse_indirect: body.parse_indirect.unwrap_or(false),
                view_offset,
                view_len,
            };
            let res = run_blocking(move || {
                manager.read_object_block(pool, params, body.search_dir, body.cachefile)
            })
            .await?;
            return Ok(HttpResponseOk(res));
        }

        let mut params = if let Some(spec) = body
            .spec
            .as_deref()
            .map(str::trim)
            .filter(|s| !s.is_empty())
        {
            parse_zdb_block_spec(spec).map_err(zpool_err_to_http)?
        } else {
            let vdev_str = body
                .vdev
                .as_deref()
                .map(str::trim)
                .filter(|s| !s.is_empty())
                .ok_or_else(|| {
                    zpool_err_to_http(ZpoolError::InvalidInput(
                        "provide either (objset_id + object_id), spec, or (vdev + offset + psize)"
                            .to_string(),
                    ))
                })?;
            let offset_str = body
                .offset
                .as_deref()
                .map(str::trim)
                .filter(|s| !s.is_empty())
                .ok_or_else(|| {
                    zpool_err_to_http(ZpoolError::InvalidInput("missing 'offset'".to_string()))
                })?;
            let psize_str = body
                .psize
                .as_deref()
                .map(str::trim)
                .filter(|s| !s.is_empty())
                .ok_or_else(|| {
                    zpool_err_to_http(ZpoolError::InvalidInput("missing 'psize'".to_string()))
                })?;

            let offset = parse_u64_flexible(offset_str, false).map_err(zpool_err_to_http)?;
            let psize = parse_u64_flexible(psize_str, false).map_err(zpool_err_to_http)?;
            let lsize = match body
                .lsize
                .as_deref()
                .map(str::trim)
                .filter(|s| !s.is_empty())
            {
                Some(raw) => parse_u64_flexible(raw, false).map_err(zpool_err_to_http)?,
                None => psize,
            };

            ReadDvaBlockParams {
                vdev_spec: Some(vdev_str.to_string()),
                vdev_id: vdev_str.parse::<u64>().unwrap_or(0),
                offset,
                psize,
                lsize,
                decompress: false,
                verify_checksum: false,
                parse_indirect: false,
                compress_id: None,
                checksum_id: None,
                expected_cksum: None,
                byteorder_le: cfg!(target_endian = "little"),
                is_gang: false,
                view_offset: 0,
                view_len: 0,
            }
        };

        if let Some(d) = body.decompress {
            params.decompress = d;
        }
        if let Some(v) = body.verify_checksum {
            params.verify_checksum = v;
        }
        if let Some(p) = body.parse_indirect {
            params.parse_indirect = p;
        }
        if let Some(cid) = body.compress_id {
            params.compress_id = Some(cid);
        }
        if let Some(kid) = body.checksum_id {
            params.checksum_id = Some(kid);
        }
        if let Some(raw_ck) = body
            .expected_checksum
            .as_deref()
            .map(str::trim)
            .filter(|s| !s.is_empty())
        {
            params.expected_cksum = Some(parse_checksum_str(raw_ck).map_err(zpool_err_to_http)?);
        }
        if let Some(bo) = body.byteorder.as_deref() {
            params.byteorder_le = !bo.eq_ignore_ascii_case("BE");
        }
        if let Some(g) = body.is_gang {
            params.is_gang = g;
        }
        params.view_offset = view_offset;
        params.view_len = view_len;

        let res = run_blocking(move || {
            manager.read_dva_block(pool, params, body.search_dir, body.cachefile)
        })
        .await?;
        Ok(HttpResponseOk(res))
    }

    async fn get_vdev_metaslabs(
        rqctx: RequestContext<Self::Context>,
        path: Path<VdevPath>,
        query: Query<PoolSourceQuery>,
    ) -> Result<HttpResponseOk<VdevMetaslabsResponse>, HttpError> {
        let VdevPath {
            pool,
            vdev_id: vdev_id_str,
        } = path.into_inner();
        let query = query.into_inner();

        let vdev_id = vdev_id_str.trim().parse::<u64>().map_err(|_| {
            zpool_err_to_http(ZpoolError::InvalidInput(format!(
                "invalid vdev_id '{vdev_id_str}'"
            )))
        })?;
        let manager = Arc::clone(&rqctx.context().manager);
        let res = run_blocking(move || {
            manager.get_vdev_metaslabs(pool, vdev_id, query.search_dir, query.cachefile)
        })
        .await?;
        Ok(HttpResponseOk(res))
    }

    async fn get_metaslab_spacemap(
        rqctx: RequestContext<Self::Context>,
        path: Path<MetaslabPath>,
        query: Query<MetaslabSpacemapQuery>,
    ) -> Result<HttpResponseOk<MetaslabSpacemapResponse>, HttpError> {
        let MetaslabPath {
            pool,
            vdev_id: vdev_id_str,
            ms_id: ms_id_str,
        } = path.into_inner();
        let query = query.into_inner();

        let vdev_id = vdev_id_str.trim().parse::<u64>().map_err(|_| {
            zpool_err_to_http(ZpoolError::InvalidInput(format!(
                "invalid vdev_id '{vdev_id_str}'"
            )))
        })?;
        let ms_id = ms_id_str.trim().parse::<u64>().map_err(|_| {
            zpool_err_to_http(ZpoolError::InvalidInput(format!(
                "invalid ms_id '{ms_id_str}'"
            )))
        })?;
        let params = build_metaslab_spacemap_params(&query)?;
        let manager = Arc::clone(&rqctx.context().manager);
        let res = run_blocking(move || {
            manager.get_metaslab_spacemap(
                pool,
                vdev_id,
                ms_id,
                params,
                query.search_dir,
                query.cachefile,
            )
        })
        .await?;
        Ok(HttpResponseOk(res))
    }

    async fn get_pool_log_spacemaps(
        rqctx: RequestContext<Self::Context>,
        path: Path<PoolPath>,
        query: Query<PoolSourceQuery>,
    ) -> Result<HttpResponseOk<PoolLogSpacemapsResponse>, HttpError> {
        let pool = path.into_inner().pool;
        let query = query.into_inner();
        let manager = Arc::clone(&rqctx.context().manager);
        let res =
            run_blocking(move || manager.get_log_spacemaps(pool, query.search_dir, query.cachefile))
                .await?;
        Ok(HttpResponseOk(res))
    }

    async fn get_log_spacemap_entries(
        rqctx: RequestContext<Self::Context>,
        path: Path<LogSpacemapPath>,
        query: Query<LogSpacemapQuery>,
    ) -> Result<HttpResponseOk<LogSpacemapEntriesResponse>, HttpError> {
        let LogSpacemapPath {
            pool,
            sm_obj: sm_obj_str,
        } = path.into_inner();
        let query = query.into_inner();

        let sm_obj = sm_obj_str.trim().parse::<u64>().map_err(|_| {
            zpool_err_to_http(ZpoolError::InvalidInput(format!(
                "invalid log space map object '{sm_obj_str}'"
            )))
        })?;
        let params = build_log_spacemap_params(&query)?;
        let manager = Arc::clone(&rqctx.context().manager);
        let res = run_blocking(move || {
            manager.get_log_spacemap_entries(pool, sm_obj, params, query.search_dir, query.cachefile)
        })
        .await?;
        Ok(HttpResponseOk(res))
    }

    async fn get_labels(
        rqctx: RequestContext<Self::Context>,
        query: Query<LabelsQuery>,
    ) -> Result<HttpResponseOk<LabelInspection>, HttpError> {
        let query = query.into_inner();
        let manager = Arc::clone(&rqctx.context().manager);
        let res = run_blocking(move || manager.read_labels(query.path)).await?;
        Ok(HttpResponseOk(res))
    }
}

#[derive(Debug, Parser)]
#[command(name = "visual-zfs-server", about = "HTTP API server for Visual ZFS")]
struct Cli {
    /// Full socket address to listen on (overrides --host, --port, HOST, and PORT)
    #[arg(long, value_name = "ADDR")]
    bind: Option<SocketAddr>,

    /// IP address to bind to (falls back to HOST env var, then 127.0.0.1)
    #[arg(long, value_name = "IP")]
    host: Option<IpAddr>,

    /// TCP port to listen on (falls back to PORT env var, then 3000)
    #[arg(long, value_name = "PORT")]
    port: Option<u16>,

    /// Maximum ARC size in MiB for libzpool
    #[arg(long, value_name = "MIB")]
    arc_max_mb: Option<u64>,

    /// Directories containing pool image files (can be specified multiple times)
    #[arg(long = "image-dir", value_name = "DIR")]
    image_dirs: Vec<PathBuf>,

    /// Path to a ZFS cachefile
    #[arg(long, value_name = "PATH")]
    cachefile: Option<PathBuf>,

    /// Allow opening pools from host device paths outside image directories
    #[arg(long)]
    allow_host_devices: bool,

    /// Write the generated OpenAPI 3.0.3 JSON specification to PATH and exit
    #[arg(long, value_name = "PATH")]
    write_openapi: Option<PathBuf>,

    /// Print the generated OpenAPI 3.0.3 JSON specification to stdout and exit
    #[arg(long)]
    print_openapi: bool,
}

fn resolve_bind_addr(cli: &Cli) -> SocketAddr {
    if let Some(bind) = cli.bind {
        return bind;
    }

    let host = cli.host.unwrap_or_else(|| {
        std::env::var("HOST")
            .ok()
            .map(|v| v.trim().to_string())
            .filter(|v| !v.is_empty())
            .map(|v| {
                v.parse::<IpAddr>()
                    .unwrap_or_else(|e| panic!("invalid HOST environment variable '{v}': {e}"))
            })
            .unwrap_or(IpAddr::V4(Ipv4Addr::LOCALHOST))
    });

    let port = cli.port.unwrap_or_else(|| {
        std::env::var("PORT")
            .ok()
            .map(|v| v.trim().to_string())
            .filter(|v| !v.is_empty())
            .map(|v| {
                v.parse::<u16>()
                    .unwrap_or_else(|e| panic!("invalid PORT environment variable '{v}': {e}"))
            })
            .unwrap_or(3000)
    });

    SocketAddr::new(host, port)
}

fn resolve_log_level() -> ConfigLoggingLevel {
    match std::env::var("RUST_LOG")
        .ok()
        .map(|s| s.trim().to_ascii_lowercase())
        .as_deref()
    {
        Some(v) if v.contains("trace") => ConfigLoggingLevel::Trace,
        Some(v) if v.contains("debug") => ConfigLoggingLevel::Debug,
        Some(v) if v.contains("warn") => ConfigLoggingLevel::Warn,
        Some(v) if v.contains("error") => ConfigLoggingLevel::Error,
        Some(v) if v.contains("critical") => ConfigLoggingLevel::Critical,
        _ => ConfigLoggingLevel::Info,
    }
}

fn build_logger() -> slog::Logger {
    let config_logging = ConfigLogging::File {
        level: resolve_log_level(),
        path: "/dev/stderr".into(),
        if_exists: ConfigLoggingIfExists::Append,
    };
    config_logging
        .to_logger("visual-zfs-server")
        .or_else(|_| {
            ConfigLogging::StderrTerminal {
                level: resolve_log_level(),
            }
            .to_logger("visual-zfs-server")
        })
        .expect("failed to initialize logger")
}

fn build_config(cli: Cli, log: &slog::Logger) -> (SocketAddr, PoolManagerConfig) {
    let bind_addr = resolve_bind_addr(&cli);

    let arc_max_bytes = cli
        .arc_max_mb
        .map(|mb| mb * 1024 * 1024)
        .unwrap_or(DEFAULT_ARC_MAX_BYTES);

    let mut image_dirs = if cli.image_dirs.is_empty() {
        let mut defaults = Vec::new();
        for candidate in ["test-data", "../test-data"] {
            let p = PathBuf::from(candidate);
            if p.is_dir() {
                defaults.push(p);
                break;
            }
        }
        defaults
    } else {
        cli.image_dirs
    };

    if image_dirs.is_empty() {
        slog::warn!(
            log,
            "No image directories configured (pass --image-dir /path/to/images)"
        );
    } else {
        image_dirs = image_dirs
            .into_iter()
            .filter_map(|p| p.canonicalize().ok())
            .collect();
    }

    let cachefile = cli.cachefile.filter(|p| !p.as_os_str().is_empty());

    (
        bind_addr,
        PoolManagerConfig {
            arc_max_bytes,
            image_dirs,
            cachefile,
            allow_host_devices: cli.allow_host_devices,
        },
    )
}

#[tokio::main]
async fn main() {
    let cli = Cli::parse();

    if cli.print_openapi || cli.write_openapi.is_some() {
        let spec = openapi_json().expect("failed to generate OpenAPI specification");
        if let Some(out_path) = &cli.write_openapi {
            if let Some(parent) = out_path.parent().filter(|p| !p.as_os_str().is_empty()) {
                std::fs::create_dir_all(parent)
                    .expect("failed to create parent directory for OpenAPI output");
            }
            std::fs::write(out_path, &spec).expect("failed to write OpenAPI specification");
        }
        if cli.print_openapi {
            print!("{spec}");
        }
        return;
    }

    let log = build_logger();
    let (bind_addr, cfg) = build_config(cli, &log);

    slog::info!(
        log,
        "initializing libzpool (read-only)";
        "arc_max_mib" => cfg.arc_max_bytes / (1024 * 1024),
        "image_dirs" => ?cfg.image_dirs,
        "allow_host_devices" => cfg.allow_host_devices,
    );

    let manager = Arc::new(PoolManager::start(cfg).expect("failed to initialize PoolManager"));
    let api = visual_zfs_api_mod::api_description::<ServerImpl>()
        .expect("failed to register Dropshot API endpoints");

    let dropshot_cfg = ConfigDropshot {
        bind_address: bind_addr,
        default_request_body_max_bytes: 1024 * 1024,
        ..Default::default()
    };

    let mut server = ServerBuilder::new(api, AppState { manager }, log.clone())
        .config(dropshot_cfg)
        .start()
        .expect("failed to start HTTP server");

    slog::info!(
        log,
        "visual-zfs-server listening";
        "addr" => %server.local_addr(),
    );

    tokio::select! {
        res = &mut server => {
            res.expect("HTTP server exited with error");
        }
        _ = shutdown_signal() => {
            slog::info!(log, "received shutdown signal, closing HTTP server");
            server.close().await.expect("HTTP server failed to close cleanly");
        }
    }

    slog::info!(log, "shutting down libzpool");
}

async fn shutdown_signal() {
    let ctrl_c = async {
        tokio::signal::ctrl_c()
            .await
            .expect("failed to install Ctrl+C handler");
    };

    #[cfg(unix)]
    let terminate = async {
        tokio::signal::unix::signal(tokio::signal::unix::SignalKind::terminate())
            .expect("failed to install SIGTERM handler")
            .recv()
            .await;
    };

    #[cfg(not(unix))]
    let terminate = std::future::pending::<()>();

    tokio::select! {
        _ = ctrl_c => {},
        _ = terminate => {},
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tokio::io::{AsyncReadExt, AsyncWriteExt};

    fn openapi_spec_path() -> PathBuf {
        PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../../frontend/openapi.json")
    }

    #[test]
    fn openapi_spec_is_up_to_date() {
        let generated = openapi_json().expect("OpenAPI generation should succeed");
        let spec_path = openapi_spec_path();

        if std::env::var("UPDATE_OPENAPI").is_ok() {
            std::fs::write(&spec_path, &generated).expect("should write frontend/openapi.json");
            return;
        }

        let existing = std::fs::read_to_string(&spec_path).unwrap_or_else(|e| {
            panic!(
                "missing OpenAPI spec at {} ({e}); regenerate with `npm --prefix frontend run sync:api`",
                spec_path.display()
            )
        });
        assert_eq!(
            existing,
            generated,
            "frontend/openapi.json is out of sync with the Dropshot API; regenerate with `npm --prefix frontend run sync:api`"
        );
    }

    async fn raw_http_request(addr: SocketAddr, req: &str) -> (u16, String) {
        let mut stream = tokio::net::TcpStream::connect(addr)
            .await
            .expect("should connect to test server");
        stream
            .write_all(req.as_bytes())
            .await
            .expect("should write HTTP request");
        let mut buf = Vec::new();
        stream
            .read_to_end(&mut buf)
            .await
            .expect("should read HTTP response");
        let text = String::from_utf8(buf).expect("UTF-8 HTTP response");
        let (head, body) = text
            .split_once("\r\n\r\n")
            .expect("valid HTTP header/body separator");
        let status_line = head.lines().next().expect("HTTP status line");
        let status: u16 = status_line
            .split_whitespace()
            .nth(1)
            .expect("status code")
            .parse()
            .expect("numeric status code");
        (status, body.to_string())
    }

    #[tokio::test]
    async fn dropshot_server_serves_pools_and_structured_errors() {
        let test_data = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../../../test-data")
            .canonicalize()
            .expect("test-data directory should exist");

        let manager = Arc::new(
            PoolManager::start(PoolManagerConfig {
                image_dirs: vec![test_data],
                ..Default::default()
            })
            .expect("PoolManager should start"),
        );

        let log = ConfigLogging::StderrTerminal {
            level: ConfigLoggingLevel::Warn,
        }
        .to_logger("visual-zfs-test")
        .expect("logger should initialize");

        let api = visual_zfs_api_mod::api_description::<ServerImpl>()
            .expect("API description should register cleanly");

        let server = ServerBuilder::new(api, AppState { manager }, log)
            .config(ConfigDropshot {
                bind_address: SocketAddr::new(IpAddr::V4(Ipv4Addr::LOCALHOST), 0),
                default_request_body_max_bytes: 1024 * 1024,
                ..Default::default()
            })
            .start()
            .expect("Dropshot server should start");

        let addr = server.local_addr();

        // 1. /healthz
        let (status, body) = raw_http_request(
            addr,
            "GET /healthz HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n",
        )
        .await;
        assert_eq!(status, 200);
        let health: HealthResponse = serde_json::from_str(&body).unwrap();
        assert_eq!(health.status, "ok");

        // 2. GET /api/v1/pools
        let (status, body) = raw_http_request(
            addr,
            "GET /api/v1/pools HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n",
        )
        .await;
        assert_eq!(status, 200);
        let pools: PoolListResponse = serde_json::from_str(&body).unwrap();
        assert!(pools.pools.iter().any(|p| p.name == "test-pool"));

        // 3. POST /api/v1/pools
        let open_payload = r#"{"name":"test-pool"}"#;
        let (status, body) = raw_http_request(
            addr,
            &format!(
                "POST /api/v1/pools HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}",
                open_payload.len(),
                open_payload
            ),
        )
        .await;
        assert_eq!(status, 200);
        let summary: PoolSummary = serde_json::from_str(&body).unwrap();
        assert_eq!(summary.name, "test-pool");

        // 4. Error handling returns Dropshot structured error with 400
        let (status, body) = raw_http_request(
            addr,
            "GET /api/v1/pools/test-pool/objsets/not-a-number/objects HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n",
        )
        .await;
        assert_eq!(status, 400);
        let err_json: serde_json::Value = serde_json::from_str(&body).unwrap();
        assert_eq!(err_json["error_code"], "InvalidInput");
        assert!(
            err_json["message"]
                .as_str()
                .unwrap_or("")
                .contains("invalid objset_id")
        );

        server.close().await.expect("server should close cleanly");
    }
}
