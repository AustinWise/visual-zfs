use dropshot::{HttpError, HttpResponseOk, Path, Query, RequestContext, TypedBody};
use schemars::JsonSchema;
use serde::{Deserialize, Serialize};
use zpool_core::{
    BlockReadResponse, LabelInspection, LogSpacemapEntriesResponse, MetaslabSpacemapResponse,
    ObjectBlocksResponse, ObjectDetailResponse, ObjectListResponse, PathResolveResponse,
    PoolDatasetsResponse, PoolListResponse, PoolLogSpacemapsResponse, PoolSummary,
    VdevMetaslabsResponse, VdevTreeResponse,
};

#[derive(Debug, Deserialize, JsonSchema)]
pub struct PoolPath {
    pub pool: String,
}

#[derive(Debug, Deserialize, JsonSchema)]
pub struct ObjsetPath {
    pub pool: String,
    pub objset_id: String,
}

#[derive(Debug, Deserialize, JsonSchema)]
pub struct ObjectPath {
    pub pool: String,
    pub objset_id: String,
    pub obj_id: String,
}

#[derive(Debug, Deserialize, JsonSchema)]
pub struct VdevPath {
    pub pool: String,
    pub vdev_id: String,
}

#[derive(Debug, Deserialize, JsonSchema)]
pub struct MetaslabPath {
    pub pool: String,
    pub vdev_id: String,
    pub ms_id: String,
}

#[derive(Debug, Deserialize, JsonSchema)]
pub struct LogSpacemapPath {
    pub pool: String,
    pub sm_obj: String,
}

#[derive(Debug, Default, Deserialize, JsonSchema)]
pub struct PoolSourceQuery {
    #[serde(default)]
    pub search_dir: Option<String>,
    #[serde(default)]
    pub cachefile: Option<String>,
}

#[derive(Debug, Deserialize, Serialize, JsonSchema)]
pub struct OpenPoolBody {
    pub name: String,
    pub search_dir: Option<String>,
    pub cachefile: Option<String>,
}

#[derive(Debug, Deserialize, JsonSchema)]
pub struct LabelsQuery {
    pub path: String,
}

#[derive(Debug, Default, Deserialize, JsonSchema)]
pub struct MetaslabSpacemapQuery {
    #[serde(default)]
    pub offset: Option<u32>,
    #[serde(default)]
    pub limit: Option<u32>,
    #[serde(default)]
    pub op: Option<String>,
    #[serde(default)]
    pub txg: Option<String>,
    #[serde(default)]
    pub min_txg: Option<String>,
    #[serde(default)]
    pub max_txg: Option<String>,
    #[serde(default)]
    pub include_range_tree: Option<bool>,
    #[serde(default)]
    pub search_dir: Option<String>,
    #[serde(default)]
    pub cachefile: Option<String>,
}

#[derive(Debug, Default, Deserialize, JsonSchema)]
pub struct LogSpacemapQuery {
    #[serde(default)]
    pub offset: Option<u32>,
    #[serde(default)]
    pub limit: Option<u32>,
    #[serde(default)]
    pub op: Option<String>,
    #[serde(default)]
    pub txg: Option<String>,
    #[serde(default)]
    pub min_txg: Option<String>,
    #[serde(default)]
    pub max_txg: Option<String>,
    #[serde(default)]
    pub vdev_id: Option<String>,
    #[serde(default)]
    pub metaslab_id: Option<String>,
    #[serde(default)]
    pub only_valid: Option<bool>,
    #[serde(default)]
    pub search_dir: Option<String>,
    #[serde(default)]
    pub cachefile: Option<String>,
}

#[derive(Debug, Default, Deserialize, JsonSchema)]
pub struct ListObjectsQuery {
    #[serde(default)]
    pub after: Option<String>,
    #[serde(default)]
    pub limit: Option<u32>,
    #[serde(default, rename = "type")]
    pub obj_type: Option<String>,
    #[serde(default)]
    pub search_dir: Option<String>,
    #[serde(default)]
    pub cachefile: Option<String>,
}

#[derive(Debug, Deserialize, JsonSchema)]
pub struct ResolvePathQuery {
    pub path: String,
    #[serde(default)]
    pub search_dir: Option<String>,
    #[serde(default)]
    pub cachefile: Option<String>,
}

#[derive(Debug, Default, Deserialize, JsonSchema)]
pub struct ObjectBlocksQuery {
    #[serde(default)]
    pub level: Option<u8>,
    #[serde(default)]
    pub blkid: Option<String>,
    #[serde(default)]
    pub offset: Option<u32>,
    #[serde(default)]
    pub limit: Option<u32>,
    #[serde(default)]
    pub include_holes: Option<bool>,
    #[serde(default)]
    pub search_dir: Option<String>,
    #[serde(default)]
    pub cachefile: Option<String>,
}

#[derive(Debug, Default, Deserialize, Serialize, JsonSchema)]
pub struct BlockReadBody {
    // Mode 1: Object block location
    pub objset_id: Option<String>,
    pub object_id: Option<String>,
    pub level: Option<u8>,
    pub blkid: Option<String>,
    pub is_spill: Option<bool>,

    // Mode 2: zdb -R specifier or explicit DVA / blkptr fields
    pub spec: Option<String>,
    pub vdev: Option<String>,
    pub offset: Option<String>,
    pub psize: Option<String>,
    pub lsize: Option<String>,
    pub compress_id: Option<u8>,
    pub checksum_id: Option<u8>,
    pub expected_checksum: Option<String>,
    pub byteorder: Option<String>,
    pub is_gang: Option<bool>,

    // Common options
    pub decompress: Option<bool>,
    pub verify_checksum: Option<bool>,
    pub parse_indirect: Option<bool>,
    pub view_offset: Option<String>,
    pub view_len: Option<u64>,
    pub search_dir: Option<String>,
    pub cachefile: Option<String>,
}

#[derive(Debug, Clone, Deserialize, Serialize, JsonSchema)]
pub struct HealthResponse {
    pub status: String,
}

#[derive(Debug, Clone, Deserialize, Serialize, JsonSchema)]
pub struct ClosePoolResponse {
    pub pool: String,
    pub closed: bool,
}

#[dropshot::api_description]
pub trait VisualZfsApi {
    type Context;

    /// Health check probe.
    #[endpoint {
        method = GET,
        path = "/healthz",
        tags = ["system"],
    }]
    async fn healthz(
        rqctx: RequestContext<Self::Context>,
    ) -> Result<HttpResponseOk<HealthResponse>, HttpError>;

    /// Discover ZFS pools from configured image directories or cachefile.
    #[endpoint {
        method = GET,
        path = "/api/v1/pools",
        tags = ["pools"],
    }]
    async fn list_pools(
        rqctx: RequestContext<Self::Context>,
        query: Query<PoolSourceQuery>,
    ) -> Result<HttpResponseOk<PoolListResponse>, HttpError>;

    /// Open a ZFS pool session read-only and return its summary.
    #[endpoint {
        method = POST,
        path = "/api/v1/pools",
        tags = ["pools"],
    }]
    async fn open_pool(
        rqctx: RequestContext<Self::Context>,
        body: TypedBody<OpenPoolBody>,
    ) -> Result<HttpResponseOk<PoolSummary>, HttpError>;

    /// Close an open ZFS pool session.
    #[endpoint {
        method = DELETE,
        path = "/api/v1/pools/{pool}",
        tags = ["pools"],
    }]
    async fn close_pool(
        rqctx: RequestContext<Self::Context>,
        path: Path<PoolPath>,
    ) -> Result<HttpResponseOk<ClosePoolResponse>, HttpError>;

    /// Fetch pool summary metadata, active uberblock, and root block pointer.
    #[endpoint {
        method = GET,
        path = "/api/v1/pools/{pool}/summary",
        tags = ["pools"],
    }]
    async fn get_pool_summary(
        rqctx: RequestContext<Self::Context>,
        path: Path<PoolPath>,
        query: Query<PoolSourceQuery>,
    ) -> Result<HttpResponseOk<PoolSummary>, HttpError>;

    /// Fetch the pool's hierarchical vdev topology tree.
    #[endpoint {
        method = GET,
        path = "/api/v1/pools/{pool}/vdevs",
        tags = ["vdevs"],
    }]
    async fn get_pool_vdevs(
        rqctx: RequestContext<Self::Context>,
        path: Path<PoolPath>,
        query: Query<PoolSourceQuery>,
    ) -> Result<HttpResponseOk<VdevTreeResponse>, HttpError>;

    /// Fetch the DSL dataset hierarchy, snapshots, bookmarks, and feature flags.
    #[endpoint {
        method = GET,
        path = "/api/v1/pools/{pool}/datasets",
        tags = ["datasets"],
    }]
    async fn get_pool_datasets(
        rqctx: RequestContext<Self::Context>,
        path: Path<PoolPath>,
        query: Query<PoolSourceQuery>,
    ) -> Result<HttpResponseOk<PoolDatasetsResponse>, HttpError>;

    /// List cursor-paginated dnode objects in an objset.
    #[endpoint {
        method = GET,
        path = "/api/v1/pools/{pool}/objsets/{objset_id}/objects",
        tags = ["objects"],
    }]
    async fn list_objset_objects(
        rqctx: RequestContext<Self::Context>,
        path: Path<ObjsetPath>,
        query: Query<ListObjectsQuery>,
    ) -> Result<HttpResponseOk<ObjectListResponse>, HttpError>;

    /// Inspect a single dnode, its bonus buffer, and its decoded payload.
    #[endpoint {
        method = GET,
        path = "/api/v1/pools/{pool}/objsets/{objset_id}/objects/{obj_id}",
        tags = ["objects"],
    }]
    async fn get_objset_object(
        rqctx: RequestContext<Self::Context>,
        path: Path<ObjectPath>,
        query: Query<PoolSourceQuery>,
    ) -> Result<HttpResponseOk<ObjectDetailResponse>, HttpError>;

    /// Traverse an object's indirect and data block tree.
    #[endpoint {
        method = GET,
        path = "/api/v1/pools/{pool}/objsets/{objset_id}/objects/{obj_id}/blocks",
        tags = ["blocks"],
    }]
    async fn get_objset_object_blocks(
        rqctx: RequestContext<Self::Context>,
        path: Path<ObjectPath>,
        query: Query<ObjectBlocksQuery>,
    ) -> Result<HttpResponseOk<ObjectBlocksResponse>, HttpError>;

    /// Resolve a POSIX filesystem path inside a ZPL dataset objset to its znode dnode.
    #[endpoint {
        method = GET,
        path = "/api/v1/pools/{pool}/objsets/{objset_id}/resolve",
        tags = ["objects"],
    }]
    async fn resolve_objset_path(
        rqctx: RequestContext<Self::Context>,
        path: Path<ObjsetPath>,
        query: Query<ResolvePathQuery>,
    ) -> Result<HttpResponseOk<PathResolveResponse>, HttpError>;

    /// Read and optionally decompress/verify an object block or raw DVA block.
    #[endpoint {
        method = POST,
        path = "/api/v1/pools/{pool}/blocks/read",
        tags = ["blocks"],
    }]
    async fn read_pool_block(
        rqctx: RequestContext<Self::Context>,
        path: Path<PoolPath>,
        body: TypedBody<BlockReadBody>,
    ) -> Result<HttpResponseOk<BlockReadResponse>, HttpError>;

    /// Fetch metaslab summary statistics and histograms for a vdev.
    #[endpoint {
        method = GET,
        path = "/api/v1/pools/{pool}/vdevs/{vdev_id}/metaslabs",
        tags = ["spacemaps"],
    }]
    async fn get_vdev_metaslabs(
        rqctx: RequestContext<Self::Context>,
        path: Path<VdevPath>,
        query: Query<PoolSourceQuery>,
    ) -> Result<HttpResponseOk<VdevMetaslabsResponse>, HttpError>;

    /// Fetch paginated space map entries and optional range tree stats for a metaslab.
    #[endpoint {
        method = GET,
        path = "/api/v1/pools/{pool}/vdevs/{vdev_id}/metaslabs/{ms_id}/spacemap",
        tags = ["spacemaps"],
    }]
    async fn get_metaslab_spacemap(
        rqctx: RequestContext<Self::Context>,
        path: Path<MetaslabPath>,
        query: Query<MetaslabSpacemapQuery>,
    ) -> Result<HttpResponseOk<MetaslabSpacemapResponse>, HttpError>;

    /// Fetch pool-wide log space map summaries.
    #[endpoint {
        method = GET,
        path = "/api/v1/pools/{pool}/log-spacemaps",
        tags = ["spacemaps"],
    }]
    async fn get_pool_log_spacemaps(
        rqctx: RequestContext<Self::Context>,
        path: Path<PoolPath>,
        query: Query<PoolSourceQuery>,
    ) -> Result<HttpResponseOk<PoolLogSpacemapsResponse>, HttpError>;

    /// Fetch paginated entries for a specific pool log space map object.
    #[endpoint {
        method = GET,
        path = "/api/v1/pools/{pool}/log-spacemaps/{sm_obj}",
        tags = ["spacemaps"],
    }]
    async fn get_log_spacemap_entries(
        rqctx: RequestContext<Self::Context>,
        path: Path<LogSpacemapPath>,
        query: Query<LogSpacemapQuery>,
    ) -> Result<HttpResponseOk<LogSpacemapEntriesResponse>, HttpError>;

    /// Inspect all 4 vdev labels and uberblock rings directly from a device or image path.
    #[endpoint {
        method = GET,
        path = "/api/v1/labels",
        tags = ["labels"],
    }]
    async fn get_labels(
        rqctx: RequestContext<Self::Context>,
        query: Query<LabelsQuery>,
    ) -> Result<HttpResponseOk<LabelInspection>, HttpError>;
}

/// Response schemas in `zpool-core` never use `skip_serializing_if`, so `serde_json`
/// always emits every property (using `null` for `None`). `schemars` 0.8 omits `Option<T>`
/// fields from `required` by default; marking them `required` (while keeping `nullable: true`)
/// ensures the OpenAPI spec matches the exact wire JSON (`T | null` rather than `T | null | undefined`).
fn mark_properties_required(schema: &mut serde_json::Value) {
    let Some(obj) = schema.as_object_mut() else {
        return;
    };
    if let Some(props) = obj.get("properties").and_then(|p| p.as_object()) {
        let mut keys: Vec<serde_json::Value> = props
            .keys()
            .cloned()
            .map(serde_json::Value::String)
            .collect();
        keys.sort_by(|a, b| a.as_str().cmp(&b.as_str()));
        obj.insert("required".to_string(), serde_json::Value::Array(keys));
    }
    for combinator in ["oneOf", "anyOf", "allOf"] {
        if let Some(arr) = obj.get_mut(combinator).and_then(|v| v.as_array_mut()) {
            for item in arr {
                mark_properties_required(item);
            }
        }
    }
}

/// Generate the OpenAPI 3.0.3 JSON specification from the Dropshot trait stub.
pub fn openapi_json() -> Result<String, String> {
    const OPTIONAL_FIELD_SCHEMAS: &[&str] = &["BlockReadBody", "Error", "OpenPoolBody"];

    let api = visual_zfs_api_mod::stub_api_description().map_err(|e| e.to_string())?;
    let version = semver::Version::parse(env!("CARGO_PKG_VERSION")).map_err(|e| e.to_string())?;
    let mut doc = api
        .openapi("Visual ZFS API", version)
        .json()
        .map_err(|e| e.to_string())?;

    if let Some(schemas) = doc
        .pointer_mut("/components/schemas")
        .and_then(|v| v.as_object_mut())
    {
        for (name, schema) in schemas.iter_mut() {
            if !OPTIONAL_FIELD_SCHEMAS.contains(&name.as_str()) {
                mark_properties_required(schema);
            }
        }
    }

    let mut json = serde_json::to_string_pretty(&doc).map_err(|e| e.to_string())?;
    json.push('\n');
    Ok(json)
}
