# Wayland session helper for mainline chroot (no bionic in chroot)

This adds two small helpers:

- `pvr-init` — minimal **init/OpenRC shim** for chroots (creates `/run/openrc/softlevel`, `rc-service`, `rc-status`, `openrc`, starts a few services).
- `pvr-session` — sets up Wayland-ish chroot environment, starts dbus/seatd if present, checks the PVR bridge socket, then runs a mode (`demo`, `weston`, `sway`, or arbitrary command).

The chroot side never links against bionic; it only uses POSIX + Unix sockets (and libdrm for the KMS presenter).

## Build / install

### pvr-init (already built for Android target; build a glibc one in chroot)

Inside chroot (Ubuntu):
```sh
apt-get install -y gcc libc6-dev libdrm-dev pkg-config
cd /data/data/com.termux/files/home/mainlineDroidPvr/session
bash install.sh /usr/local/bin
```

If `proot-distro login ubuntu` is used from Termux, run that command from inside the Ubuntu shell.

### On Android (Termux host), daemon stays on bionic/vendor side

```sh
cd /data/data/com.termux/files/home/mainlineDroidPvr/bridge
make android CC=clang TARGET=aarch64-linux-android36
```

## Full bring-up flow

1. On Android, stop GUI to free KMS master (keep root shell open):
   ```sh
   su -c 'sh /data/data/com.termux/files/home/mainlineDroidPvr/scripts/stop_android_gui.sh'
   ```
2. Start the bionic-side PVR bridge daemon:
   ```sh
   su -c '/data/data/com.termux/files/home/mainlineDroidPvr/bridge/pvr_bridge_daemon /data/local/tmp/pvr-bridge.sock &'
   ```
3. In chroot, ensure the socket path is visible. With `proot-distro`, paths are usually shared via `/data`; verify:
   ```sh
   ls -l /data/local/tmp/pvr-bridge.sock
   ```
4. In chroot, run the session helper:
   ```sh
   pvr-session --socket /data/local/tmp/pvr-bridge.sock --mode demo --card /dev/dri/card0 --hold 10
   ```
   `demo` starts `pvr_kms_present`, which receives a PVR-rendered dmabuf from the daemon and scans it out on `/dev/dri/card0` (MTK).

   To try a real compositor:
   ```sh
   pvr-session --socket /data/local/tmp/pvr-bridge.sock --mode weston
   pvr-session --socket /data/local/tmp/pvr-bridge.sock --mode sway
   ```
   These require a **working GBM/EGL stack** in the chroot; stock PVR Android blobs are bionic-only and don't provide GBM, so expect to need a shim (libhybris-style) before weston/sway can use the GPU.
5. Restore Android GUI:
   ```sh
   su -c 'sh /data/data/com.termux/files/home/mainlineDroidPvr/scripts/start_android_gui.sh'
   ```

## What pvr-init emulates

- `/run/openrc/softlevel`
- `/run/openrc/{sysinit,boot,default,started}/`
- `/run/openrc/init.pid`
- `rc-status [--servicelist]`, `rc-service <name> <action>`, `openrc [runlevel]`
- Service pidfiles under `/run/pvr-init/svcs/`

Built-in service commands: `dbus`, `seatd`, `udev`; custom services via `/etc/pvr-init.d/<name>.cmd` containing a shell command.

## Caveats

- KMS master must be free: stop Android GUI first.
- pvr-init is a shim, not a real init; don't expect full OpenRC dependency semantics.
- `demo` is the tested path (PVR → dmabuf → KMS present). Weston/sway depend on a chroot-native EGL/GBM stack.
