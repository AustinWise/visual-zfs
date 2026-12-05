#!/usr/bin/env bash
set -euo pipefail

PORT="${PORT:-8080}"
BACKEND_PORT="${BACKEND_PORT:-3000}"

sed \
    -e "s/__PORT__/${PORT}/g" \
    -e "s/__BACKEND_PORT__/${BACKEND_PORT}/g" \
    /etc/visual-zfs/nginx.conf.template > /tmp/nginx.conf

BACKEND_PID=""
NGINX_PID=""

cleanup() {
    local code="${1:-0}"
    trap - TERM INT
    if [[ -n "${NGINX_PID}" ]] && kill -0 "${NGINX_PID}" 2>/dev/null; then
        kill -TERM "${NGINX_PID}" 2>/dev/null || true
    fi
    if [[ -n "${BACKEND_PID}" ]] && kill -0 "${BACKEND_PID}" 2>/dev/null; then
        kill -TERM "${BACKEND_PID}" 2>/dev/null || true
    fi
    wait 2>/dev/null || true
    exit "${code}"
}

trap 'cleanup 0' TERM INT

/usr/local/bin/visual-zfs-server --bind "127.0.0.1:${BACKEND_PORT}" "$@" &
BACKEND_PID=$!

# Wait for visual-zfs-server (libzpool init) to bind before exposing Nginx on $PORT
READY=0
for _ in $(seq 1 600); do
    if ! kill -0 "${BACKEND_PID}" 2>/dev/null; then
        wait "${BACKEND_PID}"
        exit $?
    fi
    if (echo > "/dev/tcp/127.0.0.1/${BACKEND_PORT}") >/dev/null 2>&1; then
        READY=1
        break
    fi
    sleep 0.05
done

if [[ "${READY}" -ne 1 ]]; then
    echo "Timed out waiting for visual-zfs-server on 127.0.0.1:${BACKEND_PORT}" >&2
    cleanup 1
fi

/usr/sbin/nginx -g 'daemon off;' -c /tmp/nginx.conf &
NGINX_PID=$!

set +e
wait -n "${BACKEND_PID}" "${NGINX_PID}"
EXIT_CODE=$?
set -e

cleanup "${EXIT_CODE}"
