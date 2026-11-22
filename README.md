# Visual ZFS

This repo contains a work-in-progress project called **Visual ZFS**. The goal of this
program is to provide an interactive interface for navigating the low-level data
structures of ZFS — like a web GUI version of the `zdb` command.

Every low-level ZFS reference (vdev IDs, DVAs, block pointers, objset IDs, object/dnode IDs,
ZAP entries, DSL dataset/directory pointers, space map objects) should be a clickable,
deep-linkable element so users can traverse an entire ZFS pool from vdev labels and
uberblocks all the way down to indirect block trees and raw/decompressed disk blocks.

---

## Architecture Overview

Visual ZFS is structured as a two-tier local web application:

- **Backend (Rust + thin C shim over `libzpool`)**: Opens pools strictly read-only via
  OpenZFS's userspace `libzpool` (modeled directly on OpenZFS's `cmd/zdb/zdb.c`) and exposes
  a structured JSON/HTTP API (plus SSE for long-running traversals).
- **Frontend (React + TypeScript + Vite)**: An interactive single-page explorer with
  URL-addressable ZFS coordinates, lazy-loaded trees/tables for large pools, specialized
  inspectors for ZFS object types, and a hex/decoded block viewer.

```text
┌──────────────────────────────────────────────────────────────────────┐
│                   React + TypeScript Frontend (Vite)                 │
│  Pool/Vdev Topology · Uberblocks · Dataset/MOS Tree · Object Browser │
│  ZAP / Znode / SA Viewers · Block Tree Explorer · Hex/DVA Inspector  │
└──────────────────────────────────┬───────────────────────────────────┘
                                   │ HTTP/JSON + SSE (/api/v1/...)
┌──────────────────────────────────▼───────────────────────────────────┐
│                   Rust Backend (Cargo Workspace)                     │
│  crates/server      – Axum HTTP API, static UI hosting, SSE jobs     │
│  crates/zpool-core  – Safe Rust domain types, PoolManager, worker    │
│  crates/zpool-sys   – build.rs + thin C shim + raw FFI declarations  │
└──────────────────────────────────┬───────────────────────────────────┘
                                   │ C ABI (read-only SPA_MODE_READ)
┌──────────────────────────────────▼───────────────────────────────────┐
│            System OpenZFS Userspace Libraries (OpenZFS 2.4+)         │
│   /usr/include/libzfs + /usr/include/libspl                          │
│   libzpool.so · libzfs_core.so · libnvpair.so                        │
└──────────────────────────────────────────────────────────────────────┘
```

---

## Linking Against System OpenZFS Headers & `libzpool`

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
   in `/tank/externsrc/openzfs/zfs/cmd/zdb/zdb.c`.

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

---

## Repository Layout

```text
visual-zfs/
├── README.md
├── backend/
│   ├── Cargo.toml                  # Rust workspace
│   └── crates/
│       ├── zpool-sys/              # build.rs + C shim (csrc/) + unsafe FFI bindings
│       │   ├── build.rs
│       │   ├── csrc/
│       │   │   ├── vz_common.h     # Shared POD structs & error codes
│       │   │   ├── vz_pool.c       # kernel_init, discovery, spa_open/close, vdev tree
│       │   │   ├── vz_label.c      # vdev labels (L0-L3) & uberblock ring buffer
│       │   │   ├── vz_dsl.c        # datasets, snapshots, clones, bookmarks, MOS props
│       │   │   ├── vz_dmu.c        # objset iteration, dnode info, ZAP, znode/SA, path lookup
│       │   │   ├── vz_block.c      # indirect block tree walk, blkptr decode, zio_read
│       │   │   └── vz_alloc.c      # metaslabs, space maps, histograms
│       │   └── src/lib.rs
│       ├── zpool-core/             # Safe Rust wrappers, domain models, PoolManager
│       └── server/                 # Axum REST/SSE server + optional embedded frontend assets
├── frontend/
│   ├── package.json                # React 19, TypeScript, Vite, React Router, TanStack Query
│   └── src/
│       ├── api/                    # Typed API client & query hooks
│       ├── components/             # Reusable BlkptrBadge, DvaLink, ObjectLink, HexViewer, NvlistTree
│       ├── pages/                  # PoolOverview, LabelView, DatasetView, ObjectView, BlockView, MetaslabView
│       └── routes.tsx              # Deep-linkable URL schema
└── scripts/
    └── create-test-pool.sh         # Builds small file-backed ZFS fixture pools for dev/tests
```

---

## ZFS Data Model & Interactive UI Map

Each layer corresponds to specific `zdb` capabilities and links seamlessly to adjacent layers:

| Layer | `zdb` Equivalent | Structures Exposed | Interactive UI Views |
| :--- | :--- | :--- | :--- |
| **1. Pool & Vdev Topology** | `zdb -C`, `zdb -e` | Pool config nvlist, GUID, TXG, state, ashift, vdev tree (root, mirror, raidz, draid, special, log, cache, spare) | Pool picker, visual Vdev topology tree, collapsible nvlist property inspector |
| **2. Labels & Uberblocks** | `zdb -l`, `zdb -u` | 4 vdev labels (`L0`–`L3`), label nvlist, 128 uberblock slots, active uberblock, root `blkptr_t` | Label comparison tabs, sortable uberblock ring timeline (highlighting active TXG), clickable root `blkptr_t` -> MOS |
| **3. MOS & DSL Hierarchy** | `zdb -d`, `zdb -dd` | MOS (`objset 0`), Object Directory (obj 1), `dsl_dir`, `dsl_dataset`, snapshots, clones, bookmarks, feature flags | Dataset/snapshot hierarchy tree, pool feature flags table, one-click jump to underlying MOS dnodes and dataset objsets |
| **4. Objsets & Dnodes** | `zdb -ddd`, `zdb -dddd`, `zdb -O` | Paginated objects (`dmu_object_next`), DMU object type, bonus type/len, `nlevels`, `indblkshift`, `datablksz`, sizes, path-to-object lookup | Filterable/paginated object table, POSIX path resolver bar (`/path/to/file` -> znode), dnode header & bonus summary |
| **5. Typed Object Viewers** | `zdb.c` `object_viewer_t` | ZAP (micro/fat), ZPL directory, Znode + SA (mode, uid/gid, timestamps, symlink, xattrs), BPOBJ/deadlist, packed nvlist, raw data | Context-aware object inspector with auto-linked object IDs (e.g., clicking a directory entry jumps to its child znode) |
| **6. Block Tree & Raw Blocks** | `zdb -ddddd`, `zdb -R`, `zdb -E` | `blkptr_t` fields (DVAs, `L`/`P`/`A` sizes, compression, checksum, birth TXG, fill, embedded/gang/hole), indirect levels `L0`..`Ln`, raw/decompressed bytes | Expandable Merkle/indirect block tree, decoded `blkptr_t` drawer, `vdev:offset:size` reader with hex + ASCII view & checksum verification |
| **7. Allocation Internals** | `zdb -m`, `zdb -mm` | Metaslab groups, metaslabs, fragmentation metrics, space map entries (alloc/free segments, TXG, offset, length), histograms | Per-vdev metaslab grid/heatmap, space map segment table, free-space size histograms |
| **8. Advanced Diagnostics** | `zdb -b`, `zdb -i`, `zdb -D`, `zdb -T` | Full-pool block statistics, ZIL header & log records (`zdb_il.c`), DDT & BRT tables, historical TXG rewind (`spa_open_rewind`) | Background job runner with live SSE progress, block-type/compression charts, ZIL/DDT/BRT tables, TXG time-travel selector |

---

## REST API Design Sketch

All endpoints live under `/api/v1` and return JSON.

> **64-bit Integer Convention**: ZFS GUIDs, object IDs, TXGs, byte offsets, and checksums are
> `uint64_t` values that can exceed JavaScript's `Number.MAX_SAFE_INTEGER` ($2^{53} - 1$).
> All `u64` identifiers, offsets, and hashes will be serialized as **decimal strings** (with
> optional hex formatting fields where useful) so the TypeScript frontend never loses precision.

Core endpoints:

- **Discovery & Pool Lifecycle**
  - `GET /api/v1/pools` — List available pools (configured image directories + cachefile).
  - `POST /api/v1/pools/open` — Open a pool read-only (by name, image search dir, cachefile, or optional rewind `max_txg`).
  - `DELETE /api/v1/pools/{pool}` — Close an open pool session.
  - `GET /api/v1/labels?path=<dev_or_img>` — Read vdev labels `L0`–`L3` and uberblock ring without importing.
- **Topology & Metadata**
  - `GET /api/v1/pools/{pool}/summary` — Pool metadata, active uberblock, root `blkptr_t`, feature flags.
  - `GET /api/v1/pools/{pool}/vdevs` — Hierarchical vdev tree and config nvlists.
  - `GET /api/v1/pools/{pool}/datasets` — DSL dataset tree (filesystems, zvols, snapshots, clones, bookmarks).
- **Objsets, Objects & Paths**
  - `GET /api/v1/pools/{pool}/objsets/{objset_id}/objects?after=<cursor>&limit=<n>&type=<filter>` — Cursor-paginated object list via `dmu_object_next`.
  - `GET /api/v1/pools/{pool}/objsets/{objset_id}/objects/{obj_id}` — Dnode metadata, bonus data, and typed decoded payload (ZAP, Znode/SA, BPOBJ, nvlist, etc.).
  - `GET /api/v1/pools/{pool}/objsets/{objset_id}/resolve?path=<posix_path>` — Resolve a filesystem path to its znode object ID (`zdb -O`).
- **Block Trees & Raw Block Reading**
  - `GET /api/v1/pools/{pool}/objsets/{objset_id}/objects/{obj_id}/blocks?level=<l>&blkid=<id>&limit=<n>` — Lazy expansion of a dnode's indirect/data block tree.
  - `POST /api/v1/pools/{pool}/blocks/read` — Read a block by `blkptr_t` or `vdev:offset:psize:lsize` with options (`decompress`, `verify_checksum`, `parse_indirect`, `raw_hex`).
- **Allocation & Background Jobs**
  - `GET /api/v1/pools/{pool}/vdevs/{vdev_id}/metaslabs` — Metaslab list, stats, and histograms.
  - `GET /api/v1/pools/{pool}/vdevs/{vdev_id}/metaslabs/{ms_id}/spacemap?offset=<n>&limit=<n>` — Paginated space map entries.
  - `POST /api/v1/pools/{pool}/jobs/block-stats` & `GET /api/v1/jobs/{job_id}/events` — Asynchronous pool-wide traversal (`zdb -b`) with SSE progress updates.

---

## Phased Implementation Plan

Each phase delivers a complete, testable vertical slice.

### Phase 0: Build System, Test Fixtures & `libzpool` FFI Spike
- Initialize the Cargo workspace (`backend/`) and Vite + React + TypeScript app (`frontend/`).
- Create `scripts/create-test-pool.sh` to generate small, reproducible file-backed ZFS pool
  images (files, directories, symlinks, xattrs, snapshots, clones, compressed blocks,
  mirror/raidz layouts) so development and CI never require touching live system pools.
- Implement `crates/zpool-sys` `build.rs` using `pkg-config` (`libzfs_core`) + `-lzpool` +
  `-DDEBUG -UNDEBUG -DZFS_DEBUG`.
- Build a minimal C shim (`vz_pool.c`) and Rust smoke-test binary that runs:
  `kernel_init(SPA_MODE_READ)` -> `zpool_find_config` -> `spa_import` -> `spa_open` ->
  print pool name, GUID, and active uberblock TXG -> `spa_close` -> `kernel_fini`.
- **Exit criteria**: `cargo test` passes against a file-backed fixture pool without segfaults
  or memory/ABI errors.

### Phase 1: Backend Server Foundation & Pool / Vdev / Uberblock Explorer
- Implement `zpool-core` (`PoolManager`, worker thread pool, RAII `SpaHandle`, error mapping,
  `serde` models with string-encoded `u64`s).
- Extend C shim with `vz_label.c` (read `vdev_label_t` `L0`–`L3` and all 128 uberblocks)
  and full vdev tree + nvlist-to-JSON conversion.
- Stand up `crates/server` (`axum` + `tower-http`, bound to `127.0.0.1` by default) with
  discovery, open/close, summary, vdev tree, and label endpoints.
- Build the initial React frontend shell: layout/navigation, pool switcher (supporting image
  dirs and cachefile), interactive Vdev Topology view, Nvlist inspector, and Uberblock Ring
  table with clickable root `blkptr_t`.
- **Exit criteria**: Open a fixture pool in the browser, inspect its vdev hierarchy, nvlist
  config, labels, and uberblocks, and verify all values match `zdb -C`, `zdb -l`, and `zdb -u`.

### Phase 2: MOS, Dataset Hierarchy & Paginated Object Browser
- Implement `vz_dsl.c` to walk the pool's DSL hierarchy (`dsl_pool`, `dsl_dir`,
  `dsl_dataset`, snapshots, clones, bookmarks) and pool feature flags.
- Implement `vz_dmu.c` for objset opening (`dmu_objset_own` / `dmu_objset_own_obj`),
  cursor-based object iteration (`dmu_object_next`), dnode metadata (`dmu_object_info_from_dnode`),
  and POSIX path resolution (mirroring `dump_path_impl` in `zdb.c`).
- Add frontend views:
  - Dataset & Snapshot tree sidebar with instant jump to MOS (`objset 0`) or any dataset objset.
  - Paginated, type-filterable Object Table and POSIX Path Lookup bar.
  - Dnode summary page showing DMU type, bonus info, block geometry, and birth TXG.
- **Exit criteria**: Navigate from the root uberblock -> MOS -> root `dsl_dir` -> a dataset
  -> resolve a file path -> inspect its dnode, matching `zdb -d` through `zdb -dddd` and `zdb -O`.

### Phase 3: Typed Object Viewers, Block Tree Explorer & Hex Inspector
- Extend `vz_dmu.c` with typed object decoders mirroring `zdb.c`:
  - **ZAP** (`zap_cursor_init` / `zap_cursor_retrieve`): microzap & fatzap key/value pairs + stats.
  - **ZPL Directory**: decode `ZFS_DIRENT_OBJ` and `ZFS_DIRENT_TYPE` so entries link directly to child znodes.
  - **Znode & SA** (`sa_setup` / `sa_handle_get`): mode, uid/gid, timestamps, size, parent, symlink target, xattrs.
  - **BPOBJ / Deadlist** and **packed nvlist** objects.
- Implement `vz_block.c`:
  - Decode `blkptr_t` (DVAs, sizes, compression, checksum, birth TXG, fill, embedded, gang, hole).
  - Lazy indirect block tree traversal (`L_n` -> ... -> `L0`) from `dnode_phys_t.dn_blkptr`.
  - Raw & decompressed block reading (`zio_read` / `dmu_buf_hold`) with checksum verification.
- Build frontend components:
  - Reusable `BlkptrCard`, `DvaLink`, `ObjectLink`, and `HexViewer` (hex + ASCII + selectable byte ranges).
  - Interactive expandable Block Tree for any dnode; clicking any `blkptr_t` opens the Block Inspector.
  - Standalone `zdb -R` style Block Reader modal/page for arbitrary `vdev:offset:size` queries.
- **Exit criteria**: Browse a ZFS filesystem directory tree purely via ZAP/Znode links, expand
  a multi-level file's indirect block tree, and inspect both raw compressed bytes and
  decompressed file contents with verified checksums.

### Phase 4: Allocation Internals (Metaslabs & Space Maps)
- Implement `vz_alloc.c` to inspect `metaslab_group_t`, `metaslab_t`, range tree /
  fragmentation histograms, and paginate `space_map_iterate` entries (alloc/free segments,
  TXG, offset, length), including log space maps.
- Build frontend Metaslab Overview (per-vdev grid/heatmap colored by utilization and
  fragmentation) and Space Map Segment Explorer (filterable by TXG / alloc vs free).
- **Exit criteria**: Inspect metaslab allocation state and space map entries matching `zdb -m` / `zdb -mm`.

### Phase 5: Advanced `zdb` Features, Search & Polish
- **Async Background Jobs + SSE**: Pool-wide block traversal and histograms (`zdb -b`) by
  block type, level, compression ratio, and size bins (`lsize`/`psize`/`asize`) with live
  progress and cancellation.
- **Additional Low-Level Inspectors**:
  - ZIL header and intent log record viewer (based on `cmd/zdb/zdb_il.c`).
  - DDT (dedup table) and BRT (block cloning reference table) inspectors.
  - Historical TXG rewind support (`spa_open_rewind` with `ZPOOL_LOAD_REQUEST_TXG`).
- **Global Quick-Jump Bar**: Type an object ID, dataset path, `dataset:/path`, or `vdev:offset:size`
  spec to jump directly to the corresponding view.
- **Single-Binary / Production Packaging**: Option to serve the built React bundle directly
  from the Rust binary for easy local deployment.

---

## Testing, Verification & Security

- **Fixture-Driven Integration Tests**: Run automated Rust integration tests against the
  file-backed pool images from `scripts/create-test-pool.sh`, cross-checking parsed JSON
  output (GUIDs, uberblocks, dataset IDs, object counts, ZAP entries, block pointers) against
  ground-truth output from the system `zdb` CLI.
- **Frontend Tests**: TypeScript type-checking (`tsc --noEmit`), component tests for `u64`
  formatting/decoding, hex viewer, and deep-link routing.
- **Security Posture**:
  - Bind the HTTP server strictly to `127.0.0.1` by default (never `0.0.0.0` without explicit
    opt-in), since inspecting host pools may require elevated privileges (`root` or `disk` group).
  - Restrict label/image inspection paths to explicitly configured roots (or require an explicit
    CLI flag to enable host device access).
  - Enforce read-only `SPA_MODE_READ` unconditionally at the C shim boundary.

---

## Reference Material

- Local OpenZFS source tree: `/tank/externsrc/openzfs/zfs/`
- `zdb` reference implementation: `/tank/externsrc/openzfs/zfs/cmd/zdb/zdb.c` and
  `/tank/externsrc/openzfs/zfs/cmd/zdb/zdb_il.c`
- System ZFS headers: `/usr/include/libzfs/` and `/usr/include/libspl/`

