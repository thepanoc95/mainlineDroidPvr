/* SPDX-License-Identifier: MIT */
#ifndef PVR_VK_PROTO_H
#define PVR_VK_PROTO_H

#include <stdint.h>
#include "vulkan/vulkan.h"

#define PVR_VK_MAGIC       0x50564B31u /* "PVK1" */
#define PVR_VK_VERSION     1u
/* Must be visible from both Android and the proot-distro chroot; Termux home is shared. */
#define PVR_VK_DEFAULT_SOCKET "/data/data/com.termux/files/home/pvr-vk.sock"
#define PVR_VK_MAX_PAYLOAD (4u * 1024u * 1024u)

#define PVR_VK_MAX_EXTENSIONS     128u
#define PVR_VK_MAX_PHYSDEVICES    16u
#define PVR_VK_MAX_QUEUE_FAMILIES 16u
#define PVR_VK_MAX_HANDLES        64u

enum pvr_vk_cmd {
    PVR_VK_CMD_PING                         = 1,
    PVR_VK_CMD_ENUMERATE_INSTANCE_VERSION   = 2,
    PVR_VK_CMD_ENUMERATE_INSTANCE_EXTENSIONS= 3,
    PVR_VK_CMD_CREATE_INSTANCE              = 4,
    PVR_VK_CMD_DESTROY_INSTANCE             = 5,
    PVR_VK_CMD_ENUMERATE_PHYSICAL_DEVICES    = 6,
    PVR_VK_CMD_GET_PHYSICAL_DEVICE_PROPERTIES= 7,
    PVR_VK_CMD_GET_PHYSICAL_DEVICE_QUEUE_FAMILIES = 8,
    PVR_VK_CMD_GET_PHYSICAL_DEVICE_FEATURES = 9,
    PVR_VK_CMD_GET_PHYSICAL_DEVICE_MEMORY_PROPERTIES = 10,
    PVR_VK_CMD_GET_PHYSICAL_DEVICE_FORMAT_PROPERTIES = 11,
    PVR_VK_CMD_ENUMERATE_DEVICE_EXTENSIONS  = 12,
    PVR_VK_CMD_CREATE_DEVICE                = 13,
    PVR_VK_CMD_DESTROY_DEVICE               = 14,
    PVR_VK_CMD_GET_DEVICE_QUEUE             = 15,
};

enum pvr_vk_status {
    PVR_VK_STATUS_OK  = 0,
    PVR_VK_STATUS_ERR = 1,
    PVR_VK_STATUS_BAD = 2,
};

enum pvr_vk_handle_type {
    PVR_VK_HANDLE_INSTANCE   = 1,
    PVR_VK_HANDLE_PHYSDEVICE = 2,
    PVR_VK_HANDLE_DEVICE     = 3,
    PVR_VK_HANDLE_QUEUE      = 4,
};

struct pvr_vk_msg {
    uint32_t magic;
    uint32_t version;
    uint32_t cmd;
    uint32_t status;
    uint32_t payload_len;
    uint32_t reserved;
};

static inline void pvr_vk_msg_init(struct pvr_vk_msg *m, uint32_t cmd)
{
    m->magic = PVR_VK_MAGIC;
    m->version = PVR_VK_VERSION;
    m->cmd = cmd;
    m->status = PVR_VK_STATUS_OK;
    m->payload_len = 0;
    m->reserved = 0;
}

/* Handles are opaque tokens; the high nibble carries the object type. */
#define PVR_VK_HANDLE_TYPE_SHIFT 60ULL
#define PVR_VK_HANDLE_INDEX_MASK ((1ULL << 60ULL) - 1ULL)

static inline uint64_t pvr_vk_make_handle(uint32_t type, uint32_t index)
{
    return ((uint64_t)(type & 0xF) << PVR_VK_HANDLE_TYPE_SHIFT) | ((uint64_t)index + 1ULL);
}
static inline uint32_t pvr_vk_handle_type(uint64_t h)
{
    return (uint32_t)((h >> PVR_VK_HANDLE_TYPE_SHIFT) & 0xF);
}
static inline uint32_t pvr_vk_handle_index(uint64_t h)
{
    return (uint32_t)((h & PVR_VK_HANDLE_INDEX_MASK) - 1ULL);
}

/* Request/response payloads. All Vulkan structs use the vendored Khronos
 * headers so the bionic server and glibc/musl client share the same ABI. */
struct pvr_vk_req_create_instance {
    uint32_t api_version; /* 0 means VK_API_VERSION_1_0 */
    uint32_t reserved;
};
struct pvr_vk_req_handle {
    uint64_t handle;
};
struct pvr_vk_req_phys {
    uint64_t instance;
    uint64_t phys;
};
struct pvr_vk_req_format {
    uint64_t phys;
    uint32_t format;
    uint32_t tiling;
    uint32_t flags;
    uint32_t reserved;
};
struct pvr_vk_req_queue_family {
    uint64_t phys;
    uint32_t count;
    uint32_t reserved;
};
struct pvr_vk_req_device_queue {
    uint64_t device;
    uint32_t family;
    uint32_t index;
};

struct pvr_vk_rsp_version {
    uint32_t result;
    uint32_t version;
};
struct pvr_vk_rsp_extensions {
    uint32_t count;
    uint32_t reserved;
    VkExtensionProperties props[PVR_VK_MAX_EXTENSIONS];
};
struct pvr_vk_rsp_phys_devices {
    uint32_t count;
    uint32_t reserved;
    uint64_t handles[PVR_VK_MAX_PHYSDEVICES];
};
struct pvr_vk_rsp_phys_props {
    VkPhysicalDeviceProperties props;
};
struct pvr_vk_rsp_queue_family {
    uint32_t count;
    uint32_t reserved;
    VkQueueFamilyProperties props[PVR_VK_MAX_QUEUE_FAMILIES];
};
struct pvr_vk_rsp_features {
    VkPhysicalDeviceFeatures features;
};
struct pvr_vk_rsp_mem_props {
    VkPhysicalDeviceMemoryProperties props;
};
struct pvr_vk_rsp_format_props {
    VkFormatProperties props;
};
struct pvr_vk_rsp_handle {
    uint64_t handle;
    uint32_t result;
    uint32_t reserved;
};

#endif
