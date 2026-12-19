#!/usr/bin/env bash
# Demo: start daemon (Android bionic, root), request dmabuf render, save PPM.
# Run from Termux: su -c "bash scripts/demo_dmabuf.sh"
set -euo pipefail
ROOT=/data/data/com.termux/files/home/mainlineDroidPvr
SOCK=/data/local/tmp/pvr-bridge.sock
OUT=${1:-$ROOT/triangle_dmabuf.ppm}

pkill -f pvr_bridge_daemon 2>/dev/null || true
rm -f "$SOCK"
"$ROOT/bridge/pvr_bridge_daemon" "$SOCK" > /tmp/pvr_bridge_daemon.log 2>&1 &
DAEMON_PID=$!
sleep 1
echo "daemon pid=$DAEMON_PID"

# Use the built client (bionic-compiled is fine on Android; for chroot use the glibc-built one)
"$ROOT/bridge/pvr_bridge_client_android" -s "$SOCK" info || true
"$ROOT/bridge/pvr_bridge_client_android" -s "$SOCK" dmabuf "$OUT" 256 256

kill "$DAEMON_PID" 2>/dev/null || true
echo "Output: $OUT"
