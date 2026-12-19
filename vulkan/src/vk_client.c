/*
 * vk_client.c - small chroot/host-side test client for pvr_vk_server.
 *
 * Build (chroot glibc/musl):
 *   cc -O2 -Wall -Iinclude -o pvr_vk_client src/vk_client.c
 * Build (Android/bionic, for on-device smoke test):
 *   clang --target=aarch64-linux-android36 -O2 -Wall -Iinclude \
 *       -o pvr_vk_client_android src/vk_client.c
 *
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "../include/pvr_vk_proto.h"

static int write_full(int fd, const void *buf, size_t len)
{
    const unsigned char *p = buf;
    while (len) {
        ssize_t r = write(fd, p, len);
        if (r < 0) { if (errno == EINTR) continue; return -1; }
        p += r; len -= (size_t)r;
    }
    return 0;
}
static int read_full(int fd, void *buf, size_t len)
{
    unsigned char *p = buf;
    while (len) {
        ssize_t r = read(fd, p, len);
        if (r == 0) return -1;
        if (r < 0) { if (errno == EINTR) continue; return -1; }
        p += r; len -= (size_t)r;
    }
    return 0;
}

static int rpc(const char *sock, uint32_t cmd, const void *req, uint32_t req_len,
               struct pvr_vk_msg *out, void **payload)
{
    *payload = NULL;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) { perror("socket"); return -1; }
    struct sockaddr_un addr; memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, sock, sizeof(addr.sun_path) - 1);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("connect"); close(fd); return -1;
    }
    struct pvr_vk_msg m; pvr_vk_msg_init(&m, cmd); m.payload_len = req_len;
    if (write_full(fd, &m, sizeof(m)) != 0 ||
        (req_len && write_full(fd, req, req_len) != 0)) {
        perror("write"); close(fd); return -1;
    }
    if (read_full(fd, out, sizeof(*out)) != 0) { perror("read header"); close(fd); return -1; }
    if (out->payload_len > PVR_VK_MAX_PAYLOAD) { close(fd); return -1; }
    if (out->payload_len) {
        *payload = malloc(out->payload_len);
        if (!*payload) { close(fd); return -1; }
        if (read_full(fd, *payload, out->payload_len) != 0) {
            perror("read payload"); free(*payload); *payload = NULL; close(fd); return -1;
        }
    }
    close(fd);
    if (out->status != PVR_VK_STATUS_OK) {
        fprintf(stderr, "server error: ");
        if (*payload) fwrite(*payload, 1, out->payload_len, stderr);
        fprintf(stderr, "\n");
        return -1;
    }
    return 0;
}

static void usage(const char *p)
{
    fprintf(stderr, "Usage: %s [-s socket] <ping|version|info>\n", p);
}

int main(int argc, char **argv)
{
    const char *sock = PVR_VK_DEFAULT_SOCKET;
    int i = 1;
    if (i + 1 < argc && strcmp(argv[i], "-s") == 0) { sock = argv[i + 1]; i += 2; }
    if (i >= argc) { usage(argv[0]); return 2; }
    const char *cmd = argv[i++];

    struct pvr_vk_msg out;
    void *payload = NULL;

    if (strcmp(cmd, "ping") == 0) {
        if (rpc(sock, PVR_VK_CMD_PING, NULL, 0, &out, &payload) != 0) return 1;
        printf("status=%u ", out.status);
        if (payload) fwrite(payload, 1, out.payload_len, stdout);
        printf("\n");
        free(payload);
        return 0;
    }

    if (strcmp(cmd, "version") == 0) {
        if (rpc(sock, PVR_VK_CMD_ENUMERATE_INSTANCE_VERSION, NULL, 0, &out, &payload) != 0) return 1;
        struct pvr_vk_rsp_version rsp;
        memcpy(&rsp, payload, sizeof(rsp));
        printf("vkEnumerateInstanceVersion: result=%u version=0x%08x (%u.%u.%u)\n",
               rsp.result, rsp.version,
               VK_VERSION_MAJOR(rsp.version), VK_VERSION_MINOR(rsp.version), VK_VERSION_PATCH(rsp.version));
        free(payload);
        return 0;
    }

    if (strcmp(cmd, "info") != 0) { usage(argv[0]); return 2; }

    if (rpc(sock, PVR_VK_CMD_ENUMERATE_INSTANCE_VERSION, NULL, 0, &out, &payload) != 0) return 1;
    struct pvr_vk_rsp_version ver;
    memcpy(&ver, payload, sizeof(ver)); free(payload);
    printf("Instance version: 0x%08x (%u.%u.%u), result=%u\n", ver.version,
           VK_VERSION_MAJOR(ver.version), VK_VERSION_MINOR(ver.version),
           VK_VERSION_PATCH(ver.version), ver.result);

    if (rpc(sock, PVR_VK_CMD_ENUMERATE_INSTANCE_EXTENSIONS, NULL, 0, &out, &payload) != 0) return 1;
    struct pvr_vk_rsp_extensions ext;
    memcpy(&ext, payload, sizeof(ext)); free(payload);
    printf("Instance extensions: %u\n", ext.count);
    for (uint32_t i = 0; i < ext.count && i < 8; i++)
        printf("  %s\n", ext.props[i].extensionName);

    struct pvr_vk_req_create_instance creq = { VK_API_VERSION_1_0, 0 };
    if (rpc(sock, PVR_VK_CMD_CREATE_INSTANCE, &creq, sizeof(creq), &out, &payload) != 0) return 1;
    struct pvr_vk_rsp_handle inst_rsp;
    memcpy(&inst_rsp, payload, sizeof(inst_rsp)); free(payload);
    printf("vkCreateInstance: result=%u handle=0x%" PRIx64 "\n", inst_rsp.result, inst_rsp.handle);
    if (inst_rsp.result != VK_SUCCESS || !inst_rsp.handle) return 1;

    uint64_t itoken = inst_rsp.handle;
    if (rpc(sock, PVR_VK_CMD_ENUMERATE_PHYSICAL_DEVICES, &itoken, sizeof(itoken), &out, &payload) != 0) return 1;
    struct pvr_vk_rsp_phys_devices phys;
    memcpy(&phys, payload, sizeof(phys)); free(payload);
    printf("Physical devices: %u\n", phys.count);

    for (uint32_t i = 0; i < phys.count; i++) {
        uint64_t ptoken = phys.handles[i];
        if (rpc(sock, PVR_VK_CMD_GET_PHYSICAL_DEVICE_PROPERTIES, &ptoken, sizeof(ptoken), &out, &payload) != 0) continue;
        struct pvr_vk_rsp_phys_props pp;
        memcpy(&pp, payload, sizeof(pp)); free(payload);
        printf("  [%u] %s vendor=0x%04x device=0x%04x api=0x%08x driver=0x%08x type=%u\n",
               i, pp.props.deviceName, pp.props.vendorID, pp.props.deviceID,
               pp.props.apiVersion, pp.props.driverVersion, (unsigned)pp.props.deviceType);

        struct pvr_vk_req_queue_family qreq = { ptoken, 0, 0 };
        if (rpc(sock, PVR_VK_CMD_GET_PHYSICAL_DEVICE_QUEUE_FAMILIES, &qreq, sizeof(qreq), &out, &payload) == 0) {
            struct pvr_vk_rsp_queue_family qf;
            memcpy(&qf, payload, sizeof(qf)); free(payload);
            printf("       queue families: %u", qf.count);
            for (uint32_t q = 0; q < qf.count; q++)
                printf(" [flags=0x%x count=%u]", qf.props[q].queueFlags, qf.props[q].queueCount);
            printf("\n");
        }
        if (rpc(sock, PVR_VK_CMD_GET_PHYSICAL_DEVICE_MEMORY_PROPERTIES, &ptoken, sizeof(ptoken), &out, &payload) == 0) {
            struct pvr_vk_rsp_mem_props mp;
            memcpy(&mp, payload, sizeof(mp)); free(payload);
            printf("       memory types=%u heaps=%u\n", mp.props.memoryTypeCount, mp.props.memoryHeapCount);
        }
        if (rpc(sock, PVR_VK_CMD_ENUMERATE_DEVICE_EXTENSIONS, &ptoken, sizeof(ptoken), &out, &payload) == 0) {
            struct pvr_vk_rsp_extensions de;
            memcpy(&de, payload, sizeof(de)); free(payload);
            printf("       device extensions: %u\n", de.count);
        }
    }

    if (phys.count) {
        if (rpc(sock, PVR_VK_CMD_CREATE_DEVICE, &phys.handles[0], sizeof(uint64_t), &out, &payload) == 0) {
            struct pvr_vk_rsp_handle dev_rsp;
            memcpy(&dev_rsp, payload, sizeof(dev_rsp)); free(payload);
            printf("vkCreateDevice: result=%u handle=0x%" PRIx64 "\n", dev_rsp.result, dev_rsp.handle);
            if (dev_rsp.result == VK_SUCCESS && dev_rsp.handle) {
                struct pvr_vk_req_device_queue dq = { dev_rsp.handle, 0, 0 };
                if (rpc(sock, PVR_VK_CMD_GET_DEVICE_QUEUE, &dq, sizeof(dq), &out, &payload) == 0) {
                    struct pvr_vk_rsp_handle q_rsp;
                    memcpy(&q_rsp, payload, sizeof(q_rsp)); free(payload);
                    printf("vkGetDeviceQueue: handle=0x%" PRIx64 "\n", q_rsp.handle);
                }
                uint64_t dtoken = dev_rsp.handle;
                rpc(sock, PVR_VK_CMD_DESTROY_DEVICE, &dtoken, sizeof(dtoken), &out, &payload);
                free(payload); payload = NULL;
            }
        }
    }
    rpc(sock, PVR_VK_CMD_DESTROY_INSTANCE, &itoken, sizeof(itoken), &out, &payload);
    free(payload);
    return 0;
}
