# Device / GPU findings (Moto G54 5G / MT6855 / cancunf)

Collected from the live device via `su -c`.

## SoC / device
- Model: moto g54 5G (XT2343)
- Codename: `cancunf`
- Platform: MediaTek MT6855 (`ro.board.platform=mt6855`, MT6855V/AZA)
- Android SDK: 36 / Android 16
- Kernel: `Linux 5.10.240-DragonHeart #12 SMP PREEMPT Sun Feb 15 17:40:24 +08 2026 aarch64`

## GPU
- Reported by GL: `PowerVR B-Series BXM-8-256`
- GL version: `OpenGL ES 3.2 build 1.15@6133110`
- EGL: `1.5 Android META-EGL` (vendor: Android/MTK)
- DT node: `/sys/firmware/devicetree/base/soc/rgx@13000000`
  - compatible: `mediatek,rgx`
  - reg: `0x13000000` (size 0x10000, from DT dump)
  - interrupt name: `RGX`
- DRM nodes: `/dev/dri/card0`, `/dev/dri/card1`, `/dev/dri/renderD128`
- Misc: `/dev/pvr_sync`

## Kernel modules (vendor)
- `pvrsrvkm_mt6855_sec` (Imagination) - depends on `mtk_gpufreq_wrapper, mtk_gpu_hal, ged, mtk_tinysys_ipi, gpueb`
- `mtk_gpu_hal`, `mtk_gpufreq_mt6855`, `mtk_gpufreq_wrapper`, `ged`, `gpueb`, etc.
- Driver exposes DRM symbols and PVR ioctls (strings show `drm_dev_*`, `pvr_drm_*`, RGX bridge names).

## Firmware / userspace blobs (vendor, do not redistribute)
- `/vendor/firmware/rgx.fw` (118784 bytes), `/vendor/firmware/rgx.sh` (707444 bytes)
- FW strings: `m1.15RTM26133109`, rogue/volcanic rgxfw sources, target mt6855.
- `/vendor/lib64/egl/mt6855/{libEGL_mtk.so,libGLESv1_CM_mtk.so,libGLESv2_mtk.so}`
- `/vendor/lib64/libIMGegl.so`, `libsrv_um.so`, `libusc.so`, `libglslcompiler.so`, `libufwriter.so`
- `/vendor/lib64/hw/{vulkan.mtk.so,gralloc.rogue.so}`
- `/vendor/lib64/libgpudataproducer.so`, `libgpud.so`, `libgpu_aux.so`

## Userspace probe result (this repo)

Running on-device as root, using Android EGL loader and pbuffer (no SurfaceFlinger):

```
GL_VENDOR   : Imagination Technologies
GL_RENDERER : PowerVR B-Series BXM-8-256
GL_VERSION  : OpenGL ES 3.2 build 1.15@6133110
```

`userspace/pvr_offscreen` rendered a triangle and wrote `triangle.ppm` successfully.
