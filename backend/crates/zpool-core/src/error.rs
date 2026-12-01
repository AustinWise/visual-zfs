use thiserror::Error;

#[derive(Debug, Error)]
pub enum ZpoolError {
    #[error("failed to initialize libzpool (errno {0})")]
    InitFailed(i32),

    #[error("invalid argument: {0}")]
    InvalidInput(String),

    #[error("pool '{pool}' not found: {message}")]
    PoolNotFound { pool: String, message: String },

    #[error("'{target}' not found: {message}")]
    NotFound { target: String, message: String },

    #[error("path is not allowed by server configuration: {0}")]
    PathNotAllowed(String),

    #[error("permission denied for '{target}': {message}")]
    PermissionDenied { target: String, message: String },

    #[error("libzpool error (errno {code}): {message}")]
    Zpool { code: i32, message: String },

    #[error("failed to parse JSON from C shim: {0}")]
    JsonParse(#[from] serde_json::Error),

    #[error("libzpool worker thread shut down unexpectedly")]
    WorkerClosed,
}
