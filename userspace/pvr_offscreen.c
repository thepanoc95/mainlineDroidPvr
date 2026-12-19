
/*
 * pvr_offscreen.c - render offscreen via proprietary PVR EGL/GLES (no SF).
 * No EGL/GLES headers required; uses dlopen/dlsym.
 * SPDX-License-Identifier: MIT
 */
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned int EGLBoolean; typedef unsigned int EGLenum; typedef int32_t EGLint;
typedef void *EGLDisplay; typedef void *EGLConfig; typedef void *EGLSurface; typedef void *EGLContext; typedef void *NativeDisplayType;
typedef unsigned int GLenum; typedef unsigned int GLuint; typedef int GLint; typedef int GLsizei; typedef float GLfloat; typedef unsigned char GLubyte; typedef unsigned int GLbitfield; typedef void GLvoid;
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

static void *sym(const char *name){ void *p=dlsym(RTLD_DEFAULT,name); return p; }
static void preload(void){
    /* Prefer system loader (handles vendor namespaces correctly on Android). */
    const char *libs[] = {
        "/system/lib64/libEGL.so",
        "/system/lib64/libGLESv1_CM.so",
        "/system/lib64/libGLESv2.so",
        "/system/lib64/libGLESv3.so",
        /* vendor libs may fail to dlopen due to linker namespace; best-effort */
        "/vendor/lib64/libmtk_sync.so","/vendor/lib64/libPVRMtkutils.so",
        "/vendor/lib64/libsrv_um.so","/vendor/lib64/libusc.so","/vendor/lib64/libglslcompiler.so",
        "/vendor/lib64/libufwriter.so","/vendor/lib64/libIMGegl.so",
        "/vendor/lib64/egl/mt6855/libEGL_mtk.so","/vendor/lib64/egl/mt6855/libGLESv2_mtk.so",NULL};
    for(int i=0;libs[i];i++) dlopen(libs[i],RTLD_NOW|RTLD_GLOBAL);
}

static const char *vs_src =
    "attribute vec2 aPos;\nattribute vec3 aColor;\nvarying vec3 vColor;\n"
    "void main(){ vColor=aColor; gl_Position=vec4(aPos,0.0,1.0); }\n";
static const char *fs_src =
    "precision mediump float;\nvarying vec3 vColor;\nvoid main(){ gl_FragColor=vec4(vColor,1.0); }\n";

static int write_ppm(const char *path,int w,int h,const unsigned char *rgba){
    FILE *f=fopen(path,"wb"); if(!f){perror(path);return -1;}
    fprintf(f,"P6\n%d %d\n255\n",w,h);
    for(int y=h-1;y>=0;y--) for(int x=0;x<w;x++){ const unsigned char*p=rgba+(y*w+x)*4; fputc(p[0],f);fputc(p[1],f);fputc(p[2],f);} 
    fclose(f); return 0;
}

int main(int argc,char**argv){
    const char *out = argc>1?argv[1]:"/data/data/com.termux/files/home/mainlineDroidPvr/triangle.ppm";
    int w=256,h=256; preload();

    EGLDisplay (*eglGetDisplay)(NativeDisplayType)=sym("eglGetDisplay");
    EGLBoolean (*eglInitialize)(EGLDisplay,EGLint*,EGLint*)=sym("eglInitialize");
    EGLBoolean (*eglChooseConfig)(EGLDisplay,const EGLint*,EGLConfig*,EGLint,EGLint*)=sym("eglChooseConfig");
    EGLSurface (*eglCreatePbufferSurface)(EGLDisplay,EGLConfig,const EGLint*)=sym("eglCreatePbufferSurface");
    EGLContext (*eglCreateContext)(EGLDisplay,EGLConfig,EGLContext,const EGLint*)=sym("eglCreateContext");
    EGLBoolean (*eglMakeCurrent)(EGLDisplay,EGLSurface,EGLSurface,EGLContext)=sym("eglMakeCurrent");
    EGLBoolean (*eglDestroyContext)(EGLDisplay,EGLContext)=sym("eglDestroyContext");
    EGLBoolean (*eglDestroySurface)(EGLDisplay,EGLSurface)=sym("eglDestroySurface");
    EGLBoolean (*eglTerminate)(EGLDisplay)=sym("eglTerminate");
    EGLint (*eglGetError)(void)=sym("eglGetError");
    void* (*eglGetProcAddress)(const char*)=sym("eglGetProcAddress");
    if(!eglGetDisplay||!eglInitialize){ fprintf(stderr,"missing EGL symbols\n"); return 1; }

    EGLDisplay dpy=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if(dpy==EGL_NO_DISPLAY){ fprintf(stderr,"no display\n"); return 1; }
    EGLint maj=0,min=0; if(!eglInitialize(dpy,&maj,&min)){ fprintf(stderr,"eglInitialize 0x%x\n",eglGetError?eglGetError():0); return 1; }
    printf("EGL %d.%d\n",maj,min);

    EGLint cfg_attribs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
    EGLConfig cfg=NULL; EGLint n=0; eglChooseConfig(dpy,cfg_attribs,&cfg,1,&n);
    if(n<1){ fprintf(stderr,"no config\n"); return 1; }
    EGLint pbuf[]={EGL_WIDTH,w,EGL_HEIGHT,h,EGL_NONE};
    EGLSurface surf=eglCreatePbufferSurface(dpy,cfg,pbuf);
    EGLint ctxa[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
    EGLContext ctx=eglCreateContext(dpy,cfg,EGL_NO_CONTEXT,ctxa);
    if(surf==EGL_NO_SURFACE||ctx==EGL_NO_CONTEXT){ fprintf(stderr,"surface/context fail 0x%x\n",eglGetError?eglGetError():0); return 1; }
    eglMakeCurrent(dpy,surf,surf,ctx);

    /* resolve GL */
    #define GLPFN(ret,name,args) ret (*name) args = (ret(*)args)(eglGetProcAddress?eglGetProcAddress(#name):sym(#name))
    GLPFN(const GLubyte*,glGetString,(GLenum));
    GLPFN(GLuint,glCreateShader,(GLenum));
    GLPFN(void,glShaderSource,(GLuint,GLsizei,const char*const*,const GLint*));
    GLPFN(void,glCompileShader,(GLuint));
    GLPFN(void,glGetShaderiv,(GLuint,GLenum,GLint*));
    GLPFN(void,glGetShaderInfoLog,(GLuint,GLsizei,GLsizei*,char*));
    GLPFN(GLuint,glCreateProgram,(void));
    GLPFN(void,glAttachShader,(GLuint,GLuint));
    GLPFN(void,glBindAttribLocation,(GLuint,GLuint,const char*));
    GLPFN(void,glLinkProgram,(GLuint));
    GLPFN(void,glUseProgram,(GLuint));
    GLPFN(void,glGetProgramiv,(GLuint,GLenum,GLint*));
    GLPFN(void,glGetProgramInfoLog,(GLuint,GLsizei,GLsizei*,char*));
    GLPFN(void,glVertexAttribPointer,(GLuint,GLint,GLenum,unsigned char,GLsizei,const void*));
    GLPFN(void,glEnableVertexAttribArray,(GLuint));
    GLPFN(void,glViewport,(GLint,GLint,GLsizei,GLsizei));
    GLPFN(void,glClearColor,(float,float,float,float));
    GLPFN(void,glClear,(GLbitfield));
    GLPFN(void,glDrawArrays,(GLenum,GLint,GLsizei));
    GLPFN(void,glFinish,(void));
    GLPFN(void,glReadPixels,(GLint,GLint,GLsizei,GLsizei,GLenum,GLenum,GLvoid*));

    printf("GL_RENDERER: %s\n", glGetString? (const char*)glGetString(GL_RENDERER):"(null)");
    printf("GL_VERSION:  %s\n", glGetString? (const char*)glGetString(GL_VERSION):"(null)");

    GLuint vs=glCreateShader(GL_VERTEX_SHADER); glShaderSource(vs,1,&vs_src,NULL); glCompileShader(vs);
    GLuint fs=glCreateShader(GL_FRAGMENT_SHADER); glShaderSource(fs,1,&fs_src,NULL); glCompileShader(fs);
    GLint ok=0; glGetShaderiv(vs,GL_COMPILE_STATUS,&ok); if(!ok){char log[512]; glGetShaderInfoLog(vs,sizeof(log),NULL,log); fprintf(stderr,"vs: %s\n",log);} 
    glGetShaderiv(fs,GL_COMPILE_STATUS,&ok); if(!ok){char log[512]; glGetShaderInfoLog(fs,sizeof(log),NULL,log); fprintf(stderr,"fs: %s\n",log);} 
    GLuint prog=glCreateProgram(); glAttachShader(prog,vs); glAttachShader(prog,fs);
    glBindAttribLocation(prog,0,"aPos"); glBindAttribLocation(prog,1,"aColor"); glLinkProgram(prog);
    glGetProgramiv(prog,GL_LINK_STATUS,&ok); if(!ok){char log[512]; glGetProgramInfoLog(prog,sizeof(log),NULL,log); fprintf(stderr,"link: %s\n",log);} 
    glUseProgram(prog);

    static const GLfloat verts[] = { 0.0f,0.8f, 1,0,0,  -0.8f,-0.8f, 0,1,0,  0.8f,-0.8f, 0,0,1 };
    glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,5*sizeof(float),verts); glEnableVertexAttribArray(0);
    glVertexAttribPointer(1,3,GL_FLOAT,GL_FALSE,5*sizeof(float),verts+2); glEnableVertexAttribArray(1);
    glViewport(0,0,w,h); glClearColor(0.05f,0.05f,0.08f,1.0f); glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES,0,3); glFinish();

    unsigned char *pixels=(unsigned char*)malloc((size_t)w*h*4);
    glReadPixels(0,0,w,h,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    if(write_ppm(out,w,h,pixels)==0) printf("Wrote %s (%dx%d)\n",out,w,h);
    free(pixels);

    eglDestroyContext(dpy,ctx); eglDestroySurface(dpy,surf); eglTerminate(dpy);
    return 0;
}
