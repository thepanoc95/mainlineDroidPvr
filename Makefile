# Root Makefile: orchestrate the on-device (Android) and chroot (glibc) builds.
#
# Common targets:
#   make            - build Android binaries + chroot client/ICD
#   make android    - build Android binaries only
#   make client     - build chroot-side binaries only
#   make clean      - clean all subprojects

.PHONY: all android client clean help

all: android client

android:
	$(MAKE) -C bridge android
	$(MAKE) -C userspace
	$(MAKE) -C vulkan pvr_vk_server pvr_vk_client_android

client:
	$(MAKE) -C bridge client
	$(MAKE) -C vulkan pvr_vk_client libvulkan_pvr.so

clean:
	$(MAKE) -C bridge clean
	$(MAKE) -C userspace clean
	$(MAKE) -C vulkan clean

help:
	@echo "Targets: all, android, client, clean"
