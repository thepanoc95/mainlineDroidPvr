/*
 * vk_server.c - Android/bionic-side Vulkan RPC server.
 *
 * Owns the real Android Vulkan loader (/system/lib64/libvulkan.so) and the
 * vendor MTK/PVR ICD. Chroot clients talk to it over a Unix socket, so no
 * bionic or /vendor library needs to be visible inside the chroot.
 *
 * This is deliberately a *small typed proxy*: it marshals the entry points
 * needed for discovery and logical-device creation. It does not proxy command
 * buffers, images or sync objects yet.
 *
 * Build:
 *   clang --target=aarch64-linux-android36 -O2 -Wall -Iinclude \
 *       -o pvr_vk_server src/vk_server.c -ldl
 *
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "../include/pvr_vk_proto.h"

static void *g_vklib;
static PFN_vkGetInstanceProcAddr g_get_proc;

struct pvr_vk_slot {
    int used;
    void *obj;
    uint64_t owner; /* token of the parent instance/device, where useful */
};
static struct pvr_vk_slot g_instances[PVR_VK_MAX_HANDLES];
static struct pvr_vk_slot g_physdevs[PVR_VK_MAX_HANDLES];
static struct pvr_vk_slot g_devices[PVR_VK_MAX_HANDLES];
static struct pvr_vk_slot g_queues[PVR_VK_MAX_HANDLES];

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

static int send_msg(int fd, uint32_t cmd, uint32_t status, const void *payload, uint32_t len)
{
    struct pvr_vk_msg m;
    pvr_vk_msg_init(&m, cmd);
    m.status = status;
    m.payload_len = len;
    struct iovec iov[2];
    iov[0].iov_base = &m; iov[0].iov_len = sizeof(m);
    iov[1].iov_base = (void *)payload; iov[1].iov_len = len;
    struct msghdr msg; memset(&msg, 0, sizeof(msg));
    msg.msg_iov = iov;
    msg.msg_iovlen = payload ? 2 : 1;
    return sendmsg(fd, &msg, 0) < 0 ? -1 : 0;
}

static void send_error(int fd, uint32_t cmd, const char *text)
{
    send_msg(fd, cmd, PVR_VK_STATUS_ERR, text, (uint32_t)strlen(text));
}

static int load_vulkan(void)
{
    g_vklib = dlopen("/system/lib64/libvulkan.so", RTLD_NOW | RTLD_GLOBAL);
    if (!g_vklib) {
        fprintf(stderr, "[vk-server] dlopen libvulkan: %s\n", dlerror());
        return -1;
    }
    g_get_proc = (PFN_vkGetInstanceProcAddr)dlsym(g_vklib, "vkGetInstanceProcAddr");
    if (!g_get_proc) {
        fprintf(stderr, "[vk-server] dlsym vkGetInstanceProcAddr failed\n");
        return -1;
    }
    fprintf(stderr, "[vk-server] Android Vulkan loader ready\n");
    return 0;
}

static uint64_t store_obj_owner(struct pvr_vk_slot *slots, uint32_t type,
                                void *obj, uint64_t owner)
{
    /* Re-enumerating the same object for the same parent must reuse its token;
     * otherwise a long-lived server exhausts its handle table. */
    for (uint32_t i = 0; i < PVR_VK_MAX_HANDLES; i++) {
        if (slots[i].used && slots[i].obj == obj && slots[i].owner == owner)
            return pvr_vk_make_handle(type, i);
    }
    for (uint32_t i = 0; i < PVR_VK_MAX_HANDLES; i++) {
        if (!slots[i].used) {
            slots[i].used = 1;
            slots[i].obj = obj;
            slots[i].owner = owner;
            return pvr_vk_make_handle(type, i);
        }
    }
    return 0;
}
static uint64_t store_obj(struct pvr_vk_slot *slots, uint32_t type, void *obj)
{
    return store_obj_owner(slots, type, obj, 0);
}

static void *lookup_obj(struct pvr_vk_slot *slots, uint32_t type, uint64_t token)
{
    if (pvr_vk_handle_type(token) != type) return NULL;
    uint32_t idx = pvr_vk_handle_index(token);
    if (idx >= PVR_VK_MAX_HANDLES || !slots[idx].used) return NULL;
    return slots[idx].obj;
}
static void *owner_of(struct pvr_vk_slot *slots, uint32_t type, uint64_t token)
{
    if (pvr_vk_handle_type(token) != type) return NULL;
    uint32_t idx = pvr_vk_handle_index(token);
    if (idx >= PVR_VK_MAX_HANDLES || !slots[idx].used) return NULL;
    return (void *)(uintptr_t)slots[idx].owner;
}
static void *proc_from_phys(uint64_t ptoken, const char *name)
{
    uint64_t itoken = (uint64_t)(uintptr_t)owner_of(g_physdevs,
        PVR_VK_HANDLE_PHYSDEVICE, ptoken);
    VkInstance inst = (VkInstance)lookup_obj(g_instances, PVR_VK_HANDLE_INSTANCE, itoken);
    return inst ? (void *)g_get_proc(inst, name) : NULL;
}

static void release_obj(struct pvr_vk_slot *slots, uint32_t type, uint64_t token)
{
    if (pvr_vk_handle_type(token) != type) return;
    uint32_t idx = pvr_vk_handle_index(token);
    if (idx < PVR_VK_MAX_HANDLES) {
        slots[idx].used = 0;
        slots[idx].obj = NULL;
        slots[idx].owner = 0;
    }
}

static void release_children(struct pvr_vk_slot *slots, uint32_t type,
                             uint64_t owner)
{
    for (uint32_t i = 0; i < PVR_VK_MAX_HANDLES; i++) {
        if (slots[i].used && slots[i].owner == owner)
            release_obj(slots, type, pvr_vk_make_handle(type, i));
    }
}

static void release_instance_tree(uint64_t itoken)
{
    for (uint32_t i = 0; i < PVR_VK_MAX_HANDLES; i++) {
        if (!g_physdevs[i].used || g_physdevs[i].owner != itoken) continue;
        uint64_t ptoken = pvr_vk_make_handle(PVR_VK_HANDLE_PHYSDEVICE, i);
        for (uint32_t j = 0; j < PVR_VK_MAX_HANDLES; j++) {
            if (!g_devices[j].used || g_devices[j].owner != ptoken) continue;
            uint64_t dtoken = pvr_vk_make_handle(PVR_VK_HANDLE_DEVICE, j);
            release_children(g_queues, PVR_VK_HANDLE_QUEUE, dtoken);
        }
        release_children(g_devices, PVR_VK_HANDLE_DEVICE, ptoken);
    }
    release_children(g_physdevs, PVR_VK_HANDLE_PHYSDEVICE, itoken);
    release_obj(g_instances, PVR_VK_HANDLE_INSTANCE, itoken);
}

static void handle_client(int cfd)
{
    struct pvr_vk_msg m;
    if (read_full(cfd, &m, sizeof(m)) != 0) return;
    if (m.magic != PVR_VK_MAGIC || m.version != PVR_VK_VERSION) {
        send_msg(cfd, m.cmd, PVR_VK_STATUS_BAD, "bad magic/version", 17);
        return;
    }
    if (m.payload_len > PVR_VK_MAX_PAYLOAD) {
        send_msg(cfd, m.cmd, PVR_VK_STATUS_BAD, "payload too large", 17);
        return;
    }
    void *payload = NULL;
    if (m.payload_len) {
        payload = malloc(m.payload_len);
        if (!payload) return;
        if (read_full(cfd, payload, m.payload_len) != 0) { free(payload); return; }
    }
    fprintf(stderr, "[vk-server] cmd=%u len=%u\n", m.cmd, m.payload_len);

    switch (m.cmd) {
    case PVR_VK_CMD_PING:
        send_msg(cfd, m.cmd, PVR_VK_STATUS_OK, "pong", 4);
        break;

    case PVR_VK_CMD_ENUMERATE_INSTANCE_VERSION: {
        struct pvr_vk_rsp_version rsp;
        PFN_vkEnumerateInstanceVersion fn =
            (PFN_vkEnumerateInstanceVersion)g_get_proc(NULL, "vkEnumerateInstanceVersion");
        rsp.version = VK_API_VERSION_1_0;
        rsp.result = fn ? fn(&rsp.version) : VK_SUCCESS;
        send_msg(cfd, m.cmd, PVR_VK_STATUS_OK, &rsp, sizeof(rsp));
        break;
    }

    case PVR_VK_CMD_ENUMERATE_INSTANCE_EXTENSIONS: {
        struct pvr_vk_rsp_extensions rsp;
        memset(&rsp, 0, sizeof(rsp));
        PFN_vkEnumerateInstanceExtensionProperties fn =
            (PFN_vkEnumerateInstanceExtensionProperties)g_get_proc(NULL,
                "vkEnumerateInstanceExtensionProperties");
        if (!fn) {
            send_error(cfd, m.cmd, "vkEnumerateInstanceExtensionProperties unavailable");
            break;
        }
        uint32_t n = 0;
        fn(NULL, &n, NULL);
        if (n > PVR_VK_MAX_EXTENSIONS) n = PVR_VK_MAX_EXTENSIONS;
        if (n) fn(NULL, &n, rsp.props);
        rsp.count = n;
        send_msg(cfd, m.cmd, PVR_VK_STATUS_OK, &rsp, sizeof(rsp));
        break;
    }

    case PVR_VK_CMD_CREATE_INSTANCE: {
        struct pvr_vk_req_create_instance req = { VK_API_VERSION_1_0, 0 };
        if (payload && m.payload_len >= sizeof(req)) memcpy(&req, payload, sizeof(req));
        VkApplicationInfo app = {
            VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL,
            "pvr-vk-server", 1, "pvr-bridge", 1,
            req.api_version ? req.api_version : VK_API_VERSION_1_0
        };
        VkInstanceCreateInfo ci = {
            VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app, 0, NULL, 0, NULL
        };
        PFN_vkCreateInstance fn =
            (PFN_vkCreateInstance)g_get_proc(NULL, "vkCreateInstance");
        if (!fn) { send_error(cfd, m.cmd, "vkCreateInstance unavailable"); break; }
        VkInstance inst = VK_NULL_HANDLE;
        VkResult r = fn(&ci, NULL, &inst);
        uint64_t token = (r == VK_SUCCESS && inst) ? store_obj(g_instances,
            PVR_VK_HANDLE_INSTANCE, (void *)inst) : 0;
        struct pvr_vk_rsp_handle rsp = { token, (uint32_t)r, 0 };
        send_msg(cfd, m.cmd, PVR_VK_STATUS_OK, &rsp, sizeof(rsp));
        break;
    }

    case PVR_VK_CMD_DESTROY_INSTANCE: {
        if (!payload || m.payload_len < sizeof(uint64_t)) {
            send_error(cfd, m.cmd, "bad request"); break;
        }
        uint64_t token; memcpy(&token, payload, sizeof(token));
        VkInstance inst = (VkInstance)lookup_obj(g_instances, PVR_VK_HANDLE_INSTANCE, token);
        if (inst) {
            PFN_vkDestroyInstance fn =
                (PFN_vkDestroyInstance)g_get_proc(NULL, "vkDestroyInstance");
            if (fn) fn(inst, NULL);
            release_instance_tree(token);
        }
        struct pvr_vk_rsp_handle rsp = { 0, VK_SUCCESS, 0 };
        send_msg(cfd, m.cmd, PVR_VK_STATUS_OK, &rsp, sizeof(rsp));
        break;
    }

    case PVR_VK_CMD_ENUMERATE_PHYSICAL_DEVICES: {
        if (!payload || m.payload_len < sizeof(uint64_t)) {
            send_error(cfd, m.cmd, "bad request"); break;
        }
        uint64_t itoken; memcpy(&itoken, payload, sizeof(itoken));
        VkInstance inst = (VkInstance)lookup_obj(g_instances, PVR_VK_HANDLE_INSTANCE, itoken);
        if (!inst) { send_error(cfd, m.cmd, "bad instance handle"); break; }
        PFN_vkEnumeratePhysicalDevices fn =
            (PFN_vkEnumeratePhysicalDevices)g_get_proc(inst, "vkEnumeratePhysicalDevices");
        if (!fn) { send_error(cfd, m.cmd, "vkEnumeratePhysicalDevices unavailable"); break; }
        uint32_t n = 0;
        fn(inst, &n, NULL);
        if (n > PVR_VK_MAX_PHYSDEVICES) n = PVR_VK_MAX_PHYSDEVICES;
        VkPhysicalDevice devs[PVR_VK_MAX_PHYSDEVICES];
        if (n) fn(inst, &n, devs);
        struct pvr_vk_rsp_phys_devices rsp; memset(&rsp, 0, sizeof(rsp));
        rsp.count = n;
        for (uint32_t i = 0; i < n; i++)
            rsp.handles[i] = store_obj_owner(g_physdevs, PVR_VK_HANDLE_PHYSDEVICE,
                                             (void *)devs[i], itoken);
        send_msg(cfd, m.cmd, PVR_VK_STATUS_OK, &rsp, sizeof(rsp));
        break;
    }

    case PVR_VK_CMD_GET_PHYSICAL_DEVICE_PROPERTIES: {
        if (!payload || m.payload_len < sizeof(uint64_t)) {
            send_error(cfd, m.cmd, "bad request"); break;
        }
        uint64_t ptoken; memcpy(&ptoken, payload, sizeof(ptoken));
        VkPhysicalDevice phys = (VkPhysicalDevice)lookup_obj(g_physdevs,
            PVR_VK_HANDLE_PHYSDEVICE, ptoken);
        if (!phys) { send_error(cfd, m.cmd, "bad physical device handle"); break; }
        PFN_vkGetPhysicalDeviceProperties fn =
            (PFN_vkGetPhysicalDeviceProperties)proc_from_phys(ptoken, "vkGetPhysicalDeviceProperties");
        if (!fn) { send_error(cfd, m.cmd, "vkGetPhysicalDeviceProperties unavailable"); break; }
        struct pvr_vk_rsp_phys_props rsp; memset(&rsp, 0, sizeof(rsp));
        fn(phys, &rsp.props);
        send_msg(cfd, m.cmd, PVR_VK_STATUS_OK, &rsp, sizeof(rsp));
        break;
    }

    case PVR_VK_CMD_GET_PHYSICAL_DEVICE_QUEUE_FAMILIES: {
        if (!payload || m.payload_len < sizeof(struct pvr_vk_req_queue_family)) {
            send_error(cfd, m.cmd, "bad request"); break;
        }
        struct pvr_vk_req_queue_family req;
        memcpy(&req, payload, sizeof(req));
        VkPhysicalDevice phys = (VkPhysicalDevice)lookup_obj(g_physdevs,
            PVR_VK_HANDLE_PHYSDEVICE, req.phys);
        if (!phys) { send_error(cfd, m.cmd, "bad physical device handle"); break; }
        PFN_vkGetPhysicalDeviceQueueFamilyProperties fn =
            (PFN_vkGetPhysicalDeviceQueueFamilyProperties)proc_from_phys(req.phys,
                "vkGetPhysicalDeviceQueueFamilyProperties");
        if (!fn) { send_error(cfd, m.cmd, "vkGetPhysicalDeviceQueueFamilyProperties unavailable"); break; }
        struct pvr_vk_rsp_queue_family rsp; memset(&rsp, 0, sizeof(rsp));
        uint32_t n = 0;
        fn(phys, &n, NULL);
        if (n > PVR_VK_MAX_QUEUE_FAMILIES) n = PVR_VK_MAX_QUEUE_FAMILIES;
        if (n) fn(phys, &n, rsp.props);
        rsp.count = n;
        send_msg(cfd, m.cmd, PVR_VK_STATUS_OK, &rsp, sizeof(rsp));
        break;
    }

    case PVR_VK_CMD_GET_PHYSICAL_DEVICE_FEATURES: {
        if (!payload || m.payload_len < sizeof(uint64_t)) {
            send_error(cfd, m.cmd, "bad request"); break;
        }
        uint64_t ptoken; memcpy(&ptoken, payload, sizeof(ptoken));
        VkPhysicalDevice phys = (VkPhysicalDevice)lookup_obj(g_physdevs,
            PVR_VK_HANDLE_PHYSDEVICE, ptoken);
        if (!phys) { send_error(cfd, m.cmd, "bad physical device handle"); break; }
        PFN_vkGetPhysicalDeviceFeatures fn =
            (PFN_vkGetPhysicalDeviceFeatures)proc_from_phys(ptoken, "vkGetPhysicalDeviceFeatures");
        if (!fn) { send_error(cfd, m.cmd, "vkGetPhysicalDeviceFeatures unavailable"); break; }
        struct pvr_vk_rsp_features rsp; memset(&rsp, 0, sizeof(rsp));
        fn(phys, &rsp.features);
        send_msg(cfd, m.cmd, PVR_VK_STATUS_OK, &rsp, sizeof(rsp));
        break;
    }

    case PVR_VK_CMD_GET_PHYSICAL_DEVICE_MEMORY_PROPERTIES: {
        if (!payload || m.payload_len < sizeof(uint64_t)) {
            send_error(cfd, m.cmd, "bad request"); break;
        }
        uint64_t ptoken; memcpy(&ptoken, payload, sizeof(ptoken));
        VkPhysicalDevice phys = (VkPhysicalDevice)lookup_obj(g_physdevs,
            PVR_VK_HANDLE_PHYSDEVICE, ptoken);
        if (!phys) { send_error(cfd, m.cmd, "bad physical device handle"); break; }
        PFN_vkGetPhysicalDeviceMemoryProperties fn =
            (PFN_vkGetPhysicalDeviceMemoryProperties)proc_from_phys(ptoken,
                "vkGetPhysicalDeviceMemoryProperties");
        if (!fn) { send_error(cfd, m.cmd, "vkGetPhysicalDeviceMemoryProperties unavailable"); break; }
        struct pvr_vk_rsp_mem_props rsp; memset(&rsp, 0, sizeof(rsp));
        fn(phys, &rsp.props);
        send_msg(cfd, m.cmd, PVR_VK_STATUS_OK, &rsp, sizeof(rsp));
        break;
    }

    case PVR_VK_CMD_GET_PHYSICAL_DEVICE_FORMAT_PROPERTIES: {
        if (!payload || m.payload_len < sizeof(struct pvr_vk_req_format)) {
            send_error(cfd, m.cmd, "bad request"); break;
        }
        struct pvr_vk_req_format req;
        memcpy(&req, payload, sizeof(req));
        VkPhysicalDevice phys = (VkPhysicalDevice)lookup_obj(g_physdevs,
            PVR_VK_HANDLE_PHYSDEVICE, req.phys);
        if (!phys) { send_error(cfd, m.cmd, "bad physical device handle"); break; }
        PFN_vkGetPhysicalDeviceFormatProperties fn =
            (PFN_vkGetPhysicalDeviceFormatProperties)proc_from_phys(req.phys,
                "vkGetPhysicalDeviceFormatProperties");
        if (!fn) { send_error(cfd, m.cmd, "vkGetPhysicalDeviceFormatProperties unavailable"); break; }
        struct pvr_vk_rsp_format_props rsp; memset(&rsp, 0, sizeof(rsp));
        fn(phys, (VkFormat)req.format, &rsp.props);
        send_msg(cfd, m.cmd, PVR_VK_STATUS_OK, &rsp, sizeof(rsp));
        break;
    }

    case PVR_VK_CMD_ENUMERATE_DEVICE_EXTENSIONS: {
        if (!payload || m.payload_len < sizeof(uint64_t)) {
            send_error(cfd, m.cmd, "bad request"); break;
        }
        uint64_t ptoken; memcpy(&ptoken, payload, sizeof(ptoken));
        VkPhysicalDevice phys = (VkPhysicalDevice)lookup_obj(g_physdevs,
            PVR_VK_HANDLE_PHYSDEVICE, ptoken);
        if (!phys) { send_error(cfd, m.cmd, "bad physical device handle"); break; }
        PFN_vkEnumerateDeviceExtensionProperties fn =
            (PFN_vkEnumerateDeviceExtensionProperties)proc_from_phys(ptoken,
                "vkEnumerateDeviceExtensionProperties");
        if (!fn) { send_error(cfd, m.cmd, "vkEnumerateDeviceExtensionProperties unavailable"); break; }
        struct pvr_vk_rsp_extensions rsp; memset(&rsp, 0, sizeof(rsp));
        uint32_t n = 0;
        fn(phys, NULL, &n, NULL);
        if (n > PVR_VK_MAX_EXTENSIONS) n = PVR_VK_MAX_EXTENSIONS;
        if (n) fn(phys, NULL, &n, rsp.props);
        rsp.count = n;
        send_msg(cfd, m.cmd, PVR_VK_STATUS_OK, &rsp, sizeof(rsp));
        break;
    }

    case PVR_VK_CMD_CREATE_DEVICE: {
        if (!payload || m.payload_len < sizeof(uint64_t)) {
            send_error(cfd, m.cmd, "bad request"); break;
        }
        uint64_t ptoken; memcpy(&ptoken, payload, sizeof(ptoken));
        VkPhysicalDevice phys = (VkPhysicalDevice)lookup_obj(g_physdevs,
            PVR_VK_HANDLE_PHYSDEVICE, ptoken);
        if (!phys) { send_error(cfd, m.cmd, "bad physical device handle"); break; }
        PFN_vkGetPhysicalDeviceQueueFamilyProperties qfp =
            (PFN_vkGetPhysicalDeviceQueueFamilyProperties)proc_from_phys(ptoken,
                "vkGetPhysicalDeviceQueueFamilyProperties");
        uint32_t family = 0;
        if (qfp) {
            uint32_t n = 0; qfp(phys, &n, NULL);
            VkQueueFamilyProperties props[PVR_VK_MAX_QUEUE_FAMILIES];
            if (n > PVR_VK_MAX_QUEUE_FAMILIES) n = PVR_VK_MAX_QUEUE_FAMILIES;
            if (n) {
                qfp(phys, &n, props);
                for (uint32_t i = 0; i < n; i++) {
                    if (props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { family = i; break; }
                }
            }
        }
        float prio = 1.0f;
        VkDeviceQueueCreateInfo qci = {
            VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0,
            family, 1, &prio
        };
        VkDeviceCreateInfo ci = {
            VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0,
            1, &qci, 0, NULL, 0, NULL, NULL
        };
        PFN_vkCreateDevice fn = (PFN_vkCreateDevice)proc_from_phys(ptoken, "vkCreateDevice");
        if (!fn) { send_error(cfd, m.cmd, "vkCreateDevice unavailable"); break; }
        VkDevice dev = VK_NULL_HANDLE;
        VkResult r = fn(phys, &ci, NULL, &dev);
        uint64_t token = (r == VK_SUCCESS && dev) ? store_obj_owner(g_devices,
            PVR_VK_HANDLE_DEVICE, (void *)dev, ptoken) : 0;
        struct pvr_vk_rsp_handle rsp = { token, (uint32_t)r, 0 };
        send_msg(cfd, m.cmd, PVR_VK_STATUS_OK, &rsp, sizeof(rsp));
        break;
    }

    case PVR_VK_CMD_DESTROY_DEVICE: {
        if (!payload || m.payload_len < sizeof(uint64_t)) {
            send_error(cfd, m.cmd, "bad request"); break;
        }
        uint64_t token; memcpy(&token, payload, sizeof(token));
        VkDevice dev = (VkDevice)lookup_obj(g_devices, PVR_VK_HANDLE_DEVICE, token);
        if (dev) {
            PFN_vkDestroyDevice fn =
                (PFN_vkDestroyDevice)g_get_proc((VkInstance)dev, "vkDestroyDevice");
            if (fn) fn(dev, NULL);
            release_children(g_queues, PVR_VK_HANDLE_QUEUE, token);
            release_obj(g_devices, PVR_VK_HANDLE_DEVICE, token);
        }
        struct pvr_vk_rsp_handle rsp = { 0, VK_SUCCESS, 0 };
        send_msg(cfd, m.cmd, PVR_VK_STATUS_OK, &rsp, sizeof(rsp));
        break;
    }

    case PVR_VK_CMD_GET_DEVICE_QUEUE: {
        if (!payload || m.payload_len < sizeof(struct pvr_vk_req_device_queue)) {
            send_error(cfd, m.cmd, "bad request"); break;
        }
        struct pvr_vk_req_device_queue req;
        memcpy(&req, payload, sizeof(req));
        VkDevice dev = (VkDevice)lookup_obj(g_devices, PVR_VK_HANDLE_DEVICE, req.device);
        if (!dev) { send_error(cfd, m.cmd, "bad device handle"); break; }
        PFN_vkGetDeviceQueue fn =
            (PFN_vkGetDeviceQueue)g_get_proc((VkInstance)dev, "vkGetDeviceQueue");
        if (!fn) { send_error(cfd, m.cmd, "vkGetDeviceQueue unavailable"); break; }
        VkQueue queue = VK_NULL_HANDLE;
        fn(dev, req.family, req.index, &queue);
        uint64_t token = queue ? store_obj_owner(g_queues, PVR_VK_HANDLE_QUEUE,
            (void *)queue, req.device) : 0;
        struct pvr_vk_rsp_handle rsp = { token, VK_SUCCESS, 0 };
        send_msg(cfd, m.cmd, PVR_VK_STATUS_OK, &rsp, sizeof(rsp));
        break;
    }

    default:
        send_msg(cfd, m.cmd, PVR_VK_STATUS_BAD, "unknown cmd", 11);
        break;
    }

    free(payload);
}

int main(int argc, char **argv)
{
    const char *sockpath = argc > 1 ? argv[1] : PVR_VK_DEFAULT_SOCKET;
    if (load_vulkan() != 0) return 1;

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) { perror("socket"); return 1; }
    struct sockaddr_un addr; memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, sockpath, sizeof(addr.sun_path) - 1);
    unlink(sockpath);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { perror("bind"); return 1; }
    chmod(sockpath, 0666);
    if (listen(fd, 8) != 0) { perror("listen"); return 1; }
    fprintf(stderr, "[vk-server] listening on %s\n", sockpath);

    for (;;) {
        int cfd = accept(fd, NULL, NULL);
        if (cfd < 0) { if (errno == EINTR) continue; perror("accept"); break; }
        handle_client(cfd);
        close(cfd);
    }
    close(fd);
    unlink(sockpath);
    return 0;
}
