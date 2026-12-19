#!/usr/bin/env bash
# Install chroot-side artifacts (glibc client + ICD shim).
# Run INSIDE the proot-distro ubuntu chroot as root.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
mkdir -p /usr/local/bin /usr/local/lib/vulkan

cc -O2 -Wall -Wextra -I"$ROOT/include" -o /usr/local/bin/pvr_vk_client "$ROOT/src/vk_client.c"
cc -O2 -Wall -Wextra -fPIC -I"$ROOT/include" -c "$ROOT/src/vk_icd.c" -o /usr/local/lib/libvulkan_pvr.so.o
ld -shared -o /usr/local/lib/libvulkan_pvr.so /usr/local/lib/libvulkan_pvr.so.o
rm -f /usr/local/lib/libvulkan_pvr.so.o

cat > /usr/local/lib/vulkan/pvr_icd.json <<JSON
{
  "file_format_version": "1.0.0",
  "ICD": {
    "library_path": "/usr/local/lib/libvulkan_pvr.so",
    "api_version": "1.0.0"
  }
}
JSON
chmod 0644 /usr/local/lib/vulkan/pvr_icd.json
echo "Installed pvr_vk_client and libvulkan_pvr.so"
