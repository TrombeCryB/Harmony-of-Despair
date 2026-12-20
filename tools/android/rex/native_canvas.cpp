// SPDX-License-Identifier: GPL-2.0-only
// The renderer core is built from hod-port app/render.hpp (see canvas.py).
#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include <GLES2/gl2ext.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <jni.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <vector>
namespace native19 {
#include "port_canvas.inc"
}
#include "scene.hpp"
namespace {
struct Display {
  ANativeWindow* window{};
  EGLDisplay display{EGL_NO_DISPLAY};
  EGLSurface surface{EGL_NO_SURFACE};
  EGLConfig config{};
  EGLSurface idle{};
  EGLContext context{EGL_NO_CONTEXT};
  std::unique_ptr<native19::Canvas> canvas;
  std::unique_ptr<SceneGL> sprites;
  GLuint texture{};
  GLint matrix{};
  int frames{};
  ALooper* looper = nullptr;
  int wake = -1;
  static int ready(int fd, int, void* data) {
    auto* output = static_cast<Display*>(data);
    uint64_t count;
    if (read(fd, &count, sizeof(count)) == sizeof(count) && routed.load()) {
      try {
        if (!output->paint(nullptr) || glGetError() != GL_NO_ERROR) {
          throw std::runtime_error("Cannot present GL scene");
        }
      } catch (...) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glBindSampler(0, 0);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        sceneMode.store(0);
        routed.store(false);
        __android_log_print(ANDROID_LOG_ERROR, "HoDScene",
                            "GL scene failed, using guest compositor");
      }
    }
    return 1;
  }
  ~Display() {
    if (wake >= 0) {
      std::lock_guard guard(sceneLock);
      if (wakeFd == wake) {
        wakeFd = -1;
        routed.store(false);
        sceneMode.store(0);
        ++generation;
        pending.clear();
        pending.serial = 0;
      }
      ALooper_removeFd(looper, wake);
      ::close(wake);
    }

    sprites.reset();
    canvas.reset();
    if (context && eglGetCurrentContext() == context)
      eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (context) eglDestroyContext(display, context);
    if (surface) eglDestroySurface(display, surface);
    if (idle) eglDestroySurface(display, idle);
    if (window) ANativeWindow_release(window);
    // EGL_DEFAULT_DISPLAY is shared with Android's UI renderer.
  }
  bool open(JNIEnv* env, jobject output) {
    window = ANativeWindow_fromSurface(env, output);
    if (!window) return false;
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!display || !eglInitialize(display, nullptr, nullptr)) return false;
    EGLint attrs[] = {EGL_SURFACE_TYPE,
                      EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
                      EGL_RENDERABLE_TYPE,
                      EGL_OPENGL_ES3_BIT,
                      EGL_RED_SIZE,
                      8,
                      EGL_GREEN_SIZE,
                      8,
                      EGL_BLUE_SIZE,
                      8,
                      EGL_ALPHA_SIZE,
                      8,
                      EGL_NONE};
    EGLint cfgs = 0;

    if (!eglChooseConfig(display, attrs, &config, 1, &cfgs) || !cfgs)
      return false;
    const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
    if (!context) return false;
    const EGLint size[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    idle = eglCreatePbufferSurface(display, config, size);
    if (!idle) return false;
    surface = eglCreateWindowSurface(display, config, window, nullptr);
    if (!surface || !eglMakeCurrent(display, surface, surface, context))
      return false;
    eglSwapInterval(display, 0);
    looper = ALooper_forThread();
    if (looper) {
      wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
      if (wake >= 0 && ALooper_addFd(looper, wake, ALOOPER_POLL_CALLBACK,
                                     ALOOPER_EVENT_INPUT, ready, this) == 1) {
        std::lock_guard guard(sceneLock);
        wakeFd = wake;
      } else if (wake >= 0) {
        ::close(wake);
        wake = -1;
      }
    }
    GLint limit = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    __android_log_print(4, "HoDCanvas", "GLES renderer=%s maxTexture=%d",
                        glGetString(GL_RENDERER), limit);
    // Maps may exceed 4096 texels. Devices below this limit can still
    // use the Vulkan compositor without receiving partial GLES scenes.
    if (limit < 8192) return false;
    sprites = std::make_unique<SceneGL>();
    canvas = std::make_unique<native19::Canvas>();
    matrix = glGetUniformLocation(canvas->program, "transform");
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, texture);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S,
                    GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T,
                    GL_CLAMP_TO_EDGE);
    glDisable(GL_BLEND);
    return texture && matrix >= 0 && glGetError() == GL_NO_ERROR;
  }
  bool change(JNIEnv* env, jobject output) {
    if (surface) {
      if (!eglMakeCurrent(display, idle, idle, context)) return false;
      eglDestroySurface(display, surface);
      surface = EGL_NO_SURFACE;
    }
    if (window) ANativeWindow_release(window);
    window = nullptr;
    if (!output) return true;
    window = ANativeWindow_fromSurface(env, output);
    if (!window) return false;
    surface = eglCreateWindowSurface(display, config, window, nullptr);
    if (!surface) return false;
    if (!eglMakeCurrent(display, surface, surface, context)) {
      eglDestroySurface(display, surface);
      surface = EGL_NO_SURFACE;
      return false;
    }
    eglSwapInterval(display, 0);
    __android_log_print(ANDROID_LOG_INFO, "HoDCanvas",
                        "rebound output after %d frames", frames);
    return true;
  }
  // A producer may deliver a frame between destruction of the native
  // window and surfaceDestroyed. Keep the pbuffer and current GL context.
  bool lostWindow(EGLint error) {
    __android_log_print(5, "HoDCanvas", "EGL window error 0x%x", error);
    if (error != EGL_BAD_SURFACE && error != EGL_BAD_NATIVE_WINDOW &&
        error != EGL_BAD_CURRENT_SURFACE) return false;
    if (!eglMakeCurrent(display, idle, idle, context)) return false;
    if (surface) eglDestroySurface(display, surface);
    surface = EGL_NO_SURFACE;
    retries = 0;
    return true;
  }
  int retries = 0;
  bool paint(const float* transform) {
    if (!surface && window && retries < 3) {
      ++retries;
      surface = eglCreateWindowSurface(display, config, window, nullptr);
      if (surface && !eglMakeCurrent(display, surface, surface, context)) {
        eglDestroySurface(display, surface);
        surface = EGL_NO_SURFACE;
      }
      if (surface) eglSwapInterval(display, 0);
    }
    if (!surface) return true;
    EGLint w = 0, h = 0;
    if (!eglQuerySurface(display, surface, EGL_WIDTH, &w) ||
        !eglQuerySurface(display, surface, EGL_HEIGHT, &h))
      return lostWindow(eglGetError());
    if (w < 2 || h < 2) return true;
    int sw = std::min(w, h * 16 / 9), sh = sw * 9 / 16;
    if (!transform) {
      if (!sprites->paint(w, h, sw, sh)) return true;
    } else {
      if (routed.load()) return true;
      glUseProgram(canvas->program);
      glBindVertexArray(canvas->vao);
      glBindBuffer(GL_ARRAY_BUFFER, canvas->buffer);
      glActiveTexture(GL_TEXTURE0);
      glDisable(GL_BLEND);
      glDisable(GL_SCISSOR_TEST);
      glUniformMatrix4fv(matrix, 1, GL_FALSE, transform);
      glClear(GL_COLOR_BUFFER_BIT);
      canvas->viewport((w - sw) / 2, (h - sh) / 2, sw, sh, 1920, 1080);
      canvas->full({texture, 1920, 1080}, 0, 0, 1920, 1080);
      canvas->flush();
    }
    if (!eglSwapBuffers(display, surface)) return lostWindow(eglGetError());
    if (++frames == 1 || frames == 600)
      __android_log_print(ANDROID_LOG_INFO, "HoDCanvas",
                          "GLES3 native19 frame=%d target=%dx%d viewport=%dx%d",
                          frames, w, h, sw, sh);
    return true;
  }
};
thread_local std::unique_ptr<Display> current;
}  // namespace
extern "C" JNIEXPORT jint JNICALL Java_net_dojutsu_harmony_NativeCanvas_open(
    JNIEnv* env, jclass, jobject output) {
  try {
    auto d = std::make_unique<Display>();
    if (!d->open(env, output)) return 0;
    current = std::move(d);
    return (jint)current->texture;
  } catch (const std::exception& ex) {
    __android_log_print(ANDROID_LOG_ERROR, "HoDCanvas", "%s", ex.what());
    return 0;
  }
}
extern "C" JNIEXPORT jboolean JNICALL
Java_net_dojutsu_harmony_NativeCanvas_present(JNIEnv* env, jclass,
                                              jfloatArray transform) {
  float m[16];
  env->GetFloatArrayRegion(transform, 0, 16, m);
  return current && current->paint(m);
}
extern "C" JNIEXPORT void JNICALL
Java_net_dojutsu_harmony_NativeCanvas_close(JNIEnv*, jclass) {
  current.reset();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_net_dojutsu_harmony_NativeCanvas_changeWindow(JNIEnv* env, jclass,
                                                   jobject output) {
  return current && current->change(env, output);
}

extern "C" JNIEXPORT void JNICALL
Java_net_dojutsu_harmony_NativeCanvas_trimCache(JNIEnv*, jclass) {
  if (!current || !current->sprites) return;
  trimRequested.store(true);
  current->sprites->trim();
}
