#!/system/bin/sh
# Smoke-test the Android-side Vulkan RPC server on device.
ROOT=/data/data/com.termux/files/home/mainlineDroidPvr/vulkan
SOCK=${1:-/data/data/com.termux/files/home/pvr-vk.sock}
rm -f "$SOCK"
"$ROOT/pvr_vk_server" "$SOCK" >/data/data/com.termux/files/home/pvr_vk_server.log 2>&1 &
PID=$!
sleep 1
"$ROOT/pvr_vk_client_android" -s "$SOCK" info
echo "=== server log ==="
grep -v '^WARNING' /data/data/com.termux/files/home/pvr_vk_server.log | tail -40
kill $PID 2>/dev/null || true
