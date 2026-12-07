### Why a Thin Structured C Shim (`cc` crate) + `bindgen`

Rather than running `bindgen` directly across internal kernel-emulation headers
(`sys/zfs_context.h`, `sys/spa_impl.h`, `sys/dnode.h`) or compiling against them as C++
(which fails due to C-only constructs in `sys/zap_impl.h` and `sys/dmu_objset.h` as well as
`struct kernel_param {}` C vs. C++ ABI layout differences), `zpool-sys` compiles a small,
purpose-built C shim (`csrc/vz_*.c`) via the `cc` crate and exposes a narrow, structured
C ABI to Rust:

1. **Zero JSON or display formatting in C**: All `vz_*` functions pass typed `#[repr(C)]`
   POD structs, caller-allocated slices, raw byte buffers, C callbacks, and opaque RAII
   handles. Higher-level traversal, pagination, filtering, POSIX path resolution, and hex /
   string formatting live in safe Rust (`crates/zpool-core`).
2. **Direct `libnvpair` FFI**: `<sys/nvpair.h>` is a clean, public, ABI-stable C header, so
   `build.rs` binds `nvlist_t` / `nvpair_t` directly via `bindgen`. `zpool-core` walks
   `nvlist_t *` pointers directly into a typed Rust `NvList` / `NvValue` tree with zero
   intermediate string serialization.
3. **Macro-heavy on-disk decoding**: Decoding `blkptr_t`, DVAs, dnode bonuses, SA headers,
   and space map entries relies heavily on OpenZFS C macros (`BP_GET_*`, `BP_IS_*`,
   `DVA_GET_*`, `SA_GET_HDR`, `TOC_OFF`) that `bindgen` cannot translate directly.
4. **Version & ABI resilience**: Internal `*_impl.h` structs embed locks, AVL trees, and
   `-DZFS_DEBUG`-sensitive fields. Isolating field extraction inside C keeps the Rust FFI
   boundary to clean POD structs, explicit lock/handle RAII pairs, and uniform ownership rules.

### `libzpool` Runtime & Safety Constraints

Following `zdb.c`'s initialization sequence, the backend obeys several `libzpool`
constraints:

- **Single global initialization**: Call `dmu_objset_register_type(DMU_OST_ZFS, ...)` and
  `kernel_init(SPA_MODE_READ)` once at process startup, and `kernel_fini()` on clean shutdown.
- **Strictly read-only**: Always use `SPA_MODE_READ`; Visual ZFS never mutates pools.
- **Matching refcount/lock tags**: Every `spa_config_enter`/`exit`, `dsl_pool_config_enter`/`exit`,
  `dsl_dir_hold_obj`/`rele`, `dsl_dataset_hold_obj`/`rele`, and `dnode_hold`/`rele` pair uses
  a shared static `const char[]` tag so `-DZFS_DEBUG` reference-tracking assertions remain
  satisfied across enter/exit functions.
- **Bounded memory & active-pool tolerance**: Mirror `zdb`'s tunables before `kernel_init`:
  - Cap ARC memory (`zfs_arc_min`, `zfs_arc_max`, e.g., 256 MiB configurable).
  - `reference_tracking_enable = B_FALSE` (avoid refcount tracking overhead).
  - `spa_load_verify_dryrun = B_TRUE` (allow opening active/live pools read-only).
  - `spa_mode_readable_spacemaps = B_TRUE` (enable space map inspection).
  - `ZFS_IMPORT_SKIP_MMP` when importing pools via `spa_import`.
- **Dedicated blocking execution**: `libzpool` calls perform synchronous disk I/O and hold
  internal locks. The Dropshot/`tokio` server dispatches all `libzpool` work through a
  dedicated worker thread guarded by `PoolManager` so async tasks never stall and pool
  open/close lifecycles remain synchronized.

### Include Paths, Libraries, and ABI Flags

`build.rs` in `crates/zpool-sys` discovers build flags via `pkg-config` (`libzfs_core`)
with fallback/override environment variables (`ZFS_INCLUDE_DIR`, `SPL_INCLUDE_DIR`):

- **Include flags** (passed to both `cc::Build` and `bindgen::Builder`):
  `-I/usr/include/libzfs -I/usr/include/libspl` (plus vendored `third_party/zfs/include` fallback).
- **Libraries to link** (matching OpenZFS `cmd/zdb/Makefile.am`):
  `-lzpool -lzfs_core -lnvpair`
  - *Note*: Avoid linking `-lzfs` alongside `-lzpool` to prevent symbol collisions, as both
    embed `libzutil` helpers (`zpool_read_label`, `zpool_search_import`, `zpool_find_config`).
- **Critical ABI Requirement (`ZFS_DEBUG`)**:
  OpenZFS builds `libzpool` with `LIBZPOOL_CPPFLAGS = -DDEBUG -UNDEBUG -DZFS_DEBUG`.
  Any C shim touching internal `libzpool` headers **must** compile with
  `-DDEBUG -UNDEBUG -DZFS_DEBUG`; omitting these flags changes struct layouts such as
  `zfs_refcount_t` inside `spa_t`, `vdev_t`, `dmu_objset_t`, and `dnode_t`.
