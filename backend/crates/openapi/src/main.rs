use std::path::{Path, PathBuf};
use std::process::ExitCode;

use api::visual_zfs_api_mod;
use clap::Parser;

#[derive(Debug, Parser)]
#[command(
    name = "visual-zfs-openapi",
    about = "Generate or validate the OpenAPI 3.0.3 specification for Visual ZFS"
)]
struct Cli {
    /// Write the generated OpenAPI 3.0.3 JSON specification to PATH
    #[arg(long, short = 'o', value_name = "PATH", conflicts_with = "check")]
    write: Option<PathBuf>,

    /// Print the generated OpenAPI 3.0.3 JSON specification to stdout
    #[arg(long, conflicts_with = "check")]
    print: bool,

    /// Check that the OpenAPI specification at PATH is up to date; exits non-zero if not
    #[arg(long, value_name = "PATH")]
    check: Option<PathBuf>,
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
fn openapi_json() -> Result<String, String> {
    const OPTIONAL_FIELD_SCHEMAS: &[&str] = &["BlockReadBody", "Error"];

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

fn write_openapi(out_path: &Path, spec: &str) -> Result<(), String> {
    if let Some(parent) = out_path.parent().filter(|p| !p.as_os_str().is_empty()) {
        std::fs::create_dir_all(parent).map_err(|e| {
            format!(
                "failed to create parent directory {}: {e}",
                parent.display()
            )
        })?;
    }
    std::fs::write(out_path, spec).map_err(|e| {
        format!(
            "failed to write OpenAPI specification to {}: {e}",
            out_path.display()
        )
    })
}

fn check_openapi(spec_path: &Path, generated: &str) -> Result<(), String> {
    let existing = std::fs::read_to_string(spec_path).map_err(|e| {
        format!(
            "missing or unreadable OpenAPI spec at {} ({e}); regenerate with `npm --prefix frontend run sync:api`",
            spec_path.display()
        )
    })?;
    if existing != generated {
        return Err(format!(
            "{} is out of sync with the Dropshot API; regenerate with `npm --prefix frontend run sync:api`",
            spec_path.display()
        ));
    }
    Ok(())
}

fn run(cli: Cli) -> Result<(), String> {
    let spec = openapi_json()?;

    if let Some(check_path) = &cli.check {
        return check_openapi(check_path, &spec);
    }

    if let Some(out_path) = &cli.write {
        write_openapi(out_path, &spec)?;
    }

    if cli.print || cli.write.is_none() {
        print!("{spec}");
    }

    Ok(())
}

fn main() -> ExitCode {
    let cli = Cli::parse();
    match run(cli) {
        Ok(()) => ExitCode::SUCCESS,
        Err(err) => {
            eprintln!("error: {err}");
            ExitCode::FAILURE
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn unique_temp_path(name: &str) -> PathBuf {
        let nanos = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .expect("system clock should be after UNIX_EPOCH")
            .as_nanos();
        std::env::temp_dir().join(format!(
            "visual-zfs-openapi-test-{}-{}-{name}",
            std::process::id(),
            nanos
        ))
    }

    #[test]
    fn write_and_check_openapi_roundtrip() {
        let spec = openapi_json().expect("OpenAPI generation should succeed");
        let path = unique_temp_path("openapi.json");

        // Missing file should fail check.
        assert!(check_openapi(&path, &spec).is_err());

        // Writing the spec should make check succeed.
        write_openapi(&path, &spec).expect("writing OpenAPI spec should succeed");
        assert!(check_openapi(&path, &spec).is_ok());

        // Modifying the file should make check fail.
        std::fs::write(&path, "{}\n").expect("overwriting temp file should succeed");
        assert!(check_openapi(&path, &spec).is_err());

        let _ = std::fs::remove_file(&path);
    }
}
