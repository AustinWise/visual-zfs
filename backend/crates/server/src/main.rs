use std::env;
use std::net::SocketAddr;
use std::sync::Arc;

use axum::extract::{Path, Query, State};
use axum::http::StatusCode;
use axum::response::{IntoResponse, Response};
use axum::routing::get;
use axum::{Json, Router};
use serde::{Deserialize, Serialize};
use tracing_subscriber::EnvFilter;
use zpool_core::{LibzpoolRuntime, ZpoolError, DEFAULT_ARC_MAX_BYTES};

#[derive(Clone)]
struct AppState {
    zpool: Arc<LibzpoolRuntime>,
}

#[derive(Debug, Deserialize)]
struct PoolSummaryQuery {
    /// Optional directory containing vdev image files (equivalent to `zdb -e -p <dir>`).
    search_dir: Option<String>,
}

#[derive(Debug, Serialize)]
struct HealthResponse {
    status: &'static str,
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
            ZpoolError::PermissionDenied { .. } => StatusCode::FORBIDDEN,
            ZpoolError::InitFailed(_) | ZpoolError::Zpool { .. } => {
                StatusCode::INTERNAL_SERVER_ERROR
            }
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

async fn healthz() -> Json<HealthResponse> {
    Json(HealthResponse { status: "ok" })
}

async fn get_pool_summary(
    State(state): State<AppState>,
    Path(pool): Path<String>,
    Query(query): Query<PoolSummaryQuery>,
) -> Result<impl IntoResponse, ApiError> {
    let zpool = Arc::clone(&state.zpool);
    let search_dir = query.search_dir;

    let summary = tokio::task::spawn_blocking(move || {
        zpool.get_pool_info(&pool, search_dir.as_deref())
    })
    .await
    .map_err(|join_err| ApiError {
        status: StatusCode::INTERNAL_SERVER_ERROR,
        message: format!("blocking task failed: {join_err}"),
    })??;

    Ok(Json(summary))
}

#[tokio::main]
async fn main() {
    tracing_subscriber::fmt()
        .with_env_filter(
            EnvFilter::try_from_default_env().unwrap_or_else(|_| EnvFilter::new("info")),
        )
        .init();

    let bind_addr: SocketAddr = env::var("VISUAL_ZFS_BIND")
        .unwrap_or_else(|_| "127.0.0.1:3000".to_string())
        .parse()
        .expect("VISUAL_ZFS_BIND must be a valid socket address (e.g. 127.0.0.1:3000)");

    tracing::info!("initializing libzpool (read-only, ARC max = {} MiB)", DEFAULT_ARC_MAX_BYTES / (1024 * 1024));
    let zpool = Arc::new(
        LibzpoolRuntime::init(DEFAULT_ARC_MAX_BYTES).expect("failed to initialize libzpool"),
    );

    let app = Router::new()
        .route("/healthz", get(healthz))
        .route("/api/v1/pools/{pool}/summary", get(get_pool_summary))
        .with_state(AppState { zpool });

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
