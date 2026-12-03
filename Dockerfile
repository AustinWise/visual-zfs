# syntax=docker/dockerfile:1

# --- Stage 1: Build the React + TypeScript frontend ---
FROM ubuntu:26.04 AS frontend-builder

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates \
        nodejs \
        npm \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src/frontend

COPY frontend/package.json frontend/package-lock.json ./
RUN npm ci

COPY frontend/ ./
RUN npm run build


# --- Stage 2: Build the Rust backend + libzpool C shim ---
FROM ubuntu:26.04 AS backend-builder

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential \
        ca-certificates \
        cargo \
        clang \
        libclang-dev \
        libzfslinux-dev \
        pkg-config \
        rustc \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src

# Include OpenZFS headers used as a fallback by zpool-sys/build.rs
COPY third_party/zfs/include ./third_party/zfs/include
COPY backend ./backend

WORKDIR /src/backend
RUN cargo build --release --locked --bin visual-zfs-server


# --- Stage 3: Minimal Ubuntu 26.04 runtime image ---
FROM ubuntu:26.04 AS runtime

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates \
        libnvpair3linux \
        libzfs7linux \
        libzpool7linux \
    && rm -rf /var/lib/apt/lists/* \
    && groupadd --system --gid 10001 visualzfs \
    && useradd --system --uid 10001 --gid visualzfs --home-dir /app --shell /usr/sbin/nologin visualzfs

WORKDIR /app

COPY --from=backend-builder /src/backend/target/release/visual-zfs-server /usr/local/bin/visual-zfs-server
COPY --from=frontend-builder --chown=visualzfs:visualzfs /src/frontend/dist /app/static
COPY --chown=visualzfs:visualzfs test-data /app/test-data

USER visualzfs:visualzfs

ENV HOST=0.0.0.0 \
    PORT=8080 \
    RUST_LOG=info

EXPOSE 8080

ENTRYPOINT ["/usr/local/bin/visual-zfs-server", "--static-dir", "/app/static", "--image-dir", "/app/test-data"]
