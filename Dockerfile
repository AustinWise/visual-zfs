# syntax=docker/dockerfile:1

# --- Stage 1: Build the React + TypeScript frontend ---
FROM node:26-trixie AS frontend-builder

ENV DEBIAN_FRONTEND=noninteractive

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
        nginx \
        supervisor \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app

COPY --from=backend-builder /src/backend/target/release/visual-zfs-server /usr/local/bin/visual-zfs-server
COPY --from=frontend-builder /src/frontend/dist /app/static
COPY docker/nginx.conf /etc/visual-zfs/nginx.conf
COPY docker/supervisord.conf /etc/visual-zfs/supervisord.conf

USER ubuntu:ubuntu

ENV RUST_LOG=info

EXPOSE 8080

ENTRYPOINT ["/usr/bin/supervisord", "-c", "/etc/visual-zfs/supervisord.conf"]
