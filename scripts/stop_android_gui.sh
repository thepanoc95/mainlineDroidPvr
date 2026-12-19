#!/system/bin/sh
# Stop Android framework to free DRM/KMS master for a Linux compositor.
# KEEP A ROOT ADB/TERMUX SHELL OPEN BEFORE RUNNING THIS.
set -x
stop
# On some devices surfaceflinger restarts; be explicit.
stop surfaceflinger 2>/dev/null || true
stop zygote 2>/dev/null || true
stop zygote_secondary 2>/dev/null || true
sleep 1
echo "Android GUI stopped. DRM/KMS should be free."
echo "To bring it back: start"
