#pragma once

#include <windows.h>
#include <GL/gl.h>
#include <cstddef>
#include <cstdint>
#include <string_view>

// Windows opengl32 exports GL 1.1. Extension dispatch belongs to the current WGL context.
namespace vcam::gl {

inline constexpr GLenum framebuffer = 0x8D40, readFramebuffer = 0x8CA8, drawFramebuffer = 0x8CA9;
inline constexpr GLenum readBinding = 0x8CAA, drawBinding = 0x8CA6, complete = 0x8CD5;
inline constexpr GLenum renderbuffer = 0x8D41, renderbufferBinding = 0x8CA7;
inline constexpr GLenum color0 = 0x8CE0, depthStencil = 0x821A, rgba8 = 0x8058, depth24Stencil8 = 0x88F0;
inline constexpr GLenum packBuffer = 0x88EB, packBinding = 0x88ED, streamRead = 0x88E1;
inline constexpr GLenum readOnly = 0x88B8, bgra = 0x80E1, framebufferSrgb = 0x8DB9, samples = 0x80A9;
inline constexpr GLenum bufferSize = 0x8764;

template<class T> T proc(const char* name) {
  const auto addr = reinterpret_cast<intptr_t>(wglGetProcAddress(name));
  if (addr >= -1 && addr <= 3) {
    return nullptr;
  }
  return reinterpret_cast<T>(addr);
}

inline GLint integer(GLenum name) {
  GLint value = 0;
  glGetIntegerv(name, &value);
  return value;
}

struct Api {
  using Gen = void (APIENTRY*)(GLsizei, GLuint*);
  using Del = void (APIENTRY*)(GLsizei, const GLuint*);
  using Bind = void (APIENTRY*)(GLenum, GLuint);
  Gen genFbo = proc<Gen>("glGenFramebuffers");
  Del deleteFbo = proc<Del>("glDeleteFramebuffers");
  Bind bindFbo = proc<Bind>("glBindFramebuffer");
  Gen genRb = proc<Gen>("glGenRenderbuffers");
  Del deleteRb = proc<Del>("glDeleteRenderbuffers");
  Bind bindRb = proc<Bind>("glBindRenderbuffer");
  Gen genBuffers = proc<Gen>("glGenBuffers");
  Del deleteBuffers = proc<Del>("glDeleteBuffers");
  Bind bindBuffer = proc<Bind>("glBindBuffer");

  void (APIENTRY* storage)(GLenum, GLenum, GLsizei, GLsizei) = proc<decltype(storage)>("glRenderbufferStorage");
  void (APIENTRY* attach)(GLenum, GLenum, GLenum, GLuint) = proc<decltype(attach)>("glFramebufferRenderbuffer");
  GLenum (APIENTRY* status)(GLenum) = proc<decltype(status)>("glCheckFramebufferStatus");
  void (APIENTRY* blit)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)
      = proc<decltype(blit)>("glBlitFramebuffer");
  void (APIENTRY* data)(GLenum, ptrdiff_t, const void*, GLenum) = proc<decltype(data)>("glBufferData");
  void (APIENTRY* getBuffer)(GLenum, GLenum, GLint*) = proc<decltype(getBuffer)>("glGetBufferParameteriv");
  void* (APIENTRY* map)(GLenum, GLenum) = proc<decltype(map)>("glMapBuffer");
  GLboolean (APIENTRY* unmap)(GLenum) = proc<decltype(unmap)>("glUnmapBuffer");

  bool available() const {
    return genFbo && deleteFbo && bindFbo && genRb && deleteRb && bindRb && storage && attach &&
           status && blit && genBuffers && deleteBuffers && bindBuffer && data && getBuffer && map && unmap;
  }
};

struct Target {
  GLuint fbo{}, color{}, depth{};
  int width{}, height{};
  void dropFramebuffer(const Api& gl) {
    gl.deleteFbo(1, &fbo);
    fbo = 0;
  }
  void destroy(const Api& gl) {
    dropFramebuffer(gl);
    gl.deleteRb(1, &color);
    gl.deleteRb(1, &depth);
    *this = {};
  }
  // Caller owns binding restoration.
  bool allocate(const Api& gl, int w, int h, bool needDepth = false) {
    if (width == w && height == h) {
      if (!fbo) {
        gl.genFbo(1, &fbo);
        gl.bindFbo(framebuffer, fbo);
        gl.attach(framebuffer, color0, renderbuffer, color);
        if (depth) {
          gl.attach(framebuffer, depthStencil, renderbuffer, depth);
        }
      }
      return fbo != 0;
    }
    destroy(gl);
    gl.genFbo(1, &fbo);
    gl.bindFbo(framebuffer, fbo);
    auto add = [&](GLuint& rb, GLenum attachment, GLenum format) {
      gl.genRb(1, &rb);
      gl.bindRb(renderbuffer, rb);
      gl.storage(renderbuffer, format, w, h);
      gl.attach(framebuffer, attachment, renderbuffer, rb);
    };
    add(color, color0, rgba8);
    if (needDepth) {
      add(depth, depthStencil, depth24Stencil8);
    }
    if (!fbo || gl.status(framebuffer) != complete) {
      destroy(gl);
      return false;
    }
    width = w;
    height = h;
    return true;
  }
};

struct NvInterop {
  HANDLE (WINAPI* open)(void*) = proc<decltype(open)>("wglDXOpenDeviceNV");
  BOOL (WINAPI* close)(HANDLE) = proc<decltype(close)>("wglDXCloseDeviceNV");
  HANDLE (WINAPI* reg)(HANDLE, void*, GLuint, GLenum, GLenum) = proc<decltype(reg)>("wglDXRegisterObjectNV");
  BOOL (WINAPI* unreg)(HANDLE, HANDLE) = proc<decltype(unreg)>("wglDXUnregisterObjectNV");
  BOOL (WINAPI* lock)(HANDLE, GLint, HANDLE*) = proc<decltype(lock)>("wglDXLockObjectsNV");
  BOOL (WINAPI* unlock)(HANDLE, GLint, HANDLE*) = proc<decltype(unlock)>("wglDXUnlockObjectsNV");
  // D3D11 assigns shared handles itself. The setter is only required by older D3D APIs.
  BOOL (WINAPI* setHandle)(void*, HANDLE) = proc<decltype(setHandle)>("wglDXSetResourceShareHandleNV");
  bool supported() const {
    auto extensions = proc<const char* (WINAPI*)(HDC)>("wglGetExtensionsStringARB");
    const char* list = extensions ? extensions(wglGetCurrentDC()) : nullptr;
    return list && std::string_view(list).find("WGL_NV_DX_interop2") != std::string_view::npos &&
           open && close && reg && unreg && lock && unlock && setHandle;
  }
};
} // namespace vcam::gl
