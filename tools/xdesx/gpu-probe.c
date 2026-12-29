// Short-lived GLES process. Only a complete, validated record permits fast paths.
#include <android/hardware_buffer.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>
#define REQUIRE(x) do { if (!(x)) {fprintf(stderr,"failed at %d\n",__LINE__);return 1;} } while(0)
enum { W=127,H=67,N=W*H };
static EGLDisplay d;
static PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC native;
static PFNEGLCREATEIMAGEKHRPROC image;
static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC target;
static PFNEGLCREATESYNCKHRPROC make;
static PFNEGLDESTROYSYNCKHRPROC drop;
static PFNEGLDUPNATIVEFENCEFDANDROIDPROC duplicate;
#define LOAD(f,name) f=(__typeof__(f))eglGetProcAddress(#name)
static uint32_t expected[N],actual[N],pixels[N];
typedef struct { AHardwareBuffer *ahb; uint32_t stride; GLuint fb; } Buffer;
static int allocate(Buffer *b,int format,int cpu){
    AHardwareBuffer_Desc desc={.width=W,.height=H,.format=format,.layers=1,
      .usage=AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT|AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE};
    if(cpu)desc.usage|=AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY|AHARDWAREBUFFER_USAGE_CPU_READ_RARELY;
    REQUIRE(!AHardwareBuffer_allocate(&desc,&b->ahb));
    AHardwareBuffer_describe(b->ahb,&desc);
    b->stride=desc.stride;
    REQUIRE(b->stride>=W);
    EGLint attr[]={EGL_IMAGE_PRESERVED_KHR,EGL_TRUE,EGL_NONE};
    EGLImageKHR im=image(d,EGL_NO_CONTEXT,EGL_NATIVE_BUFFER_ANDROID,native(b->ahb),attr);
    REQUIRE(im!=EGL_NO_IMAGE_KHR);
    GLuint t;
    glGenTextures(1,&t);glBindTexture(GL_TEXTURE_2D,t);
    target(GL_TEXTURE_2D,im);
    glGenFramebuffers(1,&b->fb);glBindFramebuffer(GL_FRAMEBUFFER,b->fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,t,0);
    REQUIRE(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE && !glGetError());
    return 0;
}
static int memory(Buffer *b,int write){
    uint32_t *ptr=NULL;
    REQUIRE(!AHardwareBuffer_lock(b->ahb,write?AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY:
      AHARDWAREBUFFER_USAGE_CPU_READ_RARELY,-1,NULL,(void**)&ptr) && ptr);
    int bad=0;
    for(int y=0;y<H;y++){
        if(write)memcpy(ptr+y*b->stride,pixels+y*W,W*4);
        else bad|=memcmp(ptr+y*b->stride,expected+y*W,W*4)!=0;
    }
    REQUIRE(!AHardwareBuffer_unlock(b->ahb,NULL));
    REQUIRE(!bad);
    return 0;
}
static int correct(Buffer *b,const uint32_t *answer){
    glBindFramebuffer(GL_FRAMEBUFFER,b->fb);
    glReadPixels(0,0,W,H,GL_RGBA,GL_UNSIGNED_BYTE,actual);
    return !glGetError() && !memcmp(answer,actual,sizeof(actual));
}
static int exported(void){
    EGLint attr[]={EGL_SYNC_NATIVE_FENCE_FD_ANDROID,EGL_NO_NATIVE_FENCE_FD_ANDROID,EGL_NONE};
    EGLSyncKHR sync=make(d,EGL_SYNC_NATIVE_FENCE_ANDROID,attr);
    if(!sync)return 0;
    glFlush();
    int fd=duplicate(d,sync);
    drop(d,sync);
    if(fd<0)return 0;
    struct pollfd p={.fd=fd,.events=POLLIN};
    int ok=poll(&p,1,350)==1 && p.revents==POLLIN;
    close(fd);
    return ok;
}
int main(void){
    d=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    REQUIRE(eglInitialize(d,NULL,NULL) && eglBindAPI(EGL_OPENGL_ES_API));
    const EGLint attr[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
    EGLContext ctx=eglCreateContext(d,EGL_NO_CONFIG_KHR,EGL_NO_CONTEXT,attr);
    if(!ctx){
        EGLConfig config;EGLint count;
        EGLint q[]={EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT_KHR,EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_NONE};
        REQUIRE(eglChooseConfig(d,q,&config,1,&count)&&count==1);
        ctx=eglCreateContext(d,config,EGL_NO_CONTEXT,attr);
    }
    REQUIRE(ctx && eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,ctx));
    const char *s=(const char*)glGetString(GL_RENDERER),*v=(const char*)glGetString(GL_VERSION);
    GLint major=0; glGetIntegerv(GL_MAJOR_VERSION,&major);
    REQUIRE(s && *s && v && *v && major>=3);
    LOAD(native,eglGetNativeClientBufferANDROID);LOAD(image,eglCreateImageKHR);
    LOAD(target,glEGLImageTargetTexture2DOES);LOAD(make,eglCreateSyncKHR);
    LOAD(drop,eglDestroySyncKHR);LOAD(duplicate,eglDupNativeFenceFDANDROID);
    REQUIRE(native && image && target);
    Buffer src={0},dst={0},root={0};
    REQUIRE(!allocate(&src,1,1) && !allocate(&dst,1,1) && !allocate(&root,5,0));
    int fence=make && drop && duplicate;
    glDisable(GL_DITHER);
    for(unsigned r=1;r<=12;r++){
        for(unsigned i=0;i<N;i++)pixels[i]=i*0x01000193u ^ r*0x9e3779b9u;
        REQUIRE(!memory(&src,1));
        REQUIRE(correct(&src,pixels));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,dst.fb);
        int x=r==1?0:r,y=r==1?0:3,w=r==1?W:W-25,h=r==1?H:H-9;
        glBlitFramebuffer(0,0,w,h,x,y,x+w,y+h,GL_COLOR_BUFFER_BIT,GL_NEAREST);
        for(int j=0;j<h;j++)memcpy(expected+(j+y)*W+x,pixels+j*W,w*4);
        // K orders GPU reads of a recently written pixmap without a CPU readback.
        if(fence){
            GLsync f=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
            if(f){
                glFlush();glWaitSync(f,0,GL_TIMEOUT_IGNORED);glDeleteSync(f);
                if(glGetError())fence=0;
            }else fence=0;
        }
        if(!fence)glFinish();
        glBindFramebuffer(GL_READ_FRAMEBUFFER,dst.fb);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,root.fb);
        glBlitFramebuffer(0,0,W,H,0,0,W,H,GL_COLOR_BUFFER_BIT,GL_NEAREST);
        REQUIRE(!glGetError());
        if(fence && !exported())fence=0;
        if(!fence)glFinish();
        REQUIRE(!memory(&dst,0) && correct(&root,expected));
    }
    printf("V1 %d\n%s\n%s\n",fence?3:1,s,v);
    return 0;
}
