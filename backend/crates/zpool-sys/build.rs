use std::env;
use std::path::PathBuf;

fn main() {
    println!("cargo:rerun-if-changed=csrc/vz_common.h");
    println!("cargo:rerun-if-changed=csrc/vz_pool.c");
    println!("cargo:rerun-if-env-changed=ZFS_INCLUDE_DIR");
    println!("cargo:rerun-if-env-changed=SPL_INCLUDE_DIR");

    let mut include_paths: Vec<PathBuf> = Vec::new();
    let mut link_paths: Vec<PathBuf> = Vec::new();

    // Probe libzfs_core via pkg-config for include/lib paths, but disable automatic
    // cargo metadata emission so we control link ordering (static shim BEFORE dynamic libs)
    // and ensure -lzpool is linked without -lzfs.
    match pkg_config::Config::new()
        .cargo_metadata(false)
        .probe("libzfs_core")
    {
        Ok(lib) => {
            include_paths.extend(lib.include_paths);
            link_paths.extend(lib.link_paths);
        }
        Err(err) => {
            println!("cargo:warning=pkg-config libzfs_core probe failed ({err}); falling back to default OpenZFS paths");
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

    let mut build = cc::Build::new();
    build
        .file("csrc/vz_pool.c")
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
    // static vz_shim archive. Do NOT link -lzfs alongside -lzpool (symbol collisions).
    println!("cargo:rustc-link-lib=zpool");
    println!("cargo:rustc-link-lib=zfs_core");
    println!("cargo:rustc-link-lib=nvpair");
}
