use std::net::SocketAddr;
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
    parse_object_id, PoolManager, PoolManagerConfig, ZpoolError, DEFAULT_ARC_MAX_BYTES,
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
    let after = match query.after.as_deref().map(str::trim).filter(|s| !s.is_empty()) {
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

async fn get_labels(
    State(state): State<AppState>,
    Query(query): Query<LabelsQuery>,
) -> Result<impl IntoResponse, ApiError> {
    let manager = Arc::clone(&state.manager);
    let res = run_blocking(move || manager.read_labels(query.path)).await?;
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
            "/api/v1/pools/{pool}/objsets/{objset_id}/resolve",
            get(resolve_objset_path),
        )
        .route("/api/v1/labels", get(get_labels))
        .with_state(state);

    let router = if let Some(dir) = static_dir {
        let index = dir.join("index.html");
        api.fallback_service(ServeDir::new(dir).not_found_service(ServeFile::new(index)))
    } else {
        api
    };

    router.layer(cors).layer(TraceLayer::new_for_http())
}

#[derive(Debug, Parser)]
#[command(name = "visual-zfs-server", about = "HTTP API server for Visual ZFS")]
struct Cli {
    /// Socket address to listen on
    #[arg(long, default_value = "127.0.0.1:3000", value_name = "ADDR")]
    bind: SocketAddr,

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

fn build_config(cli: Cli) -> (SocketAddr, PoolManagerConfig, Option<PathBuf>) {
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
    let static_dir = cli.static_dir.filter(|p| p.is_dir());

    (
        cli.bind,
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
        "initializing libzpool (read-only, ARC max = {} MiB, image_dirs = {:?}, allow_host_devices = {})",
        cfg.arc_max_bytes / (1024 * 1024),
        cfg.image_dirs,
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
