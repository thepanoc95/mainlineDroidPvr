# Build both sides.
# Android/bionic daemon (run on device, as root):
#   make android
# Glibc/musl client (run inside chroot):
#   make client
#
# On Termux you can build the android daemon directly:
#   make android CC=clang TARGET=aarch64-linux-android36

CC_ANDROID ?= clang
TARGET ?= aarch64-linux-android36
CC_LINUX ?= cc

CFLAGS_COMMON := -O2 -Wall -Wextra -Iinclude

all: android

android: pvr_bridge_daemon

pvr_bridge_daemon: src/daemon.c include/pvr_bridge_proto.h
	$(CC_ANDROID) --target=$(TARGET) $(CFLAGS_COMMON) -o $@ src/daemon.c -L/system/lib64 -ldl -lm

client: pvr_bridge_client

pvr_bridge_client: src/client.c include/pvr_bridge_proto.h
	$(CC_LINUX) $(CFLAGS_COMMON) -o $@ src/client.c

kms_present: src/kms_present.c include/pvr_bridge_proto.h
	$(CC_LINUX) $(CFLAGS_COMMON) -o $@ src/kms_present.c -ldrm $(shell pkg-config --cflags --libs libdrm 2>/dev/null)

clean:
	rm -f pvr_bridge_daemon pvr_bridge_client pvr_kms_present

.PHONY: all android client clean kms_present
