# PowerVR BXM-8-256 (MT6855 / Moto G54 5G) - mainline-oriented driver scaffold

This repository is a **scaffold / bring-up starting point** for a non-Android
(non-SurfaceFlinger) Linux graphics stack for the Imagination PowerVR
**BXM-8-256** GPU found on MediaTek **MT6855** (Motorola *cancunf* / Moto G54 5G).

It is **not** a working mainline driver. A production driver requires
firmware/protocol compatibility work and substantial reverse engineering or
vendor documentation (Imagination DDK protocol, BVNC-specific microcode format,
power/clock/reset integration for the MTK SoC).

## What this device is (from on-device evidence)

- Device: `moto g54 5G` (`cancunf`, MT6855V/AZA)
- Kernel: `5.10.240-DragonHeart` (Android vendor kernel, aarch64)
- GPU DT node: `rgx@13000000` compatible `mediatek,rgx` (reg `0x13000000`)
- IRQ name: `RGX`
- Vendor kernel module: `pvrsrvkm_mt6855_sec.ko` (Imagination Technologies)
  - depends on: `mtk_gpufreq_wrapper`, `mtk_gpu_hal`, `ged`, `mtk_tinysys_ipi`, `gpueb`
  - exports DRM symbols (`drm_dev_*`, `drm_ioctl`, etc.) and PVR bridge/ioctl paths
- Firmware blobs: `/vendor/firmware/rgx.fw`, `/vendor/firmware/rgx.sh`
  - FW strings show Rogue/Volcanic firmware sources (`rgxfw_*.c`, `volcanic/rgxfw_*.c`)
  - build path indicates `m1.15RTM26133109`, `mt6855`
- Userspace blobs (Android): `libGLES*_mtk.so`, `vulkan.mtk.so`, `gralloc.rogue.so`,
  `libmpvr.so`, `libgpudataproducer.so`, etc. (MEOW/EGL/GLES stack)
- GPU identification from GLES strings: `PowerVR B-Series BXM-8-256`

## Why "just implement it" is not realistic

A functional driver needs all of these to match:

1. **Kernel <-> firmware protocol** (KCCB/CCB, init, power, HWR, context switch).
2. **BVNC-specific register/feature layout** for BXM-8-256 (Volcanic/B-Series).
3. **MTK platform integration** (clocks, power domains, gpueb/tinysys IPI, GED, OPP).
4. **Firmware loading/validation** for the exact `rgx.fw`/`rgx.sh` format.
5. **Userspace API** (Mesa `pvr` Gallium/Vulkan driver) compatible with the same FW/ABI.

Upstream Linux has no BXM mainline DRM driver; upstream Mesa's `pvr` driver targets
selected Rogue GPUs and is not a drop-in for this MTK BXM + vendor FW ABI.

## What this scaffold provides

- `kernel/` - a **mainline-style out-of-tree DRM driver skeleton** (`pvr_bxm_mtk`)
  that binds the DT node, maps registers/IRQ, requests firmware, and exposes a DRM
  render node. It contains clearly marked TODOs where the real PVR/MTK protocol
  must be implemented.
- `kernel/dt/` - device tree binding draft and example node.
- `scripts/` - scripts to collect reference blobs/info from a rooted device.
- `docs/` - device analysis and bring-up plan.
- `userspace/` - notes for a non-SurfaceFlinger stack (DRM/KMS + GBM + Mesa).
- `vulkan/` - typed Unix-socket Vulkan discovery bridge (Android server +
  chroot ICD shim + client).
- `bridge/` - GLES/dmabuf bridge helpers.
- `session/` - chroot session/init helpers.

## Non-SurfaceFlinger direction

The Android stack on this device uses SurfaceFlinger + HWC + gralloc.rogue +
PVR userspace. A native Linux (non-SurfaceFlinger) stack would be:

- DRM/KMS display (MTK DRM/KMS driver) for scanout
- DRM render node for GPU (`/dev/dri/renderD*`)
- Mesa GBM + EGL/GLES/Vulkan (would require Mesa PVR BXM support)
- Wayland compositor (wlroots/sway, Weston, etc.) or direct KMS apps

This repo focuses on the **GPU kernel side**; display is separate (MTK DISP).

## Build (skeleton, for development only)

The skeleton is written against mainline kernel APIs (6.x style) but will **not**
produce a functional GPU without the TODO implementations. To build against a
kernel tree:

```sh
make -C /path/to/kernel M=$PWD/kernel modules
```

A root `Makefile` is provided to orchestrate the on-device (Android) and
chroot (glibc) builds:

```sh
make          # build Android binaries + chroot client/ICD
make android  # build Android binaries only
make client   # build chroot-side binaries only
make clean
```

## Legal / safety

- Do not distribute proprietary vendor firmware/blobs.
- Use `scripts/collect_refs.sh` on your own device to extract references locally.
- This project aims for a clean-room mainline-style interface, not copying vendor code.
