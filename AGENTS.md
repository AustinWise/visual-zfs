# Things to do when changing code

## Backend Changes

When making changes to the Rust code in the `backend` directory, ensure that
all tests pass, all lints are clean, and code is properly formatted:

```bash
cargo clippy --manifest-path backend/Cargo.toml  --fix --allow-dirty
cargo clippy --manifest-path backend/Cargo.toml  --all-targets --all-features -- -D warnings
cargo fmt --manifest-path backend/Cargo.toml --all
cargo test --manifest-path backend/Cargo.toml --workspace
```

## Frontend changes

When changing typescript in the `frontend` directory, ensure that the TypeScript
code is correctly typed:

```bash
npm --prefix frontend run typecheck
```

## API changes

The source of truth of the API is in `backend/crates/api/src/lib.rs`. When changing
that file or `backend/crates/zpool-core/src/models.rs`, propagate the changes from
Rust to TypeScript by running this command:

```bash
npm --prefix frontend run sync:api
```

This will update `frontend/openapi.json` and `frontend/src/api/schema.d.ts`.

# Architecture Overview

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
│  crates/server      – Dropshot HTTP REST server                      │
│  crates/api         – Dropshot API trait & request/response types    │
│  crates/openapi     – OpenAPI spec generator & drift-check CLI       │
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

# Repository Layout

```text
visual-zfs/
├── README.md
├── backend/
│   ├── Cargo.toml                  # Rust workspace
│   └── crates/
│       ├── api/                    # Dropshot API trait & request/response types
│       ├── openapi/                # OpenAPI 3.0.3 spec generator & drift-check CLI
│       ├── zpool-sys/              # build.rs + C shim (csrc/) + unsafe FFI bindings
│       ├── zpool-core/             # Safe Rust wrappers, domain models, PoolManager
│       └── server/                 # Dropshot HTTP REST server
├── docker/                         # Nginx config template + single-container entrypoint
├── frontend/
│   ├── openapi.json                # Generated OpenAPI 3.0.3 spec (checked via crates/openapi)
│   ├── package.json                # React 19, TypeScript, Vite, openapi-fetch, TanStack Query
│   └── src/
│       ├── api/                    # Generated schema.d.ts + typed openapi-fetch client & hooks
│       ├── components/             # Reusable BlkptrBadge, DvaLink, ObjectLink, HexViewer, NvlistTree
│       ├── pages/                  # PoolOverview, LabelView, DatasetView, ObjectView, BlockView, MetaslabView
│       └── routes.tsx              # Deep-linkable URL schema
└── test-data/                      # Contains RAW zfs vdevs of several different ZFS pools.
    └── simple-pool/                # A simple pool with a single vdev
```


# ZFS Data Model & Interactive UI Map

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

## Reference Material

- Local OpenZFS source tree: `third_party/zfs/`
- `zdb` reference implementation: `third_party/zfs/cmd/zdb/zdb.c` and
  `third_party/zfs/cmd/zdb/zdb_il.c`
- System ZFS headers: `/usr/include/libzfs/` and `/usr/include/libspl/`
