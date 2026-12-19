#!/usr/bin/env bash
# Install session helpers inside the chroot (run INSIDE chroot as root).
# Usage: bash install.sh [install_dir]
set -euo pipefail
INSTALL_DIR="${1:-/usr/local/bin}"
SRC_DIR="$(cd "$(dirname "$0")" && pwd)"
BRIDGE_DIR="$(cd "$SRC_DIR/../bridge" && pwd)"

mkdir -p "$INSTALL_DIR"
install -m 0755 "$SRC_DIR/pvr-init" "$INSTALL_DIR/pvr-init"
ln -sf pvr-init "$INSTALL_DIR/rc-status" 2>/dev/null || true
ln -sf pvr-init "$INSTALL_DIR/rc-service" 2>/dev/null || true
ln -sf pvr-init "$INSTALL_DIR/openrc" 2>/dev/null || true

install -m 0755 "$SRC_DIR/pvr-session" "$INSTALL_DIR/pvr-session"

# Build chroot-side binaries if source/toolchain available
if command -v gcc >/dev/null 2>&1; then
  gcc -O2 -Wall -Wextra -o "$INSTALL_DIR/pvr_bridge_client" "$BRIDGE_DIR/src/client.c" -I"$BRIDGE_DIR/include"
  gcc -O2 -Wall -Wextra -o "$INSTALL_DIR/pvr_kms_present" "$BRIDGE_DIR/src/kms_present.c" -I"$BRIDGE_DIR/include" -I/usr/include/libdrm -ldrm
else
  echo "WARNING: gcc not found; copy prebuilt glibc binaries manually."
fi
mkdir -p /run/pvr-init/svcs /run/openrc /etc/pvr-init.d

echo "Installed to $INSTALL_DIR"
