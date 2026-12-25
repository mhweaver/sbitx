#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
TMP_HOME="$(mktemp -d /tmp/sbitxd-int-home-XXXXXX)"
HTTP_PORT=18080
RIG_PORT=14532
PASSKEY="secret"
DB_PATH="$TMP_HOME/test.db"

cleanup() {
  if [ -n "${DAEMON_PID:-}" ]; then
    kill "$DAEMON_PID" 2>/dev/null || true
    wait "$DAEMON_PID" 2>/dev/null || true
  fi
  rm -rf "$TMP_HOME"
}
trap cleanup EXIT

mkdir -p "$TMP_HOME/sbitx/data"
cp "$ROOT_DIR/data/default_settings.ini" "$TMP_HOME/sbitx/data/"
cp "$ROOT_DIR/data/default_hw_settings.ini" "$TMP_HOME/sbitx/data/"

HOME="$TMP_HOME" "$ROOT_DIR/sbitxd-mock" \
  --mock-hw --sim-rf \
  --port "$HTTP_PORT" \
  --rigctld-port "$RIG_PORT" \
  --passkey "$PASSKEY" \
  --watchdog-ms 1200 \
  --db "$DB_PATH" \
  --web-root "$ROOT_DIR/web-ui" \
  >"$TMP_HOME/daemon.log" 2>&1 &
DAEMON_PID=$!

# Wait for health endpoint
for _ in $(seq 1 60); do
  if curl -sf "http://127.0.0.1:$HTTP_PORT/api/v1/health" >/dev/null 2>&1; then
    break
  fi
  sleep 0.1
done

SBITXD_HTTP_PORT="$HTTP_PORT" \
SBITXD_RIG_PORT="$RIG_PORT" \
SBITXD_PASSKEY="$PASSKEY" \
node "$ROOT_DIR/tests/integration/test_daemon.mjs"
