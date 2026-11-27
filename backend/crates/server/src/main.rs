use std::env;
use std::net::SocketAddr;
use std::path::PathBuf;
use std::sync::Arc;

use axum::extract::{Path, Query, State};
use axum::http::{HeaderValue, Method, StatusCode};
use axum::response::{IntoResponse, Response};
use axum::routing::{delete, get, post};
use axum::{Json, Router};
use serde::{Deserialize, Serialize};
use tower_http::cors::{Any, CorsLayer};
use tower_http::services::{ServeDir, ServeFile};
use tower_http::trace::TraceLayer;
use tracing_subscriber::EnvFilter;
use zpool_core::{PoolManager, PoolManagerConfig, ZpoolError, DEFAULT_ARC_MAX_BYTES};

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
            ZpoolError::PoolNotFound { .. } => StatusCode::NOT_FOUND,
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

fn load_config_from_env() -> (SocketAddr, PoolManagerConfig, Option<PathBuf>) {
    let bind_addr: SocketAddr = env::var("VISUAL_ZFS_BIND")
        .unwrap_or_else(|_| "127.0.0.1:3000".to_string())
        .parse()
        .expect("VISUAL_ZFS_BIND must be a valid socket address (e.g. 127.0.0.1:3000)");

    let arc_max_bytes = env::var("VISUAL_ZFS_ARC_MAX_MB")
        .ok()
        .and_then(|v| v.parse::<u64>().ok())
        .map(|mb| mb * 1024 * 1024)
        .unwrap_or(DEFAULT_ARC_MAX_BYTES);

    let mut image_dirs: Vec<PathBuf> = match env::var("VISUAL_ZFS_IMAGE_DIRS") {
        Ok(val) if !val.trim().is_empty() => env::split_paths(&val).collect(),
        _ => {
            let mut defaults = Vec::new();
            for candidate in ["test-data", "../test-data"] {
                let p = PathBuf::from(candidate);
                if p.is_dir() {
                    defaults.push(p);
                    break;
                }
            }
            defaults
        }
    };

    if image_dirs.is_empty() {
        tracing::warn!(
            "No image directories configured (set VISUAL_ZFS_IMAGE_DIRS=/path/to/images)"
        );
    } else {
        image_dirs = image_dirs
            .into_iter()
            .filter_map(|p| p.canonicalize().ok())
            .collect();
    }

    let cachefile = env::var("VISUAL_ZFS_CACHEFILE")
        .ok()
        .filter(|s| !s.trim().is_empty())
        .map(PathBuf::from);

    let allow_host_devices = env::var("VISUAL_ZFS_ALLOW_HOST_DEVICES")
        .map(|v| matches!(v.to_lowercase().as_str(), "1" | "true" | "yes"))
        .unwrap_or(false);

    let static_dir = env::var("VISUAL_ZFS_STATIC_DIR")
        .ok()
        .filter(|s| !s.trim().is_empty())
        .map(PathBuf::from)
        .filter(|p| p.is_dir());

    (
        bind_addr,
        PoolManagerConfig {
            arc_max_bytes,
            image_dirs,
            cachefile,
            allow_host_devices,
        },
        static_dir,
    )
}

#[tokio::main]
async fn main() {
    tracing_subscriber::fmt()
        .with_env_filter(
            EnvFilter::try_from_default_env().unwrap_or_else(|_| EnvFilter::new("info")),
        )
        .init();

    let (bind_addr, cfg, static_dir) = load_config_from_env();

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
