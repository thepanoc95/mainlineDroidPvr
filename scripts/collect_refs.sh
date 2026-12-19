#!/usr/bin/env bash
# Collect reference info from a rooted Android device.
# Usage: ./scripts/collect_refs.sh [output_dir]
set -euo pipefail
OUT="${1:-./reference_dump_$(date +%Y%m%d_%H%M%S)}"
mkdir -p "$OUT"

run() { echo "# $*" >> "$OUT/commands.txt"; su -c "$*" > "$OUT/$(echo "$1" | tr '/ ' '__' | tr -cd 'A-Za-z0-9._-').txt" 2>&1 || true; }

su -c 'getprop' > "$OUT/getprop.txt" 2>&1 || true
su -c 'uname -a' > "$OUT/uname.txt" 2>&1 || true
su -c 'cat /proc/cpuinfo' > "$OUT/cpuinfo.txt" 2>&1 || true
su -c 'ls -la /dev/dri /dev/pvr_sync' > "$OUT/dev.txt" 2>&1 || true
su -c 'ls -la /vendor/lib64/egl/mt6855 /vendor/lib/egl/mt6855' > "$OUT/egl_libs.txt" 2>&1 || true
su -c 'ls -la /vendor/firmware/rgx.* 2>/dev/null' > "$OUT/firmware.txt" 2>&1 || true
su -c 'find /sys -name "*rgx*" -o -name "*pvr*"' > "$OUT/sysfs_pvr.txt" 2>&1 || true
su -c 'lsmod 2>/dev/null; echo ===; ls /sys/module | grep -i pvr' > "$OUT/modules.txt" 2>&1 || true
su -c 'cat /sys/firmware/devicetree/base/soc/rgx@13000000/compatible 2>/dev/null | tr "\0" "\n"' > "$OUT/dt_compatible.txt" 2>&1 || true
su -c 'ls /vendor/lib64/hw | grep -iE "gralloc|vulkan|gpu"' > "$OUT/hw_libs.txt" 2>&1 || true

echo "Collected to $OUT"
echo "NOTE: Do not redistribute proprietary blobs."
