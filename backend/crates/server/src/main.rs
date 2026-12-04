use std::net::{IpAddr, Ipv4Addr, SocketAddr};
use std::path::PathBuf;
use std::sync::Arc;

use axum::extract::{Path, Query, State};
use axum::http::{HeaderValue, Method, StatusCode};
use axum::response::{IntoResponse, Response};
use axum::routing::{delete, get, post};
use axum::{Json, Router};
use clap::Parser;
use serde::{Deserialize, Serialize};
use tower_http::cors::{Any, CorsLayer};
use tower_http::services::{ServeDir, ServeFile};
use tower_http::trace::TraceLayer;
use tracing_subscriber::EnvFilter;
use zpool_core::{
    DEFAULT_ARC_MAX_BYTES, PoolManager, PoolManagerConfig, ReadDvaBlockParams,
    ReadObjectBlockParams, SpacemapQueryParams, ZpoolError, parse_checksum_str, parse_object_id,
    parse_u64_flexible, parse_zdb_block_spec,
};

#[derive(Clone)]
struct AppState {
    manager: Arc<PoolManager>,
}

#[derive(Debug, Deserialize)]
struct PoolSourceQuery {
    search_dir: Option<String>,
    cachefile: Option<String>,
}

#[derive(Debug, Deserialize)]
struct OpenPoolBody {
    name: String,
    search_dir: Option<String>,
    cachefile: Option<String>,
}

#[derive(Debug, Deserialize)]
struct LabelsQuery {
    path: String,
}

#[derive(Debug, Deserialize)]
struct SpacemapQuery {
    offset: Option<u32>,
    limit: Option<u32>,
    op: Option<String>,
    txg: Option<String>,
    min_txg: Option<String>,
    max_txg: Option<String>,
    include_range_tree: Option<bool>,
    vdev_id: Option<String>,
    metaslab_id: Option<String>,
    only_valid: Option<bool>,
    search_dir: Option<String>,
    cachefile: Option<String>,
}

#[derive(Debug, Deserialize)]
struct ListObjectsQuery {
    after: Option<String>,
    limit: Option<u32>,
    #[serde(rename = "type")]
    obj_type: Option<String>,
    search_dir: Option<String>,
    cachefile: Option<String>,
}

#[derive(Debug, Deserialize)]
struct ResolvePathQuery {
    path: String,
    search_dir: Option<String>,
    cachefile: Option<String>,
}

#[derive(Debug, Deserialize)]
struct ObjectBlocksQuery {
    level: Option<u8>,
    blkid: Option<String>,
    offset: Option<u32>,
    limit: Option<u32>,
    include_holes: Option<bool>,
    search_dir: Option<String>,
    cachefile: Option<String>,
}

#[derive(Debug, Deserialize)]
struct BlockReadBody {
    // Mode 1: Object block location
    objset_id: Option<String>,
    object_id: Option<String>,
    level: Option<u8>,
    blkid: Option<String>,
    is_spill: Option<bool>,

    // Mode 2: zdb -R specifier or explicit DVA / blkptr fields
    spec: Option<String>,
    vdev: Option<String>,
    offset: Option<String>,
    psize: Option<String>,
    lsize: Option<String>,
    compress_id: Option<u8>,
    checksum_id: Option<u8>,
    expected_checksum: Option<String>,
    byteorder: Option<String>,
    is_gang: Option<bool>,

    // Common options
    decompress: Option<bool>,
    verify_checksum: Option<bool>,
    parse_indirect: Option<bool>,
    view_offset: Option<String>,
    view_len: Option<u64>,
    search_dir: Option<String>,
    cachefile: Option<String>,
}

#[derive(Debug, Serialize)]
struct HealthResponse {
    status: &'static str,
}

#[derive(Debug, Serialize)]
struct ClosePoolResponse {
    pool: String,
    closed: bool,
}

#[derive(Debug, Serialize)]
struct ErrorBody {
    error: String,
}

struct ApiError {
    status: StatusCode,
    message: String,
}

impl From<ZpoolError> for ApiError {
    fn from(err: ZpoolError) -> Self {
        let status = match &err {
            ZpoolError::InvalidInput(_) => StatusCode::BAD_REQUEST,
            ZpoolError::PoolNotFound { .. } | ZpoolError::NotFound { .. } => StatusCode::NOT_FOUND,
            ZpoolError::PathNotAllowed(_) | ZpoolError::PermissionDenied { .. } => {
                StatusCode::FORBIDDEN
            }
            ZpoolError::InitFailed(_)
            | ZpoolError::Zpool { .. }
            | ZpoolError::JsonParse(_)
            | ZpoolError::WorkerClosed => StatusCode::INTERNAL_SERVER_ERROR,
        };
        Self {
            status,
            message: err.to_string(),
        }
    }
}

impl IntoResponse for ApiError {
    fn into_response(self) -> Response {
        (
            self.status,
            Json(ErrorBody {
                error: self.message,
            }),
        )
            .into_response()
    }
}

async fn run_blocking<T, F>(f: F) -> Result<T, ApiError>
where
    T: Send + 'static,
    F: FnOnce() -> Result<T, ZpoolError> + Send + 'static,
{
    tokio::task::spawn_blocking(f)
        .await
        .map_err(|join_err| ApiError {
            status: StatusCode::INTERNAL_SERVER_ERROR,
            message: format!("blocking task failed: {join_err}"),
        })?
        .map_err(ApiError::from)
}

async fn healthz() -> Json<HealthResponse> {
    Json(HealthResponse { status: "ok" })
}

async fn list_pools(
    State(state): State<AppState>,
    Query(query): Query<PoolSourceQuery>,
) -> Result<impl IntoResponse, ApiError> {
    let manager = Arc::clone(&state.manager);
    let res = run_blocking(move || manager.list_pools(query.search_dir, query.cachefile)).await?;
    Ok(Json(res))
}

async fn open_pool(
    State(state): State<AppState>,
    Json(body): Json<OpenPoolBody>,
) -> Result<impl IntoResponse, ApiError> {
    let manager = Arc::clone(&state.manager);
    let res =
        run_blocking(move || manager.open_pool(body.name, body.search_dir, body.cachefile)).await?;
    Ok(Json(res))
}

async fn close_pool(
    State(state): State<AppState>,
    Path(pool): Path<String>,
) -> Result<impl IntoResponse, ApiError> {
    let manager = Arc::clone(&state.manager);
    let pool_clone = pool.clone();
    let closed = run_blocking(move || manager.close_pool(pool_clone)).await?;
    Ok(Json(ClosePoolResponse { pool, closed }))
}

async fn get_pool_summary(
    State(state): State<AppState>,
    Path(pool): Path<String>,
    Query(query): Query<PoolSourceQuery>,
) -> Result<impl IntoResponse, ApiError> {
    let manager = Arc::clone(&state.manager);
    let res =
        run_blocking(move || manager.get_summary(pool, query.search_dir, query.cachefile)).await?;
    Ok(Json(res))
}

async fn get_pool_vdevs(
    State(state): State<AppState>,
    Path(pool): Path<String>,
    Query(query): Query<PoolSourceQuery>,
) -> Result<impl IntoResponse, ApiError> {
    let manager = Arc::clone(&state.manager);
    let res =
        run_blocking(move || manager.get_vdevs(pool, query.search_dir, query.cachefile)).await?;
    Ok(Json(res))
}

async fn get_pool_datasets(
    State(state): State<AppState>,
    Path(pool): Path<String>,
    Query(query): Query<PoolSourceQuery>,
) -> Result<impl IntoResponse, ApiError> {
    let manager = Arc::clone(&state.manager);
    let res =
        run_blocking(move || manager.get_datasets(pool, query.search_dir, query.cachefile)).await?;
    Ok(Json(res))
}

async fn list_objset_objects(
    State(state): State<AppState>,
    Path((pool, objset_id_str)): Path<(String, String)>,
    Query(query): Query<ListObjectsQuery>,
) -> Result<impl IntoResponse, ApiError> {
    let objset_id = objset_id_str.trim().parse::<u64>().map_err(|_| {
        ApiError::from(ZpoolError::InvalidInput(format!(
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
            ApiError::from(ZpoolError::InvalidInput(format!(
                "invalid cursor 'after={raw}'"
            )))
        })?),
        None => None,
    };
    let limit = query.limit.unwrap_or(100);
    let manager = Arc::clone(&state.manager);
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
    Ok(Json(res))
}

async fn get_objset_object(
    State(state): State<AppState>,
    Path((pool, objset_id_str, obj_id_str)): Path<(String, String, String)>,
    Query(query): Query<PoolSourceQuery>,
) -> Result<impl IntoResponse, ApiError> {
    let objset_id = objset_id_str.trim().parse::<u64>().map_err(|_| {
        ApiError::from(ZpoolError::InvalidInput(format!(
            "invalid objset_id '{objset_id_str}'"
        )))
    })?;
    let obj_id = parse_object_id(&obj_id_str).map_err(ApiError::from)?;
    let manager = Arc::clone(&state.manager);
    let res = run_blocking(move || {
        manager.get_object(pool, objset_id, obj_id, query.search_dir, query.cachefile)
    })
    .await?;
    Ok(Json(res))
}

async fn resolve_objset_path(
    State(state): State<AppState>,
    Path((pool, objset_id_str)): Path<(String, String)>,
    Query(query): Query<ResolvePathQuery>,
) -> Result<impl IntoResponse, ApiError> {
    let objset_id = objset_id_str.trim().parse::<u64>().map_err(|_| {
        ApiError::from(ZpoolError::InvalidInput(format!(
            "invalid objset_id '{objset_id_str}'"
        )))
    })?;
    let manager = Arc::clone(&state.manager);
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
    Ok(Json(res))
}

async fn get_objset_object_blocks(
    State(state): State<AppState>,
    Path((pool, objset_id_str, obj_id_str)): Path<(String, String, String)>,
    Query(query): Query<ObjectBlocksQuery>,
) -> Result<impl IntoResponse, ApiError> {
    let objset_id = objset_id_str.trim().parse::<u64>().map_err(|_| {
        ApiError::from(ZpoolError::InvalidInput(format!(
            "invalid objset_id '{objset_id_str}'"
        )))
    })?;
    let obj_id = parse_object_id(&obj_id_str).map_err(ApiError::from)?;
    let parent = match (query.level, query.blkid.as_deref()) {
        (Some(lvl), Some(bid_str)) => {
            let bid = bid_str.trim().parse::<u64>().map_err(|_| {
                ApiError::from(ZpoolError::InvalidInput(format!(
                    "invalid blkid '{bid_str}'"
                )))
            })?;
            Some((lvl, bid))
        }
        (Some(lvl), None) => Some((lvl, 0)),
        (None, Some(_)) => {
            return Err(ApiError::from(ZpoolError::InvalidInput(
                "query parameter 'blkid' requires 'level'".to_string(),
            )));
        }
        (None, None) => None,
    };
    let offset = query.offset.unwrap_or(0);
    let limit = query.limit.unwrap_or(256);
    let include_holes = query.include_holes.unwrap_or(false);

    let manager = Arc::clone(&state.manager);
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
    Ok(Json(res))
}

async fn read_pool_block(
    State(state): State<AppState>,
    Path(pool): Path<String>,
    Json(body): Json<BlockReadBody>,
) -> Result<impl IntoResponse, ApiError> {
    let view_offset = match body
        .view_offset
        .as_deref()
        .map(str::trim)
        .filter(|s| !s.is_empty())
    {
        Some(raw) => parse_u64_flexible(raw, false).map_err(ApiError::from)?,
        None => 0,
    };
    let view_len = body.view_len.unwrap_or(64 * 1024);
    let manager = Arc::clone(&state.manager);

    if let (Some(os_str), Some(obj_str)) = (body.objset_id.as_deref(), body.object_id.as_deref()) {
        let objset_id = os_str.trim().parse::<u64>().map_err(|_| {
            ApiError::from(ZpoolError::InvalidInput(format!(
                "invalid objset_id '{os_str}'"
            )))
        })?;
        let obj_id = parse_object_id(obj_str).map_err(ApiError::from)?;
        let blkid = match body
            .blkid
            .as_deref()
            .map(str::trim)
            .filter(|s| !s.is_empty())
        {
            Some(raw) => parse_u64_flexible(raw, false).map_err(ApiError::from)?,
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
        return Ok(Json(res));
    }

    let mut params = if let Some(spec) = body
        .spec
        .as_deref()
        .map(str::trim)
        .filter(|s| !s.is_empty())
    {
        parse_zdb_block_spec(spec).map_err(ApiError::from)?
    } else {
        let vdev_str = body
            .vdev
            .as_deref()
            .map(str::trim)
            .filter(|s| !s.is_empty())
            .ok_or_else(|| {
                ApiError::from(ZpoolError::InvalidInput(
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
                ApiError::from(ZpoolError::InvalidInput("missing 'offset'".to_string()))
            })?;
        let psize_str = body
            .psize
            .as_deref()
            .map(str::trim)
            .filter(|s| !s.is_empty())
            .ok_or_else(|| {
                ApiError::from(ZpoolError::InvalidInput("missing 'psize'".to_string()))
            })?;

        let offset = parse_u64_flexible(offset_str, false).map_err(ApiError::from)?;
        let psize = parse_u64_flexible(psize_str, false).map_err(ApiError::from)?;
        let lsize = match body
            .lsize
            .as_deref()
            .map(str::trim)
            .filter(|s| !s.is_empty())
        {
            Some(raw) => parse_u64_flexible(raw, false).map_err(ApiError::from)?,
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
        params.expected_cksum = Some(parse_checksum_str(raw_ck).map_err(ApiError::from)?);
    }
    if let Some(bo) = body.byteorder.as_deref() {
        params.byteorder_le = !bo.eq_ignore_ascii_case("BE");
    }
    if let Some(g) = body.is_gang {
        params.is_gang = g;
    }
    params.view_offset = view_offset;
    params.view_len = view_len;

    let res =
        run_blocking(move || manager.read_dva_block(pool, params, body.search_dir, body.cachefile))
            .await?;
    Ok(Json(res))
}

async fn get_labels(
    State(state): State<AppState>,
    Query(query): Query<LabelsQuery>,
) -> Result<impl IntoResponse, ApiError> {
    let manager = Arc::clone(&state.manager);
    let res = run_blocking(move || manager.read_labels(query.path)).await?;
    Ok(Json(res))
}

fn parse_opt_u64(raw: Option<&str>, field: &str) -> Result<Option<u64>, ApiError> {
    match raw.map(str::trim).filter(|s| !s.is_empty()) {
        Some(s) => s.parse::<u64>().map(Some).map_err(|_| {
            ApiError::from(ZpoolError::InvalidInput(format!("invalid {field} '{s}'")))
        }),
        None => Ok(None),
    }
}

fn build_spacemap_params(
    query: &SpacemapQuery,
    default_range_tree: bool,
) -> Result<SpacemapQueryParams, ApiError> {
    Ok(SpacemapQueryParams {
        offset: query.offset.unwrap_or(0),
        limit: query.limit.unwrap_or(200),
        op: query.op.clone(),
        txg: parse_opt_u64(query.txg.as_deref(), "txg")?,
        min_txg: parse_opt_u64(query.min_txg.as_deref(), "min_txg")?,
        max_txg: parse_opt_u64(query.max_txg.as_deref(), "max_txg")?,
        load_range_tree: query.include_range_tree.unwrap_or(default_range_tree),
        vdev_filter: parse_opt_u64(query.vdev_id.as_deref(), "vdev_id")?,
        ms_filter: parse_opt_u64(query.metaslab_id.as_deref(), "metaslab_id")?,
        only_valid: query.only_valid.unwrap_or(false),
    })
}

async fn get_vdev_metaslabs(
    State(state): State<AppState>,
    Path((pool, vdev_id_str)): Path<(String, String)>,
    Query(query): Query<PoolSourceQuery>,
) -> Result<impl IntoResponse, ApiError> {
    let vdev_id = vdev_id_str.trim().parse::<u64>().map_err(|_| {
        ApiError::from(ZpoolError::InvalidInput(format!(
            "invalid vdev_id '{vdev_id_str}'"
        )))
    })?;
    let manager = Arc::clone(&state.manager);
    let res = run_blocking(move || {
        manager.get_vdev_metaslabs(pool, vdev_id, query.search_dir, query.cachefile)
    })
    .await?;
    Ok(Json(res))
}

async fn get_metaslab_spacemap(
    State(state): State<AppState>,
    Path((pool, vdev_id_str, ms_id_str)): Path<(String, String, String)>,
    Query(query): Query<SpacemapQuery>,
) -> Result<impl IntoResponse, ApiError> {
    let vdev_id = vdev_id_str.trim().parse::<u64>().map_err(|_| {
        ApiError::from(ZpoolError::InvalidInput(format!(
            "invalid vdev_id '{vdev_id_str}'"
        )))
    })?;
    let ms_id = ms_id_str.trim().parse::<u64>().map_err(|_| {
        ApiError::from(ZpoolError::InvalidInput(format!(
            "invalid ms_id '{ms_id_str}'"
        )))
    })?;
    let params = build_spacemap_params(&query, true)?;
    let manager = Arc::clone(&state.manager);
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
    Ok(Json(res))
}

async fn get_pool_log_spacemaps(
    State(state): State<AppState>,
    Path(pool): Path<String>,
    Query(query): Query<PoolSourceQuery>,
) -> Result<impl IntoResponse, ApiError> {
    let manager = Arc::clone(&state.manager);
    let res =
        run_blocking(move || manager.get_log_spacemaps(pool, query.search_dir, query.cachefile))
            .await?;
    Ok(Json(res))
}

async fn get_log_spacemap_entries(
    State(state): State<AppState>,
    Path((pool, sm_obj_str)): Path<(String, String)>,
    Query(query): Query<SpacemapQuery>,
) -> Result<impl IntoResponse, ApiError> {
    let sm_obj = sm_obj_str.trim().parse::<u64>().map_err(|_| {
        ApiError::from(ZpoolError::InvalidInput(format!(
            "invalid log space map object '{sm_obj_str}'"
        )))
    })?;
    let params = build_spacemap_params(&query, false)?;
    let manager = Arc::clone(&state.manager);
    let res = run_blocking(move || {
        manager.get_log_spacemap_entries(pool, sm_obj, params, query.search_dir, query.cachefile)
    })
    .await?;
    Ok(Json(res))
}

fn build_router(state: AppState, static_dir: Option<PathBuf>) -> Router {
    let cors = CorsLayer::new()
        .allow_origin([
            HeaderValue::from_static("http://127.0.0.1:5173"),
            HeaderValue::from_static("http://localhost:5173"),
            HeaderValue::from_static("http://127.0.0.1:3000"),
            HeaderValue::from_static("http://localhost:3000"),
        ])
        .allow_methods([Method::GET, Method::POST, Method::DELETE, Method::OPTIONS])
        .allow_headers(Any);

    let api = Router::new()
        .route("/healthz", get(healthz))
        .route("/api/v1/pools", get(list_pools))
        .route("/api/v1/pools/open", post(open_pool))
        .route("/api/v1/pools/{pool}", delete(close_pool))
        .route("/api/v1/pools/{pool}/summary", get(get_pool_summary))
        .route("/api/v1/pools/{pool}/vdevs", get(get_pool_vdevs))
        .route("/api/v1/pools/{pool}/datasets", get(get_pool_datasets))
        .route(
            "/api/v1/pools/{pool}/objsets/{objset_id}/objects",
            get(list_objset_objects),
        )
        .route(
            "/api/v1/pools/{pool}/objsets/{objset_id}/objects/{obj_id}",
            get(get_objset_object),
        )
        .route(
            "/api/v1/pools/{pool}/objsets/{objset_id}/objects/{obj_id}/blocks",
            get(get_objset_object_blocks),
        )
        .route(
            "/api/v1/pools/{pool}/objsets/{objset_id}/resolve",
            get(resolve_objset_path),
        )
        .route("/api/v1/pools/{pool}/blocks/read", post(read_pool_block))
        .route(
            "/api/v1/pools/{pool}/vdevs/{vdev_id}/metaslabs",
            get(get_vdev_metaslabs),
        )
        .route(
            "/api/v1/pools/{pool}/vdevs/{vdev_id}/metaslabs/{ms_id}/spacemap",
            get(get_metaslab_spacemap),
        )
        .route(
            "/api/v1/pools/{pool}/log-spacemaps",
            get(get_pool_log_spacemaps),
        )
        .route(
            "/api/v1/pools/{pool}/log-spacemaps/{sm_obj}",
            get(get_log_spacemap_entries),
        )
        .route("/api/v1/labels", get(get_labels))
        .with_state(state);

    let router = if let Some(dir) = static_dir {
        let index = dir.join("index.html");
        api.fallback_service(ServeDir::new(dir).fallback(ServeFile::new(index)))
    } else {
        api
    };

    router.layer(cors).layer(TraceLayer::new_for_http())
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

    /// Directory of static frontend assets to serve
    #[arg(long, value_name = "DIR")]
    static_dir: Option<PathBuf>,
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

fn build_config(cli: Cli) -> (SocketAddr, PoolManagerConfig, Option<PathBuf>) {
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
        tracing::warn!("No image directories configured (pass --image-dir /path/to/images)");
    } else {
        image_dirs = image_dirs
            .into_iter()
            .filter_map(|p| p.canonicalize().ok())
            .collect();
    }

    let cachefile = cli.cachefile.filter(|p| !p.as_os_str().is_empty());
    let static_dir = cli.static_dir.and_then(|p| {
        if p.is_dir() {
            Some(p)
        } else {
            tracing::warn!(
                "Configured --static-dir '{}' does not exist or is not a directory",
                p.display()
            );
            None
        }
    });

    (
        bind_addr,
        PoolManagerConfig {
            arc_max_bytes,
            image_dirs,
            cachefile,
            allow_host_devices: cli.allow_host_devices,
        },
        static_dir,
    )
}

#[tokio::main]
async fn main() {
    let cli = Cli::parse();

    tracing_subscriber::fmt()
        .with_env_filter(
            EnvFilter::try_from_default_env().unwrap_or_else(|_| EnvFilter::new("info")),
        )
        .init();

    let (bind_addr, cfg, static_dir) = build_config(cli);

    tracing::info!(
        "initializing libzpool (read-only, ARC max = {} MiB, image_dirs = {:?}, static_dir = {:?}, allow_host_devices = {})",
        cfg.arc_max_bytes / (1024 * 1024),
        cfg.image_dirs,
        static_dir,
        cfg.allow_host_devices
    );

    let manager = Arc::new(PoolManager::start(cfg).expect("failed to initialize PoolManager"));
    let app = build_router(AppState { manager }, static_dir);

    let listener = tokio::net::TcpListener::bind(bind_addr)
        .await
        .expect("failed to bind TCP listener");

    tracing::info!("visual-zfs-server listening on http://{bind_addr}");

    axum::serve(listener, app)
        .with_graceful_shutdown(shutdown_signal())
        .await
        .expect("HTTP server error");

    tracing::info!("shutting down libzpool");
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
