# Vulkan bridge (PowerVR BXM-8-256)

This directory contains a typed Unix-socket bridge between a mainline-distro
chroot and the Android/bionic Vulkan stack. The Android side owns the real
Vulkan loader and vendor ICD; the chroot side uses a small ICD shim
(`libvulkan_pvr.so`) that only exposes discovery and logical-device creation.
No bionic or vendor library is linked into the chroot.

## Files

- `src/vk_server.c` — Android/bionic RPC server.
- `src/vk_client.c` — chroot-side test client.
- `src/vk_icd.c` — chroot-side ICD shim.
- `include/pvr_vk_proto.h` — wire protocol and shared socket path.
- `include/vulkan/` — vendored Khronos Vulkan headers (exact ABI).
- `icd/pvr_icd.json` — loader manifest used by the chroot.
- `Makefile`, `install.sh`, `demo_server.sh` — build/install helpers.
- `src/test_gipa.c` — probe the GIPA/GDPA entry points.

## Build

On the device (Android/bionic toolchain):

```sh
make pvr_vk_server
make pvr_vk_client_android
```

Inside the chroot (glibc toolchain, via `proot-distro login ubuntu`):

```sh
make pvr_vk_client libvulkan_pvr.so
```

The Android server binary is `pvr_vk_server`; the chroot client is
`pvr_vk_client`, and the chroot ICD is `libvulkan_pvr.so`.

## Install in the chroot

Run inside the chroot as root:

```sh
bash vulkan/install.sh
```

This installs:

- `/usr/local/bin/pvr_vk_client`
- `/usr/local/lib/libvulkan_pvr.so`
- `/usr/local/lib/vulkan/pvr_icd.json`

## Bring-up

1. Start the Android server:

```sh
/data/data/com.termux/files/home/mainlineDroidPvr/vulkan/pvr_vk_server \
  /data/data/com.termux/files/home/pvr-vk.sock
```

2. In the chroot, enumerate with `vulkaninfo`:

```sh
export VK_ICD_FILENAMES=/usr/local/lib/vulkan/pvr_icd.json
vulkaninfo --summary
```

The client can also be used for direct queries:

```sh
pvr_vk_client -s /data/data/com.termux/files/home/pvr-vk.sock version
```

## Limitations

This bridge is discovery-only for now. Command buffers, images, buffers,
memory, sync objects, fences, and Wayland swapchain integration are not
proxied. The ICD returns safe no-op stubs for a few image/buffer/memory
entry points so `vulkaninfo` can complete enumeration without crashing.
