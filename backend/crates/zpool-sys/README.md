
### Why a Thin C Shim (`cc` crate) Instead of Pure `bindgen`

Rather than running `bindgen` directly across internal kernel-emulation headers
(`sys/zfs_context.h`, `sys/spa_impl.h`, `sys/dnode.h`), `zpool-sys` will compile a small,
purpose-built C shim (`csrc/vz_*.c`) via the `cc` crate and expose a narrow, stable C ABI
to Rust:

1. **Macro-heavy on-disk decoding**: Decoding `blkptr_t`, DVAs, dnode bonuses, SA headers,
   and directory entries relies heavily on OpenZFS C macros (`BP_GET_LSIZE`, `BP_GET_PSIZE`,
   `BP_GET_ASIZE`, `BP_GET_TYPE`, `BP_GET_LEVEL`, `BP_GET_COMPRESS`, `BP_GET_CHECKSUM`,
   `BP_GET_BIRTH`, `BP_IS_EMBEDDED`, `BP_IS_HOLE`, `DVA_GET_*`, `ZFS_DIRENT_OBJ`, `FTAG`)
   that `bindgen` cannot translate.
2. **Version resilience**: Internal `*_impl.h` structs embed locks, AVL trees, and
   version-sensitive fields. Isolating field extraction inside C keeps the Rust FFI boundary
   to clean POD structs and explicit ownership rules.
3. **Direct correspondence to `zdb.c`**: Each C shim module can mirror well-tested patterns
   in `third_party/zfs/cmd/zdb/zdb.c`.

### `libzpool` Runtime & Safety Constraints

Following `zdb.c`'s initialization sequence, the backend must obey several `libzpool`
constraints:

- **Single global initialization**: Call `dmu_objset_register_type(DMU_OST_ZFS, ...)` and
  `kernel_init(SPA_MODE_READ)` once at process startup, and `kernel_fini()` on clean shutdown.
- **Strictly read-only**: Always use `SPA_MODE_READ`; Visual ZFS never mutates pools.
- **Bounded memory & active-pool tolerance**: Mirror `zdb`'s tunables before `kernel_init`:
  - Cap ARC memory (`zfs_arc_min`, `zfs_arc_max`, e.g., 256 MiB configurable).
  - `reference_tracking_enable = B_FALSE` (avoid refcount tracking overhead).
  - `spa_load_verify_dryrun = B_TRUE` (allow opening active/live pools read-only).
  - `spa_mode_readable_spacemaps = B_TRUE` (enable space map inspection).
  - `ZFS_IMPORT_SKIP_MMP` when importing pools via `spa_import`.
  - Optionally expose a "recovery / ignore asserts" mode (`libspl_set_assert_ok` +
    `zfs_recover`, like `zdb -A`) so inspecting damaged pools does not `abort()` the server.
- **Dedicated blocking execution**: `libzpool` calls perform synchronous disk I/O and hold
  internal locks. The `axum`/`tokio` server will dispatch all `libzpool` work through a
  dedicated worker / `spawn_blocking` layer guarded by a `PoolManager` so async tasks never
  stall and pool open/close lifecycles remain synchronized.
- **Pool discovery modes**:
  1. **Image / directory mode** (equivalent to `zdb -e -p <dir>`): Discover and import
     file-backed pools from configured directories via `zpool_find_config(&lpch, ...)` with
     `libzpool_config_ops`. Enables safe, unprivileged development and automated testing.
  2. **Cachefile / host device mode**: Inspect pools from `/etc/zfs/zpool.cache`, custom
     cachefiles, or `/dev` (requires read permissions on underlying block devices).
  3. **Standalone vdev label mode** (`zdb -l <dev>`): Read the 4 vdev labels and 128
     uberblock slots from a device/image file without importing a pool.

### Include Paths, Libraries, and ABI Flags

On this machine (OpenZFS 2.4.1), the internal ZFS headers used by `zdb`
(`sys/zfs_context.h`, `sys/spa_impl.h`, `sys/dmu.h`, `sys/dmu_objset.h`, `sys/vdev_impl.h`,
`sys/metaslab_impl.h`, `sys/zap_impl.h`, `sys/dsl_*.h`, `sys/blkptr.h`, `libzdb.h`, etc.)
are installed under `/usr/include/libzfs` and `/usr/include/libspl`.

`build.rs` in `crates/zpool-sys` will discover build flags via `pkg-config` (`libzfs_core`)
with fallback/override environment variables (e.g. `ZFS_INCLUDE_DIR`):

- **Include flags** (from `pkg-config --cflags libzfs_core`):
  `-I/usr/include/libzfs -I/usr/include/libspl -I/usr/include/blkid -I/usr/include/uuid -I/usr/include/tirpc`
- **Libraries to link** (matching OpenZFS `cmd/zdb/Makefile.am`):
  `-lzpool -lzfs_core -lnvpair` (plus `-lcrypto` if needed later).
  - *Note*: Avoid linking `-lzfs` alongside `-lzpool` to prevent symbol collisions, as both
    embed `libzutil` helpers (`zpool_read_label`, `zpool_search_import`, `zpool_find_config`).
- **Critical ABI Requirement (`ZFS_DEBUG`)**:
  OpenZFS builds `libzpool` with `LIBZPOOL_CPPFLAGS = -DDEBUG -UNDEBUG -DZFS_DEBUG`
  (confirmed on this host by exported `zfs_refcount_add` and `reference_tracking_enable`
  symbols in `libzpool.so`). Any C shim or header parsing **must** compile with
  `-DDEBUG -UNDEBUG -DZFS_DEBUG`; omitting these flags changes struct layouts such as
  `zfs_refcount_t` inside `spa_t`, `vdev_t`, `dmu_objset_t`, and `dnode_t`, causing silent
  ABI corruption and crashes.
