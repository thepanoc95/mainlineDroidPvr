
/*
 * pvr_info.c - probe the proprietary PowerVR stack without SurfaceFlinger.
 *
 * Runs on the device. Uses dlopen() + dlsym only (no EGL/GLES headers needed).
 * It does NOT create an Android window.
 *
 * SPDX-License-Identifier: MIT
 */
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned int EGLBoolean;
typedef unsigned int EGLenum;
typedef int32_t EGLint;
typedef void *EGLDisplay;
typedef void *EGLConfig;
typedef void *EGLSurface;
typedef void *EGLContext;
typedef void *NativeDisplayType;
#define EGL_FALSE 0
#define EGL_TRUE 1
#define EGL_DEFAULT_DISPLAY ((NativeDisplayType)0)
#define EGL_NO_DISPLAY ((EGLDisplay)0)
#define EGL_NO_CONTEXT ((EGLContext)0)
#define EGL_NO_SURFACE ((EGLSurface)0)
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
#define EGL_VENDOR 0x3053
#define EGL_VERSION 0x3054
#define EGL_CLIENT_APIS 0x308D
#define EGL_EXTENSIONS 0x3055
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD

typedef unsigned int GLenum;
#define GL_VENDOR 0x1F00
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C
#define GL_EXTENSIONS 0x1F03

static void print_str(const char *label, const char *s) {
    printf("%-28s: %s\n", label, s ? s : "(null)");
}

static void *sym(void *lib, const char *name) {
    void *p = dlsym(lib, name);
    if (!p) p = dlsym(RTLD_DEFAULT, name);
    return p;
}

int main(void) {
    printf("=== PowerVR BXM userspace probe (no SurfaceFlinger) ===\n");

    const char *libs[] = {
        "/vendor/lib64/libmtk_sync.so",
        "/vendor/lib64/libPVRMtkutils.so",
        "/vendor/lib64/libsrv_um.so",
        "/vendor/lib64/libusc.so",
        "/vendor/lib64/libglslcompiler.so",
        "/vendor/lib64/libufwriter.so",
        "/vendor/lib64/libIMGegl.so",
        "/vendor/lib64/egl/mt6855/libEGL_mtk.so",
        "/vendor/lib64/egl/mt6855/libGLESv1_CM_mtk.so",
        "/vendor/lib64/egl/mt6855/libGLESv2_mtk.so",
        NULL
    };
    for (int i = 0; libs[i]; i++) {
        void *h = dlopen(libs[i], RTLD_NOW | RTLD_GLOBAL);
        printf("dlopen %-52s %s\n", libs[i], h ? "OK" : (dlerror() ? dlerror() : "fail"));
    }

    EGLDisplay (*eglGetDisplay)(NativeDisplayType) = sym(RTLD_DEFAULT, "eglGetDisplay");
    EGLBoolean (*eglInitialize)(EGLDisplay, EGLint*, EGLint*) = sym(RTLD_DEFAULT, "eglInitialize");
    const char* (*eglQueryString)(EGLDisplay, EGLint) = sym(RTLD_DEFAULT, "eglQueryString");
    EGLBoolean (*eglChooseConfig)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*) = sym(RTLD_DEFAULT, "eglChooseConfig");
    EGLSurface (*eglCreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint*) = sym(RTLD_DEFAULT, "eglCreatePbufferSurface");
    EGLContext (*eglCreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint*) = sym(RTLD_DEFAULT, "eglCreateContext");
    EGLBoolean (*eglMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext) = sym(RTLD_DEFAULT, "eglMakeCurrent");
    EGLint (*eglGetError)(void) = sym(RTLD_DEFAULT, "eglGetError");
    void* (*eglGetProcAddress)(const char*) = sym(RTLD_DEFAULT, "eglGetProcAddress");

    if (!eglGetDisplay || !eglInitialize) {
        printf("Missing EGL symbols. eglGetDisplay=%p eglInitialize=%p\n", eglGetDisplay, eglInitialize);
        return 1;
    }

    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    printf("eglGetDisplay(EGL_DEFAULT_DISPLAY) = %p\n", (void*)dpy);
    if (dpy == EGL_NO_DISPLAY) {
        /* try surfaceless */
        typedef EGLDisplay (*pfnGetPlatformDisplay)(EGLenum, void*, const EGLint*);
        pfnGetPlatformDisplay getPlat = (pfnGetPlatformDisplay)(eglGetProcAddress ? eglGetProcAddress("eglGetPlatformDisplayEXT") : NULL);
        if (!getPlat && eglGetProcAddress) getPlat = (pfnGetPlatformDisplay)eglGetProcAddress("eglGetPlatformDisplay");
        if (getPlat) {
            dpy = getPlat(EGL_PLATFORM_SURFACELESS_MESA, (void*)EGL_DEFAULT_DISPLAY, NULL);
            printf("eglGetPlatformDisplay(surfaceless) = %p\n", (void*)dpy);
        }
    }
    if (dpy == EGL_NO_DISPLAY) { printf("No EGL display\n"); return 1; }

    EGLint major=0, minor=0;
    if (!eglInitialize(dpy, &major, &minor)) {
        printf("eglInitialize failed: 0x%x\n", eglGetError ? eglGetError() : 0);
        return 1;
    }
    printf("EGL version: %d.%d\n", major, minor);
    if (eglQueryString) {
        print_str("EGL_VENDOR", eglQueryString(dpy, EGL_VENDOR));
        print_str("EGL_VERSION", eglQueryString(dpy, EGL_VERSION));
        print_str("EGL_CLIENT_APIS", eglQueryString(dpy, EGL_CLIENT_APIS));
        const char *ext = eglQueryString(dpy, EGL_EXTENSIONS);
        printf("%-28s: %.200s%s\n", "EGL_EXTENSIONS", ext?ext:"(null)", (ext && strlen(ext)>200)?"...":"");
    }

    /* pbuffer + GLES2 context */
    EGLint cfg_attribs[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLConfig cfg = NULL; EGLint n = 0;
    if (!eglChooseConfig(dpy, cfg_attribs, &cfg, 1, &n) || n < 1) {
        printf("eglChooseConfig failed: 0x%x\n", eglGetError ? eglGetError() : 0);
        return 1;
    }
    EGLint pbuf[] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE };
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pbuf);
    if (surf == EGL_NO_SURFACE) { printf("eglCreatePbufferSurface failed: 0x%x\n", eglGetError?eglGetError():0); return 1; }
    EGLint ctxa[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxa);
    if (ctx == EGL_NO_CONTEXT) { printf("eglCreateContext failed: 0x%x\n", eglGetError?eglGetError():0); return 1; }
    if (!eglMakeCurrent(dpy, surf, surf, ctx)) { printf("eglMakeCurrent failed: 0x%x\n", eglGetError?eglGetError():0); return 1; }
    printf("Pbuffer context current (64x64)\n");

    const char* (*glGetString)(GLenum) = NULL;
    if (eglGetProcAddress) glGetString = (const char*(*)(GLenum))eglGetProcAddress("glGetString");
    if (!glGetString) glGetString = sym(RTLD_DEFAULT, "glGetString");
    if (glGetString) {
        print_str("GL_VENDOR", glGetString(GL_VENDOR));
        print_str("GL_RENDERER", glGetString(GL_RENDERER));
        print_str("GL_VERSION", glGetString(GL_VERSION));
        print_str("GL_SL_VERSION", glGetString(GL_SHADING_LANGUAGE_VERSION));
        const char *gext = glGetString(GL_EXTENSIONS);
        printf("%-28s: %.200s%s\n", "GL_EXTENSIONS", gext?gext:"(null)", (gext && strlen(gext)>200)?"...":"");
    } else {
        printf("glGetString not found\n");
    }
    return 0;
}
