# PVR BXM bridge (Android daemon + chroot client)

This lets a **mainline-distro userland running in a chroot** use the proprietary
PowerVR/MediaTek GPU stack **without linking against bionic** and without
accessing `/vendor` from inside the chroot.

## How it works

```
[chroot: glibc/musl userland]
   pvr_bridge_client  --unix socket-->  pvr_bridge_daemon (Android, root, bionic)
                                              |
                                              +--> /system/lib64/libEGL.so -> vendor PVR stack
                                              +--> pvrsrvkm_mt6855_sec kernel module (/dev/dri/*, /dev/pvr_sync)
```

- **Daemon** (`pvr_bridge_daemon`): runs on Android as root. It dlopen()s the
  Android EGL/GLES stack (which loads the proprietary PVR BXM-8-256 driver),
  renders/executes requests, and returns results over a Unix socket.
- **Client** (`pvr_bridge_client`): built with a normal glibc/musl toolchain
  inside the chroot. It only needs Unix sockets; no bionic, no vendor libs.

The socket can be placed on a path visible inside the chroot (e.g. bind-mount
`/data/local/tmp` or put the socket under the chroot mount).

## Build

Android daemon (on-device/Termux):
```sh
cd bridge
make android CC=clang TARGET=aarch64-linux-android36
```

Chroot client (inside your mainline distro chroot):
```sh
cd bridge
make client CC=gcc
```

## Run

On Android (root), start daemon:
```sh
su -c '/path/pvr_bridge_daemon /data/local/tmp/pvr-bridge.sock &'
```

Inside chroot (make sure the socket path is visible):
```sh
./pvr_bridge_client -s /data/local/tmp/pvr-bridge.sock info
./pvr_bridge_client -s /data/local/tmp/pvr-bridge.sock triangle /tmp/tri.ppm 256 256
```

## Protocol

See `include/pvr_bridge_proto.h`. Simple framed messages:
`[pvr_bridge_msg header][payload]`. Current commands: `PING`, `GET_INFO`,
`RENDER_TRIANGLE` (returns a PPM image). Extend with shareable dma-buf/fence
passing for real zero-copy composition.

## Security / limits

- The socket is `0666` by default for bring-up; tighten permissions/peer creds.
- This is a proof-of-concept. A real design should pass dmabufs/fences (SCM_RIGHTS)
  instead of copying pixels, and expose a stable API (EGLStream-like, Wayland
  buffer protocol, or a custom render-node proxy).
- The daemon owns the bionic/vendor GPU context; crashes take down clients.
