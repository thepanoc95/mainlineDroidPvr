/*
 * kms_present.c - minimal KMS presenter for the chroot side.
 *
 * Receives a rendered dmabuf from the Android PVR daemon and scans it out
 * via DRM/KMS on /dev/dri/card0 (MTK). Must run after Android framework is
 * stopped (so KMS master is free).
 *
 * Build (Termux): clang --target=aarch64-linux-android36 -O2 -Wall -I../include \
 *    -o pvr_kms_present kms_present.c -ldrm
 * Build (chroot): gcc -O2 -Wall -I../include -o pvr_kms_present kms_present.c $(pkg-config --cflags --libs libdrm)
 *
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

#include "../include/pvr_bridge_proto.h"

static int write_full(int fd, const void *buf, size_t len) {
    const unsigned char *p = buf;
    while (len) { ssize_t r = write(fd,p,len); if(r<0){if(errno==EINTR)continue;return -1;} p+=r; len-=(size_t)r; }
    return 0;
}
static int read_full(int fd, void *buf, size_t len) {
    unsigned char *p = buf;
    while (len) { ssize_t r = read(fd,p,len); if(r==0) return -1; if(r<0){if(errno==EINTR)continue;return -1;} p+=r; len-=(size_t)r; }
    return 0;
}
static int connect_sock(const char *path) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) { perror("socket"); return -1; }
    struct sockaddr_un addr; memset(&addr,0,sizeof(addr)); addr.sun_family=AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path)-1);
    if (connect(fd,(struct sockaddr*)&addr,sizeof(addr))!=0){ perror("connect"); close(fd); return -1; }
    return fd;
}
static int recv_msg(int fd, struct pvr_bridge_msg *out, void **out_payload, int *out_fds, int *inout_nfds) {
    *out_payload=NULL;
    struct iovec iov; iov.iov_base=out; iov.iov_len=sizeof(*out);
    char cmsgbuf[CMSG_SPACE(sizeof(int)*4)];
    struct msghdr msg; memset(&msg,0,sizeof(msg)); msg.msg_iov=&iov; msg.msg_iovlen=1; msg.msg_control=cmsgbuf; msg.msg_controllen=sizeof(cmsgbuf);
    ssize_t r = recvmsg(fd,&msg,MSG_WAITALL);
    if (r != (ssize_t)sizeof(*out)) { perror("recvmsg"); return -1; }
    int nfds=0;
    for(struct cmsghdr *c=CMSG_FIRSTHDR(&msg); c; c=CMSG_NXTHDR(&msg,c)){
        if(c->cmsg_level==SOL_SOCKET && c->cmsg_type==SCM_RIGHTS){
            int n=(int)((c->cmsg_len-CMSG_LEN(0))/sizeof(int));
            for(int j=0;j<n && nfds<*inout_nfds;j++) memcpy(&out_fds[nfds++], CMSG_DATA(c)+j*sizeof(int), sizeof(int));
        }
    }
    *inout_nfds=nfds;
    if(out->payload_len){ *out_payload=malloc(out->payload_len); if(!*out_payload) return -1; if(read_full(fd,*out_payload,out->payload_len)!=0){perror("payload"); free(*out_payload); *out_payload=NULL; return -1;} }
    return 0;
}
static int do_rpc(const char *sock, uint32_t cmd, const void *payload, uint32_t plen,
                  struct pvr_bridge_msg *out, void **out_payload, int *fds, int *nfds) {
    int fd=connect_sock(sock); if(fd<0) return -1;
    struct pvr_bridge_msg m; pvr_bridge_msg_init(&m,cmd); m.payload_len=plen;
    if(write_full(fd,&m,sizeof(m))!=0 || (plen && write_full(fd,payload,plen)!=0)){ perror("write"); close(fd); return -1; }
    int rc=recv_msg(fd,out,out_payload,fds,nfds); close(fd); return rc;
}


static int pick_mode_connector(int drmFd, drmModeRes *res, uint32_t *conn_id, uint32_t *crtc_id, drmModeModeInfo *mode) {
    for (int i=0;i<res->count_connectors;i++) {
        drmModeConnector *conn = drmModeGetConnector(drmFd, res->connectors[i]);
        if (!conn) continue;
        if (conn->connection != DRM_MODE_CONNECTED || conn->count_modes == 0) { drmModeFreeConnector(conn); continue; }
        *conn_id = conn->connector_id;
        *mode = conn->modes[0];
        /* find encoder/crtc */
        drmModeEncoder *enc = NULL;
        if (conn->encoder_id) enc = drmModeGetEncoder(drmFd, conn->encoder_id);
        if (enc && enc->crtc_id) { *crtc_id = enc->crtc_id; drmModeFreeEncoder(enc); drmModeFreeConnector(conn); return 0; }
        if (enc) drmModeFreeEncoder(enc);
        for (int e=0;e<conn->count_encoders;e++) {
            enc = drmModeGetEncoder(drmFd, conn->encoders[e]);
            if (!enc) continue;
            for (int c=0;c<res->count_crtcs;c++) {
                if (enc->possible_crtcs & (1<<c)) { *crtc_id = res->crtcs[c]; drmModeFreeEncoder(enc); drmModeFreeConnector(conn); return 0; }
            }
            drmModeFreeEncoder(enc);
        }
        drmModeFreeConnector(conn);
    }
    return -1;
}

int main(int argc, char **argv) {
    const char *sock = PVR_BRIDGE_DEFAULT_SOCKET;
    const char *card = "/dev/dri/card0";
    int hold = 5;
    int i=1;
    while(i<argc){
        if(strcmp(argv[i],"-s")==0 && i+1<argc){ sock=argv[++i]; }
        else if(strcmp(argv[i],"--card")==0 && i+1<argc){ card=argv[++i]; }
        else if(strcmp(argv[i],"--hold")==0 && i+1<argc){ hold=atoi(argv[++i]); }
        else { fprintf(stderr,"Usage: %s [-s sock] [--card /dev/dri/card0] [--hold secs]\n", argv[0]); return 2; }
        i++;
    }

    /* 1. Ask daemon to render into a dmabuf */
    struct pvr_render_req req = {256,256};
    struct pvr_bridge_msg out; void *payload=NULL; int fds[4]; int nfds=4;
    if (do_rpc(sock,PVR_CMD_RENDER_DMABUF,&req,sizeof(req),&out,&payload,fds,&nfds)!=0) { fprintf(stderr,"rpc failed\n"); return 1; }
    if (out.status != PVR_STATUS_OK || nfds < 1 || !payload) { fprintf(stderr,"daemon error\n"); return 1; }
    struct pvr_dmabuf_resp resp; memcpy(&resp,payload,sizeof(resp));
    int dmabuf_fd = fds[0];
    printf("Got dmabuf fd=%d %ux%u stride=%u fourcc=0x%08x\n", dmabuf_fd, resp.width, resp.height, resp.stride, resp.format);

    /* 2. Open KMS card and scan out */
    int drmFd = open(card, O_RDWR | O_CLOEXEC);
    if (drmFd < 0) { perror(card); return 1; }
    if (drmSetMaster(drmFd) != 0) {
        fprintf(stderr,"drmSetMaster failed: %s (stop Android framework first: su -c stop)\n", strerror(errno));
        /* continue anyway, might already be master */
    }
    drmModeRes *res = drmModeGetResources(drmFd);
    if (!res) { perror("drmModeGetResources"); return 1; }
    uint32_t conn_id=0, crtc_id=0; drmModeModeInfo mode;
    if (pick_mode_connector(drmFd, res, &conn_id, &crtc_id, &mode) != 0) {
        fprintf(stderr,"No connected KMS connector found on %s\n", card); return 1;
    }
    printf("Using connector %u crtc %u mode %s %ux%u\n", conn_id, crtc_id, mode.name, mode.hdisplay, mode.vdisplay);

    uint32_t handles[4]={0}, pitches[4]={0}, offsets[4]={0};
    pitches[0]=resp.stride; offsets[0]=0;
    int ret = drmPrimeFDToHandle(drmFd, dmabuf_fd, &handles[0]);
    if (ret != 0) { fprintf(stderr,"drmPrimeFDToHandle failed: %s\n", strerror(errno)); return 1; }
    uint32_t fb_id=0;
    ret = drmModeAddFB2(drmFd, resp.width, resp.height, resp.format, handles, pitches, offsets, &fb_id, 0);
    if (ret != 0) { fprintf(stderr,"drmModeAddFB2 failed: %s\n", strerror(errno)); return 1; }
    printf("FB id=%u\n", fb_id);

    drmModeCrtcPtr old = drmModeGetCrtc(drmFd, crtc_id);
    ret = drmModeSetCrtc(drmFd, crtc_id, fb_id, 0, 0, &conn_id, 1, &mode);
    if (ret != 0) { fprintf(stderr,"drmModeSetCrtc failed: %s\n", strerror(errno)); return 1; }
    printf("Displayed. Holding for %d seconds...\n", hold);
    sleep(hold);

    /* restore */
    if (old) {
        drmModeSetCrtc(drmFd, crtc_id, old->buffer_id, old->x, old->y, &conn_id, 1, &old->mode);
        drmModeFreeCrtc(old);
    }
    drmModeRmFB(drmFd, fb_id);
    drmModeFreeResources(res);
    close(dmabuf_fd);
    close(drmFd);
    printf("Done.\n");
    return 0;
}
