/*
 * vk_icd.c - minimal Vulkan ICD shim for mainline-distro chroots.
 *
 * It implements just enough Vulkan entry points for loader discovery and
 * vulkaninfo-style enumeration. Every call is forwarded over a Unix socket to
 * pvr_vk_server running on the Android/bionic side. No bionic or vendor library
 * is linked into the chroot.
 *
 * Build (inside chroot):
 *   cc -O2 -Wall -Wextra -fPIC -shared -Iinclude -o libvulkan_pvr.so src/vk_icd.c
 *
 * Limitations: command buffers, images, buffers, memory and sync objects are
 * not proxied yet. This ICD is for discovery/bring-up, not rendering.
 *
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "../include/pvr_vk_proto.h"

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(
    VkInstance instance, const char *pName);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetDeviceProcAddr(
    VkDevice device, const char *pName);

static const char *socket_path(void)
{
    const char *p = getenv("PVR_VK_SOCKET");
    return p && *p ? p : PVR_VK_DEFAULT_SOCKET;
}

static int write_full(int fd, const void *buf, size_t len)
{
    const unsigned char *p = buf;
    while (len) {
        ssize_t r = write(fd, p, len);
        if (r < 0) return -1;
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
        if (r < 0) return -1;
        p += r; len -= (size_t)r;
    }
    return 0;
}

static VkResult rpc(uint32_t cmd, const void *req, uint32_t req_len,
                    void *rsp, uint32_t rsp_len)
{
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return VK_ERROR_DEVICE_LOST;
    struct sockaddr_un addr; memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, socket_path(), sizeof(addr.sun_path) - 1);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return VK_ERROR_DEVICE_LOST;
    }
    struct pvr_vk_msg m; pvr_vk_msg_init(&m, cmd); m.payload_len = req_len;
    if (write_full(fd, &m, sizeof(m)) != 0 ||
        (req_len && write_full(fd, req, req_len) != 0)) {
        close(fd); return VK_ERROR_DEVICE_LOST;
    }
    struct pvr_vk_msg out;
    if (read_full(fd, &out, sizeof(out)) != 0) { close(fd); return VK_ERROR_DEVICE_LOST; }
    if (out.payload_len > PVR_VK_MAX_PAYLOAD) { close(fd); return VK_ERROR_DEVICE_LOST; }
    void *buf = rsp_len ? malloc(out.payload_len ? out.payload_len : 1) : NULL;
    if (rsp_len && !buf) { close(fd); return VK_ERROR_OUT_OF_HOST_MEMORY; }
    if (out.payload_len && read_full(fd, buf, out.payload_len) != 0) {
        free(buf); close(fd); return VK_ERROR_DEVICE_LOST;
    }
    close(fd);
    VkResult result = VK_SUCCESS;
    if (out.status == PVR_VK_STATUS_ERR) {
        result = VK_ERROR_UNKNOWN;
    } else if (out.status == PVR_VK_STATUS_BAD) {
        result = VK_ERROR_INITIALIZATION_FAILED;
    } else if (rsp && rsp_len) {
        memcpy(rsp, buf, rsp_len < out.payload_len ? rsp_len : out.payload_len);
    }
    free(buf);
    return result;
}

static uint64_t tok(void *handle) { return (uint64_t)(uintptr_t)handle; }

/* The loader writes its dispatch pointer into the first bytes of any
 * dispatchable handle it receives from an ICD, so device/queue handles must be
 * real writable objects, not bare token values. */
struct pvr_icd_device {
    void *loader_dispatch; /* reserved: overwritten by the Vulkan loader */
    uint64_t token;
};
struct pvr_icd_queue {
    void *loader_dispatch;
    uint64_t token;
};
struct pvr_icd_memory {
    uint64_t token;
    size_t size;
    void *host;
};
struct pvr_icd_buffer {
    uint64_t token;
};
struct pvr_icd_image {
    uint64_t token;
};
static uint64_t device_token(VkDevice device)
{
    return device ? ((struct pvr_icd_device *)device)->token : 0;
}

/* ------------------------------------------------------------------ */
/* Global entry points                                                 */
/* ------------------------------------------------------------------ */

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceVersion(uint32_t *pVersion)
{
    struct pvr_vk_rsp_version rsp;
    VkResult r = rpc(PVR_VK_CMD_ENUMERATE_INSTANCE_VERSION, NULL, 0, &rsp, sizeof(rsp));
    if (r == VK_SUCCESS && pVersion) *pVersion = rsp.version;
    return r == VK_SUCCESS ? (VkResult)rsp.result : r;
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(
    const char *pLayerName, uint32_t *pPropertyCount, VkExtensionProperties *pProperties)
{
    (void)pLayerName;
    struct pvr_vk_rsp_extensions rsp;
    VkResult r = rpc(PVR_VK_CMD_ENUMERATE_INSTANCE_EXTENSIONS, NULL, 0, &rsp, sizeof(rsp));
    if (r != VK_SUCCESS) return r;
    if (!pProperties) { *pPropertyCount = rsp.count; return VK_SUCCESS; }
    uint32_t n = rsp.count < *pPropertyCount ? rsp.count : *pPropertyCount;
    memcpy(pProperties, rsp.props, n * sizeof(VkExtensionProperties));
    *pPropertyCount = n;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(
    uint32_t *pPropertyCount, VkLayerProperties *pProperties)
{
    if (!pProperties) { *pPropertyCount = 0; return VK_SUCCESS; }
    *pPropertyCount = 0;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(
    const VkInstanceCreateInfo *pCreateInfo, const VkAllocationCallbacks *pAllocator,
    VkInstance *pInstance)
{
    (void)pAllocator;
    struct pvr_vk_req_create_instance req = { VK_API_VERSION_1_0, 0 };
    if (pCreateInfo && pCreateInfo->pApplicationInfo)
        req.api_version = pCreateInfo->pApplicationInfo->apiVersion ?
                          pCreateInfo->pApplicationInfo->apiVersion : VK_API_VERSION_1_0;
    struct pvr_vk_rsp_handle rsp;
    VkResult r = rpc(PVR_VK_CMD_CREATE_INSTANCE, &req, sizeof(req), &rsp, sizeof(rsp));
    if (r != VK_SUCCESS) return r;
    if (rsp.result != VK_SUCCESS) return (VkResult)rsp.result;
    *pInstance = (VkInstance)(uintptr_t)rsp.handle;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(
    VkInstance instance, const VkAllocationCallbacks *pAllocator)
{
    (void)pAllocator;
    if (!instance) return;
    uint64_t h = tok(instance);
    rpc(PVR_VK_CMD_DESTROY_INSTANCE, &h, sizeof(h), NULL, 0);
}

/* ------------------------------------------------------------------ */
/* Instance / physical-device entry points                            */
/* ------------------------------------------------------------------ */

VKAPI_ATTR VkResult VKAPI_CALL vkEnumeratePhysicalDevices(
    VkInstance instance, uint32_t *pPhysicalDeviceCount, VkPhysicalDevice *pPhysicalDevices)
{
    uint64_t h = tok(instance);
    struct pvr_vk_rsp_phys_devices rsp;
    VkResult r = rpc(PVR_VK_CMD_ENUMERATE_PHYSICAL_DEVICES, &h, sizeof(h), &rsp, sizeof(rsp));
    if (r != VK_SUCCESS) return r;
    if (!pPhysicalDevices) { *pPhysicalDeviceCount = rsp.count; return VK_SUCCESS; }
    uint32_t n = rsp.count < *pPhysicalDeviceCount ? rsp.count : *pPhysicalDeviceCount;
    for (uint32_t i = 0; i < n; i++)
        pPhysicalDevices[i] = (VkPhysicalDevice)(uintptr_t)rsp.handles[i];
    *pPhysicalDeviceCount = n;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(
    VkPhysicalDevice physicalDevice, VkPhysicalDeviceProperties *pProperties)
{
    uint64_t h = tok(physicalDevice);
    struct pvr_vk_rsp_phys_props rsp;
    if (rpc(PVR_VK_CMD_GET_PHYSICAL_DEVICE_PROPERTIES, &h, sizeof(h), &rsp, sizeof(rsp)) == VK_SUCCESS)
        *pProperties = rsp.props;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(
    VkPhysicalDevice physicalDevice, VkPhysicalDeviceProperties2 *pProperties)
{
    if (!pProperties) return;
    vkGetPhysicalDeviceProperties(physicalDevice, &pProperties->properties);
    /* Fill driver-info chain nodes when the caller asked for them. */
    for (VkBaseOutStructure *s = (VkBaseOutStructure *)pProperties->pNext; s; s = s->pNext) {
        if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES) {
            VkPhysicalDeviceDriverProperties *dp = (VkPhysicalDeviceDriverProperties *)s;
            snprintf(dp->driverName, sizeof(dp->driverName), "PowerVR vendor ICD");
            snprintf(dp->driverInfo, sizeof(dp->driverInfo), "bridged via pvr_vk_server");
            dp->conformanceVersion.major = 1;
            dp->conformanceVersion.minor = 4;
        }
    }
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties(
    VkPhysicalDevice physicalDevice, uint32_t *pQueueFamilyPropertyCount,
    VkQueueFamilyProperties *pQueueFamilyProperties)
{
    struct pvr_vk_req_queue_family req = { tok(physicalDevice), 0, 0 };
    struct pvr_vk_rsp_queue_family rsp;
    if (rpc(PVR_VK_CMD_GET_PHYSICAL_DEVICE_QUEUE_FAMILIES, &req, sizeof(req), &rsp, sizeof(rsp)) != VK_SUCCESS) {
        if (pQueueFamilyPropertyCount) *pQueueFamilyPropertyCount = 0;
        return;
    }
    if (!pQueueFamilyProperties) {
        *pQueueFamilyPropertyCount = rsp.count;
        return;
    }
    uint32_t n = rsp.count < *pQueueFamilyPropertyCount ? rsp.count : *pQueueFamilyPropertyCount;
    for (uint32_t i = 0; i < n; i++) pQueueFamilyProperties[i] = rsp.props[i];
    *pQueueFamilyPropertyCount = n;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures(
    VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures *pFeatures)
{
    uint64_t h = tok(physicalDevice);
    struct pvr_vk_rsp_features rsp;
    if (rpc(PVR_VK_CMD_GET_PHYSICAL_DEVICE_FEATURES, &h, sizeof(h), &rsp, sizeof(rsp)) == VK_SUCCESS)
        *pFeatures = rsp.features;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures2(
    VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures2 *pFeatures)
{
    if (!pFeatures) return;
    vkGetPhysicalDeviceFeatures(physicalDevice, &pFeatures->features);
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(
    VkPhysicalDevice physicalDevice, VkPhysicalDeviceMemoryProperties *pMemoryProperties)
{
    uint64_t h = tok(physicalDevice);
    struct pvr_vk_rsp_mem_props rsp;
    if (rpc(PVR_VK_CMD_GET_PHYSICAL_DEVICE_MEMORY_PROPERTIES, &h, sizeof(h), &rsp, sizeof(rsp)) == VK_SUCCESS)
        *pMemoryProperties = rsp.props;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties2(
    VkPhysicalDevice physicalDevice, VkPhysicalDeviceMemoryProperties2 *pMemoryProperties)
{
    if (!pMemoryProperties) return;
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &pMemoryProperties->memoryProperties);
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(
    VkPhysicalDevice physicalDevice, VkFormat format, VkFormatProperties *pFormatProperties)
{
    struct pvr_vk_req_format req = { tok(physicalDevice), (uint32_t)format, 0, 0, 0 };
    struct pvr_vk_rsp_format_props rsp;
    if (rpc(PVR_VK_CMD_GET_PHYSICAL_DEVICE_FORMAT_PROPERTIES, &req, sizeof(req), &rsp, sizeof(rsp)) == VK_SUCCESS)
        *pFormatProperties = rsp.props;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties2(
    VkPhysicalDevice physicalDevice, VkFormat format, VkFormatProperties2 *pFormatProperties)
{
    if (!pFormatProperties) return;
    vkGetPhysicalDeviceFormatProperties(physicalDevice, format, &pFormatProperties->formatProperties);
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceImageFormatProperties(
    VkPhysicalDevice physicalDevice, VkFormat format, VkImageType type, VkImageTiling tiling,
    VkImageUsageFlags usage, VkImageCreateFlags flags,
    VkImageFormatProperties *pImageFormatProperties)
{
    (void)physicalDevice; (void)format; (void)type; (void)tiling; (void)usage; (void)flags;
    if (!pImageFormatProperties) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    memset(pImageFormatProperties, 0, sizeof(*pImageFormatProperties));
    pImageFormatProperties->maxExtent.width = 8192;
    pImageFormatProperties->maxExtent.height = 8192;
    pImageFormatProperties->maxExtent.depth = 1;
    pImageFormatProperties->maxMipLevels = 1;
    pImageFormatProperties->maxArrayLayers = 1;
    pImageFormatProperties->sampleCounts = VK_SAMPLE_COUNT_1_BIT;
    pImageFormatProperties->maxResourceSize = 256u * 1024u * 1024u;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceImageFormatProperties2(
    VkPhysicalDevice physicalDevice, const VkPhysicalDeviceImageFormatInfo2 *pImageFormatInfo,
    VkImageFormatProperties2 *pImageFormatProperties)
{
    if (!pImageFormatInfo || !pImageFormatProperties) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    return vkGetPhysicalDeviceImageFormatProperties(
        physicalDevice, pImageFormatInfo->format, pImageFormatInfo->type,
        pImageFormatInfo->tiling, pImageFormatInfo->usage, pImageFormatInfo->flags,
        &pImageFormatProperties->imageFormatProperties);
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceSparseImageFormatProperties(
    VkPhysicalDevice physicalDevice, VkFormat format, VkImageType type,
    VkSampleCountFlagBits samples, VkImageUsageFlags usage, VkImageTiling tiling,
    uint32_t *pPropertyCount, VkSparseImageFormatProperties *pProperties)
{
    (void)physicalDevice; (void)format; (void)type; (void)samples; (void)usage; (void)tiling;
    if (!pPropertyCount) return;
    if (!pProperties) { *pPropertyCount = 0; return; }
    *pPropertyCount = 0;
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(
    VkPhysicalDevice physicalDevice, const char *pLayerName,
    uint32_t *pPropertyCount, VkExtensionProperties *pProperties)
{
    (void)pLayerName;
    uint64_t h = tok(physicalDevice);
    struct pvr_vk_rsp_extensions rsp;
    VkResult r = rpc(PVR_VK_CMD_ENUMERATE_DEVICE_EXTENSIONS, &h, sizeof(h), &rsp, sizeof(rsp));
    if (r != VK_SUCCESS) return r;
    if (!pProperties) { *pPropertyCount = rsp.count; return VK_SUCCESS; }
    uint32_t n = rsp.count < *pPropertyCount ? rsp.count : *pPropertyCount;
    memcpy(pProperties, rsp.props, n * sizeof(VkExtensionProperties));
    *pPropertyCount = n;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumeratePhysicalDeviceGroups(
    VkInstance instance, uint32_t *pPhysicalDeviceGroupCount,
    VkPhysicalDeviceGroupProperties *pPhysicalDeviceGroupProperties)
{
    uint32_t n = 0;
    VkPhysicalDevice devs[1];
    vkEnumeratePhysicalDevices(instance, &n, NULL);
    if (n > 1) n = 1;
    if (n) vkEnumeratePhysicalDevices(instance, &n, devs);
    if (!pPhysicalDeviceGroupProperties) {
        *pPhysicalDeviceGroupCount = n ? 1 : 0;
        return VK_SUCCESS;
    }
    if (!n || !*pPhysicalDeviceGroupCount) { *pPhysicalDeviceGroupCount = 0; return VK_SUCCESS; }
    memset(&pPhysicalDeviceGroupProperties[0], 0, sizeof(VkPhysicalDeviceGroupProperties));
    pPhysicalDeviceGroupProperties[0].sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GROUP_PROPERTIES;
    pPhysicalDeviceGroupProperties[0].physicalDeviceCount = 1;
    pPhysicalDeviceGroupProperties[0].physicalDevices[0] = devs[0];
    *pPhysicalDeviceGroupCount = 1;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceToolProperties(
    VkPhysicalDevice physicalDevice, uint32_t *pToolCount, VkPhysicalDeviceToolProperties *pToolProperties)
{
    (void)physicalDevice;
    if (pToolProperties && *pToolCount) {
        memset(pToolProperties, 0, sizeof(*pToolProperties));
        pToolProperties->sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TOOL_PROPERTIES;
    }
    *pToolCount = 0;
    return VK_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Device / queue entry points                                        */
/* ------------------------------------------------------------------ */

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(
    VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo *pCreateInfo,
    const VkAllocationCallbacks *pAllocator, VkDevice *pDevice)
{
    (void)pAllocator; (void)pCreateInfo;
    uint64_t h = tok(physicalDevice);
    struct pvr_vk_rsp_handle rsp;
    VkResult r = rpc(PVR_VK_CMD_CREATE_DEVICE, &h, sizeof(h), &rsp, sizeof(rsp));
    if (r != VK_SUCCESS) return r;
    if (rsp.result != VK_SUCCESS) return (VkResult)rsp.result;
    struct pvr_icd_device *obj = calloc(1, sizeof(*obj));
    if (!obj) return VK_ERROR_OUT_OF_HOST_MEMORY;
    obj->token = rsp.handle;
    *pDevice = (VkDevice)obj;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(
    VkDevice device, const VkAllocationCallbacks *pAllocator)
{
    (void)pAllocator;
    if (!device) return;
    struct pvr_icd_device *obj = (struct pvr_icd_device *)device;
    uint64_t h = obj->token;
    rpc(PVR_VK_CMD_DESTROY_DEVICE, &h, sizeof(h), NULL, 0);
    free(obj);
}

VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue(
    VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex, VkQueue *pQueue)
{
    struct pvr_vk_req_device_queue req = { device_token(device), queueFamilyIndex, queueIndex };
    struct pvr_vk_rsp_handle rsp;
    if (rpc(PVR_VK_CMD_GET_DEVICE_QUEUE, &req, sizeof(req), &rsp, sizeof(rsp)) == VK_SUCCESS) {
        struct pvr_icd_queue *obj = calloc(1, sizeof(*obj));
        if (obj) {
            obj->token = rsp.handle;
            *pQueue = (VkQueue)obj;
        }
    }
}

VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice device)
{
    (void)device;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue queue)
{
    (void)queue;
    return VK_SUCCESS;
}

/* Minimal no-op device objects. These let discovery tools finish without
 * pretending to offer real rendering/memory proxying. */
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(
    VkDevice device, const VkMemoryAllocateInfo *pAllocateInfo,
    const VkAllocationCallbacks *pAllocator, VkDeviceMemory *pMemory)
{
    (void)device; (void)pAllocator;
    if (!pAllocateInfo || !pMemory) return VK_ERROR_OUT_OF_HOST_MEMORY;
    struct pvr_icd_memory *mem = calloc(1, sizeof(*mem));
    if (!mem) return VK_ERROR_OUT_OF_HOST_MEMORY;
    mem->size = pAllocateInfo->allocationSize;
    mem->host = malloc(mem->size ? (size_t)mem->size : 64u);
    if (!mem->host) { free(mem); return VK_ERROR_OUT_OF_HOST_MEMORY; }
    mem->token = (uint64_t)(uintptr_t)mem;
    *pMemory = (VkDeviceMemory)mem;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkFreeMemory(
    VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks *pAllocator)
{
    (void)device; (void)pAllocator;
    if (!memory) return;
    struct pvr_icd_memory *mem = (struct pvr_icd_memory *)memory;
    free(mem->host);
    free(mem);
}

VKAPI_ATTR VkResult VKAPI_CALL vkMapMemory(
    VkDevice device, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize size,
    VkMemoryMapFlags flags, void **ppData)
{
    (void)device; (void)offset; (void)size; (void)flags;
    if (!memory || !ppData) return VK_ERROR_MEMORY_MAP_FAILED;
    struct pvr_icd_memory *mem = (struct pvr_icd_memory *)memory;
    *ppData = mem->host;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkUnmapMemory(VkDevice device, VkDeviceMemory memory)
{
    (void)device; (void)memory;
}

VKAPI_ATTR void VKAPI_CALL vkGetDeviceMemoryCommitment(
    VkDevice device, VkDeviceMemory memory, VkDeviceSize *pCommittedMemoryInBytes)
{
    (void)device; (void)memory;
    if (pCommittedMemoryInBytes) *pCommittedMemoryInBytes = 0;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(
    VkDevice device, const VkBufferCreateInfo *pCreateInfo,
    const VkAllocationCallbacks *pAllocator, VkBuffer *pBuffer)
{
    (void)device; (void)pAllocator;
    if (!pCreateInfo || !pBuffer) return VK_ERROR_OUT_OF_HOST_MEMORY;
    struct pvr_icd_buffer *buf = calloc(1, sizeof(*buf));
    if (!buf) return VK_ERROR_OUT_OF_HOST_MEMORY;
    buf->token = (uint64_t)(uintptr_t)buf;
    *pBuffer = (VkBuffer)buf;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(
    VkDevice device, VkBuffer buffer, const VkAllocationCallbacks *pAllocator)
{
    (void)device; (void)pAllocator;
    free(buffer);
}

VKAPI_ATTR void VKAPI_CALL vkGetBufferMemoryRequirements(
    VkDevice device, VkBuffer buffer, VkMemoryRequirements *pMemoryRequirements)
{
    (void)device; (void)buffer;
    if (!pMemoryRequirements) return;
    memset(pMemoryRequirements, 0, sizeof(*pMemoryRequirements));
    pMemoryRequirements->alignment = 256;
    pMemoryRequirements->memoryTypeBits = 1;
}

VKAPI_ATTR VkResult VKAPI_CALL vkBindBufferMemory(
    VkDevice device, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize memoryOffset)
{
    (void)device; (void)buffer; (void)memory; (void)memoryOffset;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(
    VkDevice device, const VkImageCreateInfo *pCreateInfo,
    const VkAllocationCallbacks *pAllocator, VkImage *pImage)
{
    (void)device; (void)pAllocator;
    if (!pCreateInfo || !pImage) return VK_ERROR_OUT_OF_HOST_MEMORY;
    struct pvr_icd_image *img = calloc(1, sizeof(*img));
    if (!img) return VK_ERROR_OUT_OF_HOST_MEMORY;
    img->token = (uint64_t)(uintptr_t)img;
    *pImage = (VkImage)img;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImage(
    VkDevice device, VkImage image, const VkAllocationCallbacks *pAllocator)
{
    (void)device; (void)pAllocator;
    free(image);
}

VKAPI_ATTR void VKAPI_CALL vkGetImageMemoryRequirements(
    VkDevice device, VkImage image, VkMemoryRequirements *pMemoryRequirements)
{
    (void)device; (void)image;
    if (!pMemoryRequirements) return;
    memset(pMemoryRequirements, 0, sizeof(*pMemoryRequirements));
    pMemoryRequirements->size = 4096;
    pMemoryRequirements->alignment = 256;
    pMemoryRequirements->memoryTypeBits = 1;
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit(
    VkQueue queue, uint32_t submitCount, const VkSubmitInfo *pSubmits, VkFence fence)
{
    (void)queue; (void)submitCount; (void)pSubmits; (void)fence;
    return VK_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                           */
/* ------------------------------------------------------------------ */

#define DISPATCH(name) if (strcmp(pName, #name) == 0) return (PFN_vkVoidFunction)(&name)

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(
    VkInstance instance, const char *pName)
{
    if (!pName) return NULL;

    DISPATCH(vkGetInstanceProcAddr);
    DISPATCH(vk_icdGetInstanceProcAddr);
    DISPATCH(vkGetDeviceProcAddr);
    DISPATCH(vk_icdGetDeviceProcAddr);
    DISPATCH(vkEnumerateInstanceVersion);
    DISPATCH(vkEnumerateInstanceExtensionProperties);
    DISPATCH(vkEnumerateInstanceLayerProperties);
    DISPATCH(vkCreateInstance);
    DISPATCH(vkDestroyInstance);

    DISPATCH(vkEnumeratePhysicalDevices);
    DISPATCH(vkGetPhysicalDeviceProperties);
    DISPATCH(vkGetPhysicalDeviceProperties2);
    DISPATCH(vkGetPhysicalDeviceQueueFamilyProperties);
    DISPATCH(vkGetPhysicalDeviceFeatures);
    DISPATCH(vkGetPhysicalDeviceFeatures2);
    DISPATCH(vkGetPhysicalDeviceMemoryProperties);
    DISPATCH(vkGetPhysicalDeviceMemoryProperties2);
    DISPATCH(vkGetPhysicalDeviceFormatProperties);
    DISPATCH(vkGetPhysicalDeviceFormatProperties2);
    DISPATCH(vkGetPhysicalDeviceImageFormatProperties);
    DISPATCH(vkGetPhysicalDeviceImageFormatProperties2);
    DISPATCH(vkGetPhysicalDeviceSparseImageFormatProperties);
    DISPATCH(vkEnumerateDeviceExtensionProperties);
    DISPATCH(vkEnumeratePhysicalDeviceGroups);
    DISPATCH(vkGetPhysicalDeviceToolProperties);
    DISPATCH(vkCreateDevice);
    DISPATCH(vkDestroyDevice);
    DISPATCH(vkGetDeviceQueue);
    DISPATCH(vkDeviceWaitIdle);
    DISPATCH(vkQueueWaitIdle);
    DISPATCH(vkQueueSubmit);
    DISPATCH(vkAllocateMemory);
    DISPATCH(vkFreeMemory);
    DISPATCH(vkMapMemory);
    DISPATCH(vkUnmapMemory);
    DISPATCH(vkGetDeviceMemoryCommitment);
    DISPATCH(vkCreateBuffer);
    DISPATCH(vkDestroyBuffer);
    DISPATCH(vkGetBufferMemoryRequirements);
    DISPATCH(vkBindBufferMemory);
    DISPATCH(vkCreateImage);
    DISPATCH(vkDestroyImage);
    DISPATCH(vkGetImageMemoryRequirements);

    if (strcmp(pName, "vkGetPhysicalDeviceProperties2KHR") == 0)
        return (PFN_vkVoidFunction)(&vkGetPhysicalDeviceProperties2);
    if (strcmp(pName, "vkGetPhysicalDeviceFeatures2KHR") == 0)
        return (PFN_vkVoidFunction)(&vkGetPhysicalDeviceFeatures2);
    if (strcmp(pName, "vkGetPhysicalDeviceMemoryProperties2KHR") == 0)
        return (PFN_vkVoidFunction)(&vkGetPhysicalDeviceMemoryProperties2);
    if (strcmp(pName, "vkGetPhysicalDeviceFormatProperties2KHR") == 0)
        return (PFN_vkVoidFunction)(&vkGetPhysicalDeviceFormatProperties2);
    if (strcmp(pName, "vkGetPhysicalDeviceImageFormatProperties2KHR") == 0)
        return (PFN_vkVoidFunction)(&vkGetPhysicalDeviceImageFormatProperties2);

    (void)instance;
    return NULL;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(
    VkDevice device, const char *pName)
{
    if (!pName) return NULL;
    DISPATCH(vkGetDeviceProcAddr);
    DISPATCH(vk_icdGetDeviceProcAddr);
    DISPATCH(vkGetDeviceQueue);
    DISPATCH(vkDestroyDevice);
    DISPATCH(vkDeviceWaitIdle);
    DISPATCH(vkQueueWaitIdle);
    DISPATCH(vkQueueSubmit);
    DISPATCH(vkAllocateMemory);
    DISPATCH(vkFreeMemory);
    DISPATCH(vkMapMemory);
    DISPATCH(vkUnmapMemory);
    DISPATCH(vkGetDeviceMemoryCommitment);
    DISPATCH(vkCreateBuffer);
    DISPATCH(vkDestroyBuffer);
    DISPATCH(vkGetBufferMemoryRequirements);
    DISPATCH(vkBindBufferMemory);
    DISPATCH(vkCreateImage);
    DISPATCH(vkDestroyImage);
    DISPATCH(vkGetImageMemoryRequirements);
    (void)device;
    return NULL;
}

#undef DISPATCH

/* ICD interface entry points preferred by modern loaders. */
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(
    VkInstance instance, const char *pName)
{
    return vkGetInstanceProcAddr(instance, pName);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetDeviceProcAddr(
    VkDevice device, const char *pName)
{
    return vkGetDeviceProcAddr(device, pName);
}
