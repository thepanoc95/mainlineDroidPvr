/*
 * client.c - runs inside a mainline-distro chroot (glibc/musl, no bionic).
 * Talks to the Android-side daemon over a Unix socket.
 *
 * Commands:
 *   ping
 *   info
 *   triangle [out.ppm] [w h]
 *   dmabuf [out.ppm] [w h]   (receives dmabuf FD via SCM_RIGHTS, mmaps/copies to PPM as proof)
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
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0) { perror("connect"); close(fd); return -1; }
    return fd;
}

static int recv_msg(int fd, struct pvr_bridge_msg *out, void **out_payload, int *out_fds, int *inout_nfds) {
    *out_payload = NULL;
    struct iovec iov; iov.iov_base = out; iov.iov_len = sizeof(*out);
    char cmsgbuf[CMSG_SPACE(sizeof(int)*4)];
    struct msghdr msg; memset(&msg,0,sizeof(msg));
    msg.msg_iov = &iov; msg.msg_iovlen = 1;
    msg.msg_control = cmsgbuf; msg.msg_controllen = sizeof(cmsgbuf);
    ssize_t r = recvmsg(fd, &msg, MSG_WAITALL);
    if (r != (ssize_t)sizeof(*out)) { perror("recvmsg hdr"); return -1; }
    int nfds = 0;
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg,c)) {
        if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
            int n = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
            for (int i=0;i<n && nfds < *inout_nfds;i++) {
                memcpy(&out_fds[nfds++], CMSG_DATA(c) + i*sizeof(int), sizeof(int));
            }
        }
    }
    *inout_nfds = nfds;
    if (out->payload_len) {
        *out_payload = malloc(out->payload_len);
        if (!*out_payload) return -1;
        if (read_full(fd, *out_payload, out->payload_len) != 0) { perror("read payload"); free(*out_payload); *out_payload=NULL; return -1; }
    }
    return 0;
}

static int do_rpc(const char *sock, uint32_t cmd, const void *payload, uint32_t plen,
                  struct pvr_bridge_msg *out, void **out_payload, int *fds, int *nfds) {
    int fd = connect_sock(sock); if (fd < 0) return -1;
    struct pvr_bridge_msg m; pvr_bridge_msg_init(&m, cmd); m.payload_len = plen;
    if (write_full(fd,&m,sizeof(m))!=0 || (plen && write_full(fd,payload,plen)!=0)) { perror("write"); close(fd); return -1; }
    int rc = recv_msg(fd, out, out_payload, fds, nfds);
    close(fd);
    return rc;
}

static int write_ppm_from_dmabuf(const char *path, int dmabuf_fd, uint32_t w, uint32_t h, uint32_t stride) {
    size_t size = (size_t)stride * h;
    void *map = mmap(NULL, size, PROT_READ, MAP_SHARED, dmabuf_fd, 0);
    if (map == MAP_FAILED) { perror("mmap dmabuf"); return -1; }
    FILE *f = fopen(path, "wb"); if(!f){ perror(path); munmap(map,size); return -1; }
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (uint32_t y=0;y<h;y++) {
        unsigned char *row = (unsigned char*)map + (size_t)y * stride;
        for (uint32_t x=0;x<w;x++) {
            /* assume ARGB8888/XRGB8888 in memory as BGRA on little-endian */
            unsigned char b=row[x*4+0], g=row[x*4+1], r=row[x*4+2];
            fputc(r,f); fputc(g,f); fputc(b,f);
        }
    }
    fclose(f); munmap(map,size); return 0;
}

static void usage(const char *p) {
    fprintf(stderr, "Usage: %s [-s socket] <ping|info|triangle [out.ppm] [w h]|dmabuf [out.ppm] [w h]>\n", p);
}

int main(int argc, char **argv) {
    const char *sock = PVR_BRIDGE_DEFAULT_SOCKET;
    int i = 1;
    if (i+1 < argc && strcmp(argv[i],"-s")==0) { sock = argv[i+1]; i+=2; }
    if (i >= argc) { usage(argv[0]); return 2; }
    const char *cmd = argv[i++];
    struct pvr_bridge_msg out; void *payload = NULL; int fds[4]; int nfds=4;

    if (strcmp(cmd,"ping")==0) {
        if (do_rpc(sock,PVR_CMD_PING,NULL,0,&out,&payload,fds,&nfds)!=0) return 1;
        printf("status=%u len=%u\n", out.status, out.payload_len);
        if (payload) fwrite(payload,1,out.payload_len,stdout);
        printf("\n");
    } else if (strcmp(cmd,"info")==0) {
        if (do_rpc(sock,PVR_CMD_GET_INFO,NULL,0,&out,&payload,fds,&nfds)!=0) return 1;
        printf("status=%u\n", out.status);
        if (payload) fwrite(payload,1,out.payload_len,stdout);
    } else if (strcmp(cmd,"triangle")==0) {
        const char *outpath = (i<argc)?argv[i++]:"triangle.ppm";
        struct pvr_render_req req = {256,256};
        if (i+1 < argc) { req.width = (uint32_t)atoi(argv[i++]); req.height=(uint32_t)atoi(argv[i++]); }
        if (do_rpc(sock,PVR_CMD_RENDER_TRIANGLE,&req,sizeof(req),&out,&payload,fds,&nfds)!=0) return 1;
        if (out.status != PVR_STATUS_OK) { fprintf(stderr,"daemon error: "); if(payload) fwrite(payload,1,out.payload_len,stderr); fprintf(stderr,"\n"); free(payload); return 1; }
        FILE *f=fopen(outpath,"wb"); if(!f){perror(outpath); free(payload); return 1;}
        fwrite(payload,1,out.payload_len,f); fclose(f);
        printf("Wrote %s (%u bytes)\n", outpath, out.payload_len);
    } else if (strcmp(cmd,"dmabuf")==0) {
        const char *outpath = (i<argc)?argv[i++]:"triangle_dmabuf.ppm";
        struct pvr_render_req req = {256,256};
        if (i+1 < argc) { req.width = (uint32_t)atoi(argv[i++]); req.height=(uint32_t)atoi(argv[i++]); }
        if (do_rpc(sock,PVR_CMD_RENDER_DMABUF,&req,sizeof(req),&out,&payload,fds,&nfds)!=0) return 1;
        if (out.status != PVR_STATUS_OK) { fprintf(stderr,"daemon error: "); if(payload) fwrite(payload,1,out.payload_len,stderr); fprintf(stderr,"\n"); free(payload); return 1; }
        if (nfds < 1 || !payload || out.payload_len < sizeof(struct pvr_dmabuf_resp)) { fprintf(stderr,"missing fd/payload\n"); return 1; }
        struct pvr_dmabuf_resp resp; memcpy(&resp,payload,sizeof(resp));
        printf("dmabuf fd=%d %ux%u stride=%u fourcc=0x%08x size=%u\n", fds[0], resp.width, resp.height, resp.stride, resp.format, resp.size);
        if (write_ppm_from_dmabuf(outpath, fds[0], resp.width, resp.height, resp.stride)==0)
            printf("Wrote %s from dmabuf\n", outpath);
        close(fds[0]);
    } else {
        usage(argv[0]); return 2;
    }
    free(payload);
    return 0;
}
