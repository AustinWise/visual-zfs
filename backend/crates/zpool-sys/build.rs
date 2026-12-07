use std::env;
use std::path::PathBuf;

fn main() {
    let c_files = [
        "csrc/vz_common.c",
        "csrc/vz_pool.c",
        "csrc/vz_label.c",
        "csrc/vz_dsl.c",
        "csrc/vz_dmu.c",
        "csrc/vz_block.c",
        "csrc/vz_alloc.c",
    ];

    println!("cargo:rerun-if-changed=csrc/vz_common.h");
    println!("cargo:rerun-if-changed=csrc/vz_internal.h");
    for file in &c_files {
        println!("cargo:rerun-if-changed={file}");
    }
    println!("cargo:rerun-if-env-changed=ZFS_INCLUDE_DIR");
    println!("cargo:rerun-if-env-changed=SPL_INCLUDE_DIR");

    let mut include_paths: Vec<PathBuf> = Vec::new();
    let mut link_paths: Vec<PathBuf> = Vec::new();

    match pkg_config::Config::new()
        .cargo_metadata(false)
        .probe("libzfs_core")
    {
        Ok(lib) => {
            include_paths.extend(lib.include_paths);
            link_paths.extend(lib.link_paths);
        }
        Err(err) => {
            println!(
                "cargo:warning=pkg-config libzfs_core probe failed ({err}); falling back to default OpenZFS paths"
            );
            include_paths.push(PathBuf::from("/usr/include/libzfs"));
            include_paths.push(PathBuf::from("/usr/include/libspl"));
        }
    }

    if let Ok(dir) = env::var("ZFS_INCLUDE_DIR") {
        include_paths.insert(0, PathBuf::from(dir));
    }
    if let Ok(dir) = env::var("SPL_INCLUDE_DIR") {
        include_paths.insert(0, PathBuf::from(dir));
    }

    // Fallback for internal OpenZFS headers (such as sys/zfs_ioctl.h included by
    // sys/dmu_objset.h) that distro libzfslinux-dev packages may omit.
    let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap_or_default());
    let vendored_zfs_inc = manifest_dir.join("../../../third_party/zfs/include");
    if vendored_zfs_inc.is_dir() {
        include_paths.push(vendored_zfs_inc);
    }

    let mut build = cc::Build::new();
    for file in &c_files {
        build.file(file);
    }
    build
        .include("csrc")
        // Critical ABI requirement: system libzpool is built with LIBZPOOL_CPPFLAGS
        // (-DDEBUG -UNDEBUG -DZFS_DEBUG). Omitting these alters struct layouts such
        // as zfs_refcount_t inside spa_t, vdev_t, dmu_objset_t, and dnode_t.
        .define("DEBUG", None)
        .flag("-UNDEBUG")
        .define("ZFS_DEBUG", None)
        .flag_if_supported("-Wno-unused-parameter");

    for path in &include_paths {
        build.include(path);
    }

    build.compile("vz_shim");

    for path in &link_paths {
        println!("cargo:rustc-link-search=native={}", path.display());
    }

    // Link order matters under --as-needed: emit dynamic ZFS libraries after the
    // static vz_shim archive.
    println!("cargo:rustc-link-lib=zpool");
    println!("cargo:rustc-link-lib=zfs_core");
    println!("cargo:rustc-link-lib=nvpair");

    let mut builder = bindgen::Builder::default()
        .header("csrc/vz_common.h")
        .allowlist_function("vz_.*")
        .allowlist_type("vz_.*")
        .allowlist_var("VZ_.*")
        .allowlist_type("nvlist_t|nvpair_t|data_type_t")
        .opaque_type("nvlist|nvpair")
        .allowlist_function("nvlist_free|nvlist_next_nvpair|nvlist_unpack")
        .allowlist_function("nvpair_name|nvpair_type|nvpair_value_.*")
        .rustified_enum("data_type_t")
        .wrap_unsafe_ops(true)
        .derive_default(true)
        .parse_callbacks(Box::new(bindgen::CargoCallbacks::new()));

    for path in &include_paths {
        builder = builder.clang_arg(format!("-I{}", path.display()));
    }

    let bindings = builder
        .generate()
        .expect("Unable to generate bindings for csrc/vz_common.h");

    let out_path = PathBuf::from(env::var("OUT_DIR").expect("OUT_DIR not set"));
    bindings
        .write_to_file(out_path.join("bindings.rs"))
        .expect("Couldn't write bindings!");
}
