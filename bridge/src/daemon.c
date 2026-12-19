/*
 * daemon.c - runs on Android (bionic) side as root.
 * Owns the proprietary PVR EGL/GLES stack and serves requests over a Unix socket.
 *
 * Supports:
 *  - PING / GET_INFO
 *  - RENDER_TRIANGLE: returns PPM bytes
 *  - RENDER_DMABUF: renders into a dma-buf and passes it via SCM_RIGHTS
 *
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "../include/pvr_bridge_proto.h"

/* Minimal DRM fourcc (avoid header dependency on Android side). */
#ifndef DRM_FORMAT_ARGB8888
#define DRM_FORMAT_ARGB8888 0x34325241u /* 'AR24' */
#endif
#ifndef DRM_FORMAT_XRGB8888
#define DRM_FORMAT_XRGB8888 0x34325258u /* 'XR24' */
#endif

/* EGL/GLES minimal types/constants */
typedef unsigned int EGLBoolean; typedef unsigned int EGLenum; typedef int32_t EGLint;
typedef void *EGLDisplay; typedef void *EGLConfig; typedef void *EGLSurface; typedef void *EGLContext;
typedef void *EGLImage; typedef void *NativeDisplayType;
typedef unsigned int GLenum; typedef unsigned int GLuint; typedef int GLint; typedef int GLsizei;
typedef float GLfloat; typedef unsigned char GLubyte; typedef unsigned int GLbitfield; typedef void GLvoid;
typedef intptr_t EGLAttrib;
#define EGL_DEFAULT_DISPLAY ((NativeDisplayType)0)
#define EGL_NO_DISPLAY ((EGLDisplay)0)
#define EGL_NO_CONTEXT ((EGLContext)0)
#define EGL_NO_SURFACE ((EGLSurface)0)
#define EGL_NO_IMAGE ((EGLImage)0)
#define EGL_PBUFFER_BIT 0x0001
#define EGL_OPENGL_ES2_BIT 0x0004
#define EGL_SURFACE_TYPE 0x3033
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_RED_SIZE 0x3024
#define EGL_GREEN_SIZE 0x3023
#define EGL_BLUE_SIZE 0x3022
#define EGL_ALPHA_SIZE 0x3021
#define EGL_WIDTH 0x3057
#define EGL_HEIGHT 0x3056
#define EGL_NONE 0x3038
#define EGL_CONTEXT_CLIENT_VERSION 0x3098
#define EGL_LINUX_DMA_BUF_EXT 0x3270
#define EGL_LINUX_DRM_FOURCC_EXT 0x3271
#define EGL_DMA_BUF_PLANE0_FD_EXT 0x3272
#define EGL_DMA_BUF_PLANE0_OFFSET_EXT 0x3273
#define EGL_DMA_BUF_PLANE0_PITCH_EXT 0x3274
#define EGL_SYNC_NATIVE_FENCE_ANDROID 0x3144
#define EGL_SYNC_NATIVE_FENCE_FD_ANDROID 0x3145
#define EGL_NO_SYNC ((void*)0)

#define GL_COLOR_BUFFER_BIT 0x00004000
#define GL_TRIANGLES 0x0004
#define GL_FLOAT 0x1406
#define GL_FALSE 0
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_VENDOR 0x1F00
#define GL_FRAMEBUFFER 0x8D40
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_RENDERBUFFER 0x8D41
#define GL_TEXTURE_2D 0x0DE1

static void *sym0(const char *n){ return dlsym(RTLD_DEFAULT,n); }

static int read_full(int fd, void *buf, size_t len) {
    unsigned char *p = buf;
    while (len) { ssize_t r = read(fd, p, len); if (r == 0) return -1; if (r < 0) { if (errno == EINTR) continue; return -1; } p += r; len -= (size_t)r; }
    return 0;
}

static int send_msg_fds(int fd, uint32_t cmd, uint32_t status, const void *payload, uint32_t len,
                        const int *fds, int nfds) {
    struct pvr_bridge_msg m; pvr_bridge_msg_init(&m, cmd); m.status = status; m.payload_len = len;
    struct iovec iov[2];
    iov[0].iov_base = &m; iov[0].iov_len = sizeof(m);
    iov[1].iov_base = (void*)payload; iov[1].iov_len = len;
    char cmsgbuf[CMSG_SPACE(sizeof(int)*2)];
    struct msghdr msg; memset(&msg,0,sizeof(msg));
    msg.msg_iov = iov; msg.msg_iovlen = payload ? 2 : 1;
    if (nfds > 0) {
        msg.msg_control = cmsgbuf; msg.msg_controllen = CMSG_SPACE(sizeof(int)*nfds);
        struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
        cmsg->cmsg_level = SOL_SOCKET; cmsg->cmsg_type = SCM_RIGHTS;
        cmsg->cmsg_len = CMSG_LEN(sizeof(int)*nfds);
        memcpy(CMSG_DATA(cmsg), fds, sizeof(int)*nfds);
        msg.msg_controllen = cmsg->cmsg_len;
    }
    ssize_t r = sendmsg(fd, &msg, 0);
    return (r < 0) ? -1 : 0;
}
static int send_msg(int fd, uint32_t cmd, uint32_t status, const void *payload, uint32_t len) {
    return send_msg_fds(fd, cmd, status, payload, len, NULL, 0);
}

static void preload_vendor(void) {
    const char *libs[] = {
        "/system/lib64/libEGL.so",
        "/system/lib64/libGLESv1_CM.so",
        "/system/lib64/libGLESv2.so",
        "/system/lib64/libGLESv3.so",
        "/system/lib64/libvulkan.so",
        "/vendor/lib64/libmtk_sync.so","/vendor/lib64/libPVRMtkutils.so",
        "/vendor/lib64/libsrv_um.so","/vendor/lib64/libusc.so","/vendor/lib64/libglslcompiler.so",
        "/vendor/lib64/libufwriter.so","/vendor/lib64/libIMGegl.so",
        "/vendor/lib64/egl/mt6855/libEGL_mtk.so","/vendor/lib64/egl/mt6855/libGLESv2_mtk.so", NULL
    };
    for (int i=0; libs[i]; i++) {
        void *h = dlopen(libs[i], RTLD_NOW | RTLD_GLOBAL);
        fprintf(stderr, "[daemon] dlopen %s: %s\n", libs[i], h?"OK":(dlerror()?dlerror():"fail"));
    }
}

static const char *vs_src =
    "attribute vec2 aPos; attribute vec3 aColor; varying vec3 vColor;\n"
    "void main(){ vColor=aColor; gl_Position=vec4(aPos,0.0,1.0); }\n";
static const char *fs_src =
    "precision mediump float; varying vec3 vColor; void main(){ gl_FragColor=vec4(vColor,1.0); }\n";

struct gl_api {
    GLuint (*glCreateShader)(GLenum);
    void (*glShaderSource)(GLuint,GLsizei,const char*const*,const GLint*);
    void (*glCompileShader)(GLuint);
    GLuint (*glCreateProgram)(void);
    void (*glAttachShader)(GLuint,GLuint);
    void (*glBindAttribLocation)(GLuint,GLuint,const char*);
    void (*glLinkProgram)(GLuint);
    void (*glUseProgram)(GLuint);
    void (*glVertexAttribPointer)(GLuint,GLint,GLenum,unsigned char,GLsizei,const void*);
    void (*glEnableVertexAttribArray)(GLuint);
    void (*glViewport)(GLint,GLint,GLsizei,GLsizei);
    void (*glClearColor)(float,float,float,float);
    void (*glClear)(GLbitfield);
    void (*glDrawArrays)(GLenum,GLint,GLsizei);
    void (*glFinish)(void);
    void (*glReadPixels)(GLint,GLint,GLsizei,GLsizei,GLenum,GLenum,GLvoid*);
    const GLubyte* (*glGetString)(GLenum);
    void (*glGenFramebuffers)(GLsizei,GLuint*);
    void (*glBindFramebuffer)(GLenum,GLuint);
    void (*glFramebufferRenderbuffer)(GLenum,GLenum,GLenum,GLuint);
    void (*glGenRenderbuffers)(GLsizei,GLuint*);
    void (*glBindRenderbuffer)(GLenum,GLuint);
    void (*glEGLImageTargetRenderbufferStorageOES)(GLenum, void*);
};

static int load_gl(struct gl_api *gl, void* (*getProc)(const char*)) {
    #define L(n) gl->n = (void*)(getProc?getProc(#n):sym0(#n)); if(!gl->n) return -1;
    L(glCreateShader) L(glShaderSource) L(glCompileShader) L(glCreateProgram)
    L(glAttachShader) L(glBindAttribLocation) L(glLinkProgram) L(glUseProgram)
    L(glVertexAttribPointer) L(glEnableVertexAttribArray) L(glViewport)
    L(glClearColor) L(glClear) L(glDrawArrays) L(glFinish) L(glReadPixels)
    #undef L
    gl->glGetString = (void*)(getProc?getProc("glGetString"):sym0("glGetString"));
    gl->glGenFramebuffers = (void*)(getProc?getProc("glGenFramebuffers"):sym0("glGenFramebuffers"));
    gl->glBindFramebuffer = (void*)(getProc?getProc("glBindFramebuffer"):sym0("glBindFramebuffer"));
    gl->glFramebufferRenderbuffer = (void*)(getProc?getProc("glFramebufferRenderbuffer"):sym0("glFramebufferRenderbuffer"));
    gl->glGenRenderbuffers = (void*)(getProc?getProc("glGenRenderbuffers"):sym0("glGenRenderbuffers"));
    gl->glBindRenderbuffer = (void*)(getProc?getProc("glBindRenderbuffer"):sym0("glBindRenderbuffer"));
    gl->glEGLImageTargetRenderbufferStorageOES = (void*)(getProc?getProc("glEGLImageTargetRenderbufferStorageOES"):sym0("glEGLImageTargetRenderbufferStorageOES"));
    return 0;
}

static void draw_triangle_gl(struct gl_api *gl, uint32_t w, uint32_t h) {
    GLuint vs=gl->glCreateShader(GL_VERTEX_SHADER); gl->glShaderSource(vs,1,&vs_src,NULL); gl->glCompileShader(vs);
    GLuint fs=gl->glCreateShader(GL_FRAGMENT_SHADER); gl->glShaderSource(fs,1,&fs_src,NULL); gl->glCompileShader(fs);
    GLuint prog=gl->glCreateProgram(); gl->glAttachShader(prog,vs); gl->glAttachShader(prog,fs);
    gl->glBindAttribLocation(prog,0,"aPos"); gl->glBindAttribLocation(prog,1,"aColor"); gl->glLinkProgram(prog); gl->glUseProgram(prog);
    static const GLfloat verts[] = { 0.0f,0.8f, 1,0,0,  -0.8f,-0.8f, 0,1,0,  0.8f,-0.8f, 0,0,1 };
    gl->glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,5*sizeof(float),verts); gl->glEnableVertexAttribArray(0);
    gl->glVertexAttribPointer(1,3,GL_FLOAT,GL_FALSE,5*sizeof(float),verts+2); gl->glEnableVertexAttribArray(1);
    gl->glViewport(0,0,(GLsizei)w,(GLsizei)h); gl->glClearColor(0.05f,0.05f,0.08f,1.0f); gl->glClear(GL_COLOR_BUFFER_BIT);
    gl->glDrawArrays(GL_TRIANGLES,0,3); gl->glFinish();
}

static EGLBoolean init_egl_pbuffer(EGLDisplay *out_dpy, EGLContext *out_ctx, EGLSurface *out_surf,
                                   uint32_t w, uint32_t h, char *err, size_t errsz) {
    EGLDisplay (*eglGetDisplay)(NativeDisplayType)=sym0("eglGetDisplay");
    EGLBoolean (*eglInitialize)(EGLDisplay,EGLint*,EGLint*)=sym0("eglInitialize");
    EGLBoolean (*eglChooseConfig)(EGLDisplay,const EGLint*,EGLConfig*,EGLint,EGLint*)=sym0("eglChooseConfig");
    EGLSurface (*eglCreatePbufferSurface)(EGLDisplay,EGLConfig,const EGLint*)=sym0("eglCreatePbufferSurface");
    EGLContext (*eglCreateContext)(EGLDisplay,EGLConfig,EGLContext,const EGLint*)=sym0("eglCreateContext");
    EGLBoolean (*eglMakeCurrent)(EGLDisplay,EGLSurface,EGLSurface,EGLContext)=sym0("eglMakeCurrent");
    EGLint (*eglGetError)(void)=sym0("eglGetError");
    if(!eglGetDisplay||!eglInitialize){ snprintf(err,errsz,"missing EGL symbols"); return 0; }
    EGLDisplay dpy=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if(dpy==EGL_NO_DISPLAY){ snprintf(err,errsz,"no EGL display"); return 0; }
    EGLint maj=0,min=0; if(!eglInitialize(dpy,&maj,&min)){ snprintf(err,errsz,"eglInitialize 0x%x", eglGetError?eglGetError():0); return 0; }
    EGLint cfg_attribs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
    EGLConfig cfg=NULL; EGLint n=0; eglChooseConfig(dpy,cfg_attribs,&cfg,1,&n);
    if(n<1){ snprintf(err,errsz,"no EGLConfig"); return 0; }
    EGLint pbuf[]={EGL_WIDTH,(EGLint)w,EGL_HEIGHT,(EGLint)h,EGL_NONE};
    EGLSurface surf=eglCreatePbufferSurface(dpy,cfg,pbuf);
    EGLint ctxa[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
    EGLContext ctx=eglCreateContext(dpy,cfg,EGL_NO_CONTEXT,ctxa);
    if(!surf||surf==EGL_NO_SURFACE||!ctx||ctx==EGL_NO_CONTEXT){ snprintf(err,errsz,"surface/context fail 0x%x", eglGetError?eglGetError():0); return 0; }
    if(!eglMakeCurrent(dpy,surf,surf,ctx)){ snprintf(err,errsz,"makeCurrent fail 0x%x", eglGetError?eglGetError():0); return 0; }
    *out_dpy=dpy; *out_ctx=ctx; *out_surf=surf; return 1;
}

/* Render triangle to PPM buffer. */
static unsigned char *render_triangle_ppm(uint32_t w, uint32_t h, uint32_t *out_len, char *err, size_t errsz) {
    EGLDisplay dpy=NULL; EGLContext ctx=NULL; EGLSurface surf=NULL;
    if(!init_egl_pbuffer(&dpy,&ctx,&surf,w,h,err,errsz)) return NULL;
    void* (*eglGetProcAddress)(const char*)=sym0("eglGetProcAddress");
    struct gl_api gl; memset(&gl,0,sizeof(gl));
    if(load_gl(&gl, eglGetProcAddress)!=0){ snprintf(err,errsz,"missing GL symbols"); return NULL; }
    draw_triangle_gl(&gl,w,h);
    unsigned char *rgba = (unsigned char*)malloc((size_t)w*h*4);
    if(!rgba){ snprintf(err,errsz,"oom rgba"); return NULL; }
    gl.glReadPixels(0,0,(GLsizei)w,(GLsizei)h,GL_RGBA,GL_UNSIGNED_BYTE,rgba);
    char hdr[128]; int hlen = snprintf(hdr,sizeof(hdr),"P6\n%u %u\n255\n", w,h);
    size_t payload = (size_t)hlen + (size_t)w*h*3;
    unsigned char *out = (unsigned char*)malloc(payload);
    if(!out){ free(rgba); snprintf(err,errsz,"oom ppm"); return NULL; }
    memcpy(out,hdr,(size_t)hlen);
    unsigned char *dst = out + hlen;
    for(int y=(int)h-1;y>=0;y--) for(uint32_t x=0;x<w;x++){ unsigned char*p=rgba+((size_t)y*w+x)*4; *dst++=p[0];*dst++=p[1];*dst++=p[2]; }
    free(rgba);
    EGLBoolean (*eglDestroyContext)(EGLDisplay,EGLContext)=sym0("eglDestroyContext");
    EGLBoolean (*eglDestroySurface)(EGLDisplay,EGLSurface)=sym0("eglDestroySurface");
    EGLBoolean (*eglTerminate)(EGLDisplay)=sym0("eglTerminate");
    if(eglDestroyContext) eglDestroyContext(dpy,ctx);
    if(eglDestroySurface) eglDestroySurface(dpy,surf);
    if(eglTerminate) eglTerminate(dpy);
    *out_len = (uint32_t)payload;
    return out;
}

/* Create dmabuf from dma_heap and render into it via EGLImage. */
static int render_to_dmabuf(uint32_t w, uint32_t h, struct pvr_dmabuf_resp *resp, char *err, size_t errsz) {
    memset(resp,0,sizeof(*resp));
    /* Allocate dma-buf from system heap (MTK). */
    int heap = open("/dev/dma_heap/system", O_RDWR | O_CLOEXEC);
    if (heap < 0) heap = open("/dev/dma_heap/system-uncached", O_RDWR | O_CLOEXEC);
    if (heap < 0) { snprintf(err,errsz,"open dma_heap failed: %s", strerror(errno)); return -1; }
    uint32_t stride = w * 4;
    uint64_t size = (uint64_t)stride * h;
    /* dma_heap allocation ioctl */
    struct dma_heap_allocation_data { uint64_t len; uint32_t fd; uint32_t fd_flags; uint64_t heap_flags; };
    struct dma_heap_allocation_data data = { .len = size, .fd = 0, .fd_flags = O_RDWR | O_CLOEXEC, .heap_flags = 0 };
    #define DMA_HEAP_IOC_MAGIC 'H'
    #define DMA_HEAP_IOCTL_ALLOC _IOWR(DMA_HEAP_IOC_MAGIC, 0x0, struct dma_heap_allocation_data)
    if (ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &data) != 0) {
        close(heap); snprintf(err,errsz,"dma_heap alloc failed: %s", strerror(errno)); return -1;
    }
    close(heap);
    int dmabuf_fd = (int)data.fd;

    /* Setup EGL pbuffer context */
    EGLDisplay dpy=NULL; EGLContext ctx=NULL; EGLSurface surf=NULL;
    if(!init_egl_pbuffer(&dpy,&ctx,&surf,w,h,err,errsz)) { close(dmabuf_fd); return -1; }
    void* (*eglGetProcAddress)(const char*)=sym0("eglGetProcAddress");
    EGLImage (*eglCreateImage)(EGLDisplay,EGLContext,EGLenum,void*,const EGLint*) = (void*)(eglGetProcAddress?eglGetProcAddress("eglCreateImageKHR"):NULL);
    if(!eglCreateImage) eglCreateImage = (void*)(eglGetProcAddress?eglGetProcAddress("eglCreateImage"):NULL);
    EGLBoolean (*eglDestroyImage)(EGLDisplay,EGLImage) = (void*)(eglGetProcAddress?eglGetProcAddress("eglDestroyImageKHR"):NULL);
    if(!eglDestroyImage) eglDestroyImage = (void*)(eglGetProcAddress?eglGetProcAddress("eglDestroyImage"):NULL);
    if(!eglCreateImage){ snprintf(err,errsz,"no eglCreateImage"); close(dmabuf_fd); return -1; }

    const EGLint img_attrs[] = {
        EGL_WIDTH, (EGLint)w,
        EGL_HEIGHT, (EGLint)h,
        EGL_LINUX_DRM_FOURCC_EXT, (EGLint)DRM_FORMAT_ARGB8888,
        EGL_DMA_BUF_PLANE0_FD_EXT, dmabuf_fd,
        EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0,
        EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint)stride,
        EGL_NONE
    };
    EGLImage img = eglCreateImage(dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, img_attrs);
    if(!img || img==EGL_NO_IMAGE){ snprintf(err,errsz,"eglCreateImage dma-buf failed 0x%x", ((EGLint(*)(void))sym0("eglGetError"))?((EGLint(*)(void))sym0("eglGetError"))():0); close(dmabuf_fd); return -1; }

    struct gl_api gl; memset(&gl,0,sizeof(gl));
    if(load_gl(&gl, eglGetProcAddress)!=0 || !gl.glGenRenderbuffers || !gl.glBindRenderbuffer || !gl.glEGLImageTargetRenderbufferStorageOES || !gl.glGenFramebuffers || !gl.glBindFramebuffer || !gl.glFramebufferRenderbuffer){
        snprintf(err,errsz,"missing GL/EGLImage symbols"); close(dmabuf_fd); return -1;
    }
    GLuint rbo=0,fbo=0;
    gl.glGenRenderbuffers(1,&rbo);
    gl.glBindRenderbuffer(GL_RENDERBUFFER,rbo);
    gl.glEGLImageTargetRenderbufferStorageOES(GL_RENDERBUFFER, img);
    gl.glGenFramebuffers(1,&fbo);
    gl.glBindFramebuffer(GL_FRAMEBUFFER,fbo);
    gl.glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rbo);

    draw_triangle_gl(&gl,w,h);

    if(eglDestroyImage) eglDestroyImage(dpy,img);
    EGLBoolean (*eglDestroyContext)(EGLDisplay,EGLContext)=sym0("eglDestroyContext");
    EGLBoolean (*eglDestroySurface)(EGLDisplay,EGLSurface)=sym0("eglDestroySurface");
    EGLBoolean (*eglTerminate)(EGLDisplay)=sym0("eglTerminate");
    if(eglDestroyContext) eglDestroyContext(dpy,ctx);
    if(eglDestroySurface) eglDestroySurface(dpy,surf);
    if(eglTerminate) eglTerminate(dpy);

    resp->width=w; resp->height=h; resp->stride=stride; resp->format=DRM_FORMAT_ARGB8888; resp->size=(uint32_t)size; resp->flags=0;
    return dmabuf_fd; /* caller owns and sends */
}

static void handle_client(int cfd) {
    struct pvr_bridge_msg m;
    if (read_full(cfd, &m, sizeof(m)) != 0) return;
    if (m.magic != PVR_BRIDGE_MAGIC || m.version != PVR_BRIDGE_VERSION) {
        send_msg(cfd, m.cmd, PVR_STATUS_BAD, "bad magic/version", 18); return;
    }
    if (m.payload_len > PVR_BRIDGE_MAX_PAYLOAD) { send_msg(cfd,m.cmd,PVR_STATUS_BAD,"too big",7); return; }
    void *payload = NULL;
    if (m.payload_len) { payload = malloc(m.payload_len); if(!payload) return; if (read_full(cfd,payload,m.payload_len)!=0){free(payload);return;} }
    fprintf(stderr, "[daemon] cmd=%u len=%u\n", m.cmd, m.payload_len);

    if (m.cmd == PVR_CMD_PING) {
        send_msg(cfd, m.cmd, PVR_STATUS_OK, "pong", 4);
    } else if (m.cmd == PVR_CMD_GET_INFO) {
        preload_vendor();
        EGLDisplay (*eglGetDisplay)(NativeDisplayType)=sym0("eglGetDisplay");
        EGLBoolean (*eglInitialize)(EGLDisplay,EGLint*,EGLint*)=sym0("eglInitialize");
        const char* (*eglQueryString)(EGLDisplay,int)=sym0("eglQueryString");
        void* (*eglGetProcAddress)(const char*)=sym0("eglGetProcAddress");
        char buf[2048]; buf[0]=0;
        if (eglGetDisplay && eglInitialize) {
            EGLDisplay dpy=eglGetDisplay(EGL_DEFAULT_DISPLAY);
            EGLint maj=0,min=0; if(dpy!=EGL_NO_DISPLAY && eglInitialize(dpy,&maj,&min)){
                EGLBoolean (*eglChooseConfig)(EGLDisplay,const EGLint*,EGLConfig*,EGLint,EGLint*)=sym0("eglChooseConfig");
                EGLSurface (*eglCreatePbufferSurface)(EGLDisplay,EGLConfig,const EGLint*)=sym0("eglCreatePbufferSurface");
                EGLContext (*eglCreateContext)(EGLDisplay,EGLConfig,EGLContext,const EGLint*)=sym0("eglCreateContext");
                EGLBoolean (*eglMakeCurrent)(EGLDisplay,EGLSurface,EGLSurface,EGLContext)=sym0("eglMakeCurrent");
                EGLint ca[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
                EGLConfig cfg=NULL; EGLint n=0; eglChooseConfig(dpy,ca,&cfg,1,&n);
                EGLint pa[]={EGL_WIDTH,16,EGL_HEIGHT,16,EGL_NONE};
                EGLSurface s=eglCreatePbufferSurface(dpy,cfg,pa);
                EGLint xa[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
                EGLContext ctx=eglCreateContext(dpy,cfg,EGL_NO_CONTEXT,xa);
                eglMakeCurrent(dpy,s,s,ctx);
                const char*(*glGetString)(unsigned int) = eglGetProcAddress? (const char*(*)(unsigned int))eglGetProcAddress("glGetString"):NULL;
                const char *vendor = glGetString?glGetString(GL_VENDOR):"";
                const char *renderer = glGetString?glGetString(GL_RENDERER):"";
                const char *ver = glGetString?glGetString(GL_VERSION):"";
                snprintf(buf,sizeof(buf),"EGL %d.%d\nEGL_VENDOR=%s\nEGL_VERSION=%s\nGL_VENDOR=%s\nGL_RENDERER=%s\nGL_VERSION=%s\n",
                    maj,min, eglQueryString?eglQueryString(dpy,0x3053):"", eglQueryString?eglQueryString(dpy,0x3054):"",
                    vendor?vendor:"", renderer?renderer:"", ver?ver:"");
            } else snprintf(buf,sizeof(buf),"egl init failed\n");
        } else snprintf(buf,sizeof(buf),"egl symbols missing\n");
        send_msg(cfd, m.cmd, PVR_STATUS_OK, buf, (uint32_t)strlen(buf));
    } else if (m.cmd == PVR_CMD_RENDER_TRIANGLE) {
        struct pvr_render_req req = {256,256};
        if (payload && m.payload_len >= sizeof(req)) memcpy(&req,payload,sizeof(req));
        if (req.width==0||req.height==0||req.width>4096||req.height>4096) { send_msg(cfd,m.cmd,PVR_STATUS_BAD,"bad size",8); }
        else {
            char err[256]={0}; uint32_t out_len=0;
            unsigned char *ppm = render_triangle_ppm(req.width, req.height, &out_len, err, sizeof(err));
            if (!ppm) send_msg(cfd,m.cmd,PVR_STATUS_ERR,err,(uint32_t)strlen(err));
            else { send_msg(cfd,m.cmd,PVR_STATUS_OK,ppm,out_len); free(ppm); }
        }
    } else if (m.cmd == PVR_CMD_RENDER_DMABUF) {
        struct pvr_render_req req = {256,256};
        if (payload && m.payload_len >= sizeof(req)) memcpy(&req,payload,sizeof(req));
        if (req.width==0||req.height==0||req.width>4096||req.height>4096) { send_msg(cfd,m.cmd,PVR_STATUS_BAD,"bad size",8); }
        else {
            char err[256]={0}; struct pvr_dmabuf_resp resp;
            int dmabuf_fd = render_to_dmabuf(req.width, req.height, &resp, err, sizeof(err));
            if (dmabuf_fd < 0) send_msg(cfd,m.cmd,PVR_STATUS_ERR,err,(uint32_t)strlen(err));
            else { send_msg_fds(cfd,m.cmd,PVR_STATUS_OK,&resp,sizeof(resp),&dmabuf_fd,1); close(dmabuf_fd); }
        }
    } else {
        send_msg(cfd,m.cmd,PVR_STATUS_BAD,"unknown cmd",11);
    }
    free(payload);
}

int main(int argc, char **argv) {
    const char *sockpath = (argc > 1) ? argv[1] : PVR_BRIDGE_DEFAULT_SOCKET;
    preload_vendor();

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) { perror("socket"); return 1; }
    struct sockaddr_un addr; memset(&addr,0,sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, sockpath, sizeof(addr.sun_path)-1);
    unlink(sockpath);
    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0) { perror("bind"); return 1; }
    chmod(sockpath, 0666);
    if (listen(fd, 8) != 0) { perror("listen"); return 1; }
    fprintf(stderr, "[daemon] listening on %s\n", sockpath);

    for (;;) {
        int cfd = accept(fd, NULL, NULL);
        if (cfd < 0) { if (errno==EINTR) continue; perror("accept"); break; }
        handle_client(cfd);
        close(cfd);
    }
    close(fd);
    unlink(sockpath);
    return 0;
}
