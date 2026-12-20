// SPDX-License-Identifier: GPL-2.0-only
// The renderer core is built from hod-port app/render.hpp (see canvas.py).
#include <jni.h>
#include <android/native_window_jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <algorithm>
#include <memory>
#include <vector>
#include <stdexcept>
#include <cstdint>
#include <chrono>
namespace native19 {
#include "port_canvas.inc"
}
namespace {
struct Display {
  ANativeWindow* window{};
  EGLDisplay display{EGL_NO_DISPLAY};
  EGLSurface surface{EGL_NO_SURFACE};
  EGLContext context{EGL_NO_CONTEXT};
  std::unique_ptr<native19::Canvas> canvas;
  GLuint texture{};
  GLint matrix{};
  int frames{};
  ~Display() {
    canvas.reset();
    if (context && eglGetCurrentContext()==context)
      eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    if (context) eglDestroyContext(display,context);
    if (surface) eglDestroySurface(display,surface);
    if (window) ANativeWindow_release(window);
    // EGL_DEFAULT_DISPLAY is shared with Android's UI renderer.
  }
  bool open(JNIEnv* env, jobject output) {
    window=ANativeWindow_fromSurface(env,output);
    if (!window) return false;
    display=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!display || !eglInitialize(display,nullptr,nullptr)) return false;
    EGLint attrs[]={EGL_SURFACE_TYPE,EGL_WINDOW_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT,
                    EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
    EGLint cfgs=0;
    EGLConfig config{};
    if(!eglChooseConfig(display,attrs,&config,1,&cfgs)||!cfgs) return false;
    const EGLint version[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
    context=eglCreateContext(display,config,EGL_NO_CONTEXT,version);
    if(!context) return false;
    surface=eglCreateWindowSurface(display,config,window,nullptr);
    if (!surface||!eglMakeCurrent(display,surface,surface,context)) return false;
    eglSwapInterval(display,0);
    canvas=std::make_unique<native19::Canvas>();
    matrix=glGetUniformLocation(canvas->program,"transform");
    glGenTextures(1,&texture);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES,texture);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glDisable(GL_BLEND);
    return texture && matrix>=0 && glGetError()==GL_NO_ERROR;
  }
  bool paint(const float* transform) {
    EGLint w=0,h=0;
    if(!eglQuerySurface(display,surface,EGL_WIDTH,&w)||
       !eglQuerySurface(display,surface,EGL_HEIGHT,&h)||w<=0||h<=0)return false;
    int sw=std::min(w,h*16/9),sh=sw*9/16;
    glUniformMatrix4fv(matrix,1,GL_FALSE,transform);
    glClear(GL_COLOR_BUFFER_BIT);
    canvas->viewport((w-sw)/2,(h-sh)/2,sw,sh,1920,1080);
    canvas->full({texture,1920,1080},0,0,1920,1080);
    canvas->flush();
    if (!eglSwapBuffers(display,surface)) return false;
    if (++frames==1 || frames==600)
      __android_log_print(ANDROID_LOG_INFO,"HoDCanvas","GLES3 native19 frame=%d target=%dx%d viewport=%dx%d",frames,w,h,sw,sh);
    return true;
  }
};
thread_local std::unique_ptr<Display> current;
}
extern "C" JNIEXPORT jint JNICALL
Java_net_dojutsu_harmony_NativeCanvas_open(JNIEnv* env,jclass,jobject output) {
  try {
    auto d=std::make_unique<Display>();
    if(!d->open(env,output)) return 0;
    current=std::move(d);
    return (jint)current->texture;
  } catch(const std::exception& ex) {
    __android_log_print(ANDROID_LOG_ERROR,"HoDCanvas","%s",ex.what());return 0;
  }
}
extern "C" JNIEXPORT jboolean JNICALL
Java_net_dojutsu_harmony_NativeCanvas_present(JNIEnv* env,jclass,jfloatArray transform) {
  float m[16];
  env->GetFloatArrayRegion(transform,0,16,m);
  return current && current->paint(m);
}
extern "C" JNIEXPORT void JNICALL
Java_net_dojutsu_harmony_NativeCanvas_close(JNIEnv*,jclass){current.reset();}
