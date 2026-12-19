# Build the pvr_vk_server (Android/bionic), pvr_vk_client (chroot glibc),
# libvulkan_pvr.so (chroot ICD shim), and the GIPA test helper.
CC ?= cc
CLANG ?= clang
TARGET ?= aarch64-linux-android36
CFLAGS ?= -O2 -Wall -Wextra -Iinclude

all: pvr_vk_server pvr_vk_client pvr_vk_client_android libvulkan_pvr.so test_gipa

pvr_vk_server: src/vk_server.c include/pvr_vk_proto.h
	$(CLANG) --target=$(TARGET) $(CFLAGS) -o $@ src/vk_server.c -ldl

pvr_vk_client: src/vk_client.c include/pvr_vk_proto.h
	$(CC) $(CFLAGS) -o $@ src/vk_client.c

pvr_vk_client_android: src/vk_client.c include/pvr_vk_proto.h
	$(CLANG) --target=$(TARGET) $(CFLAGS) -o $@ src/vk_client.c

libvulkan_pvr.so: src/vk_icd.c include/pvr_vk_proto.h
	$(CC) -O2 -Wall -Wextra -fPIC -Iinclude -c src/vk_icd.c -o $@.o
	ld -shared -o $@ $@.o

test_gipa: src/test_gipa.c
	$(CC) $(CFLAGS) -o $@ src/test_gipa.c -ldl

clean:
	rm -f pvr_vk_server pvr_vk_client pvr_vk_client_android libvulkan_pvr.so test_gipa libvulkan_pvr.so.o

.PHONY: all clean
