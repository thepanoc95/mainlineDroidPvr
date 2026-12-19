/* SPDX-License-Identifier: MIT */
#ifndef PVR_BRIDGE_PROTO_H
#define PVR_BRIDGE_PROTO_H

#include <stdint.h>

#define PVR_BRIDGE_MAGIC 0x50565242u /* 'PVRB' */
#define PVR_BRIDGE_VERSION 3
#define PVR_BRIDGE_DEFAULT_SOCKET "/data/local/tmp/pvr-bridge.sock"
#define PVR_BRIDGE_MAX_PAYLOAD (4 * 1024 * 1024)

enum pvr_bridge_cmd {
    PVR_CMD_PING             = 1,
    PVR_CMD_GET_INFO         = 2,
    PVR_CMD_RENDER_TRIANGLE  = 3, /* renders offscreen, returns PPM payload */
    PVR_CMD_RENDER_DMABUF    = 4, /* renders to a dma-buf, returns metadata + dmabuf fd via SCM_RIGHTS */
    PVR_CMD_QUIT             = 99,
};

enum pvr_bridge_status {
    PVR_STATUS_OK    = 0,
    PVR_STATUS_ERR   = 1,
    PVR_STATUS_BAD   = 2,
};

struct pvr_bridge_msg {
    uint32_t magic;
    uint32_t version;
    uint32_t cmd;
    uint32_t status;
    uint32_t payload_len;
    uint32_t reserved;
    /* followed by payload_len bytes */
};

struct pvr_render_req {
    uint32_t width;
    uint32_t height;
};

/* Response payload for PVR_CMD_RENDER_DMABUF. The dma-buf fd is sent as
 * SCM_RIGHTS (1 fd). Optional sync fence fd may be sent as second SCM_RIGHTS fd. */
struct pvr_dmabuf_resp {
    uint32_t width;
    uint32_t height;
    uint32_t stride;   /* bytes */
    uint32_t format;   /* DRM fourcc, e.g. DRM_FORMAT_ARGB8888 */
    uint32_t size;
    uint32_t flags;    /* bit0: has_fence_fd */
};

static inline void pvr_bridge_msg_init(struct pvr_bridge_msg *m, uint32_t cmd)
{
    m->magic = PVR_BRIDGE_MAGIC;
    m->version = PVR_BRIDGE_VERSION;
    m->cmd = cmd;
    m->status = PVR_STATUS_OK;
    m->payload_len = 0;
    m->reserved = 0;
}

#endif
