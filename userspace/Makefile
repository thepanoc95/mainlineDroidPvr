# Build on-device (Termux) using Android clang. Runs against proprietary
# PowerVR kernel module (pvrsrvkm_mt6855_sec) and vendor EGL/GLES libs.
# No SurfaceFlinger / no Android WindowManager required.

CC ?= clang
TARGET ?= aarch64-linux-android36
CFLAGS := --target=$(TARGET) -O2 -Wall -Wextra -fPIC -I./include
LDFLAGS := -L/system/lib64 -ldl -lm -landroid

# Optional: link against vendor libdrm for DRM/KMS display mode
VENDOR_LIBS := -L/vendor/lib64

BINS := pvr_info pvr_offscreen

all: $(BINS)

pvr_info: pvr_info.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

pvr_offscreen: pvr_offscreen.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

clean:
	rm -f $(BINS) *.o *.ppm *.png

.PHONY: all clean
