// EGL and OpenGL ES 3.0, opened when the first window needs them.
#pragma once
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <stdbool.h>

#define EGL_CALLS(X) X(eglGetError) X(eglQueryString) X(eglInitialize) X(eglTerminate) X(eglBindAPI) X(eglChooseConfig) \
    X(eglGetConfigAttrib) X(eglCreateContext) X(eglDestroyContext) X(eglCreateWindowSurface) X(eglCreatePbufferSurface) \
    X(eglDestroySurface) X(eglMakeCurrent) X(eglSwapBuffers) X(eglSwapInterval) X(eglGetDisplay)
#define GL_CALLS(X) X(glActiveTexture) X(glAttachShader) X(glBindBuffer) X(glBindFramebuffer) X(glBindTexture) \
    X(glBindVertexArray) X(glBlendFunc) X(glBlitFramebuffer) X(glBufferData) X(glCheckFramebufferStatus) X(glClear) \
    X(glClearColor) X(glCompileShader) X(glCreateProgram) X(glCreateShader) X(glDeleteBuffers) X(glDeleteFramebuffers) \
    X(glDeleteProgram) X(glDeleteShader) X(glDeleteTextures) X(glDeleteVertexArrays) X(glDisable) X(glDrawArrays) \
    X(glDrawArraysInstanced) X(glEnable) X(glEnableVertexAttribArray) X(glFinish) X(glFramebufferTexture2D) \
    X(glGenBuffers) X(glGenFramebuffers) X(glGenTextures) X(glGenVertexArrays) X(glGenerateMipmap) X(glGetError) \
    X(glGetIntegerv) X(glGetProgramInfoLog) X(glGetProgramiv) X(glGetShaderInfoLog) X(glGetShaderiv) X(glGetString) \
    X(glGetUniformLocation) X(glInvalidateFramebuffer) X(glLinkProgram) X(glPixelStorei) X(glReadPixels) X(glScissor) \
    X(glShaderSource) X(glTexImage2D) X(glTexParameteri) X(glTexSubImage2D) X(glUniform1f) X(glUniform1i) X(glUniform2f) \
    X(glUniform4f) X(glUniform4fv) X(glUseProgram) X(glVertexAttribDivisor) X(glVertexAttribIPointer) \
    X(glVertexAttribPointer) X(glViewport)

#define EXTERN_CALL(name) extern typeof(&name) p_##name;
EGL_CALLS(EXTERN_CALL) GL_CALLS(EXTERN_CALL)
#undef EXTERN_CALL

typedef enum { ON_NOTHING, ON_X11, ON_WAYLAND } GlPlatform;

typedef struct {
    EGLDisplay display;
    EGLContext context;
    EGLConfig  config;  // for a context that is tied to one, or NULL
} Gl;

// The one context of a platform, for all windows on it. NULL without a usable driver, and `*why` says so.
// `native` is an Xlib Display or a wl_display.
Gl *bloodcast_gl(GlPlatform on, void *native, const char **why);
void bloodcast_gl_close(Gl *gl);
// A surface for an X window or a wl_egl_window.
EGLSurface bloodcast_gl_surface(Gl *gl, void *window, unsigned visual, bool alpha);
// The X visual with alpha that this driver can draw to, or 0. `depth` tells the depth of one.
unsigned bloodcast_gl_visual(Gl *gl, int (*depth)(void *, unsigned), void *native);
bool bloodcast_gl_has(const char *list, const char *name);
GLuint bloodcast_gl_program(const char *kind);
