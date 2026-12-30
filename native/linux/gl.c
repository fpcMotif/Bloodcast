#include "gl.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CALL(name) typeof(&name) p_##name;
EGL_CALLS(CALL) GL_CALLS(CALL)
#undef CALL

static PFNEGLGETPROCADDRESSPROC p_eglGetProcAddress;
static int g_open; // 1 open, -1 not possible

static void *gl_call(void *gles, const char *name) {
    // Some drivers hand out an address for any name, but not one that works for a core call before EGL 1.5.
    void *p = gles ? dlsym(gles, name) : NULL;
    return p ? p : (void *)p_eglGetProcAddress(name);
}

static bool open_libraries(void) {
    if (g_open) return g_open > 0;
    g_open = -1;
    void *egl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!egl) return false;
    void *gles = dlopen("libGLESv2.so.2", RTLD_NOW | RTLD_LOCAL);
    p_eglGetProcAddress = (PFNEGLGETPROCADDRESSPROC)dlsym(egl, "eglGetProcAddress");
    if (!p_eglGetProcAddress) return false;
#define FROM_EGL(name) if (!(p_##name = (typeof(&name))dlsym(egl, #name))) return false;
#define FROM_GL(name) if (!(p_##name = (typeof(&name))gl_call(gles, #name))) return false;
    EGL_CALLS(FROM_EGL) GL_CALLS(FROM_GL)
    g_open = 1;
    return true;
}

static bool bloodcast_gl_has(const char *list, const char *name) {
    size_t n = strlen(name);
    for (const char *p = list; p && (p = strstr(p, name)); p += n) {
        if ((p == list || p[-1] == ' ') && (p[n] == ' ' || p[n] == 0)) return true;
    }
    return false;
}

static EGLDisplay display_for(GlPlatform on, void *native) {
    const char *can = p_eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    PFNEGLGETPLATFORMDISPLAYEXTPROC get = (PFNEGLGETPLATFORMDISPLAYEXTPROC)p_eglGetProcAddress("eglGetPlatformDisplayEXT");
    if (get && on == ON_X11 && bloodcast_gl_has(can, "EGL_EXT_platform_x11")) return get(EGL_PLATFORM_X11_EXT, native, NULL);
    if (get && on == ON_WAYLAND && bloodcast_gl_has(can, "EGL_EXT_platform_wayland")) return get(EGL_PLATFORM_WAYLAND_EXT, native, NULL);
    if (on != ON_NOTHING) return p_eglGetDisplay((EGLNativeDisplayType)native);
    if (get && bloodcast_gl_has(can, "EGL_MESA_platform_surfaceless")) return get(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    PFNEGLQUERYDEVICESEXTPROC devices = (PFNEGLQUERYDEVICESEXTPROC)p_eglGetProcAddress("eglQueryDevicesEXT");
    EGLDeviceEXT first;
    EGLint n = 0;
    if (get && devices && devices(1, &first, &n) && n > 0) return get(EGL_PLATFORM_DEVICE_EXT, first, NULL);
    return EGL_NO_DISPLAY;
}

static EGLConfig config_for(Gl *gl, EGLint surface, EGLint visual, bool alpha) {
    const EGLint want[] = {
        EGL_SURFACE_TYPE, surface, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, alpha ? 8 : 0, EGL_NONE,
    };
    EGLConfig all[128];
    EGLint n = 0;
    if (!p_eglChooseConfig(gl->display, want, all, 128, &n)) return NULL;
    for (EGLint i = 0; i < n; i++) {
        EGLint red = 0, has_visual = 0;
        p_eglGetConfigAttrib(gl->display, all[i], EGL_RED_SIZE, &red);
        p_eglGetConfigAttrib(gl->display, all[i], EGL_NATIVE_VISUAL_ID, &has_visual);
        if (red == 8 && (!visual || has_visual == visual)) return all[i];
    }
    return NULL;
}

Gl *bloodcast_gl(GlPlatform on, void *native, const char **why) {
    if (!open_libraries()) { *why = "no EGL or OpenGL ES library"; return NULL; }
    Gl *gl = calloc(1, sizeof *gl);
    if (!gl) return NULL;
    EGLint major, minor;
    gl->display = display_for(on, native);
    if (gl->display == EGL_NO_DISPLAY || !p_eglInitialize(gl->display, &major, &minor)) { *why = "no EGL display"; free(gl); return NULL; }
    const char *can = p_eglQueryString(gl->display, EGL_EXTENSIONS);
    const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    p_eglBindAPI(EGL_OPENGL_ES_API);
    gl->context = EGL_NO_CONTEXT;
    if (bloodcast_gl_has(can, "EGL_KHR_no_config_context")) gl->context = p_eglCreateContext(gl->display, NULL, EGL_NO_CONTEXT, version);
    if (gl->context == EGL_NO_CONTEXT) {
        gl->config = config_for(gl, on == ON_NOTHING ? EGL_PBUFFER_BIT : EGL_WINDOW_BIT, 0, on != ON_NOTHING);
        if (gl->config) gl->context = p_eglCreateContext(gl->display, gl->config, EGL_NO_CONTEXT, version);
    }
    if (gl->context == EGL_NO_CONTEXT) { *why = "no OpenGL ES 3.0"; bloodcast_gl_close(gl); return NULL; }
    if (!bloodcast_gl_has(can, "EGL_KHR_surfaceless_context") || !p_eglMakeCurrent(gl->display, EGL_NO_SURFACE, EGL_NO_SURFACE, gl->context)) {
        *why = "no context without a surface";
        bloodcast_gl_close(gl);
        return NULL;
    }
    return gl;
}

void bloodcast_gl_close(Gl *gl) {
    if (!gl) return;
    p_eglMakeCurrent(gl->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (gl->context != EGL_NO_CONTEXT) p_eglDestroyContext(gl->display, gl->context);
    p_eglTerminate(gl->display);
    free(gl);
}

EGLSurface bloodcast_gl_surface(Gl *gl, void *window, unsigned visual, bool alpha) {
    EGLConfig config = gl->config ? gl->config : config_for(gl, EGL_WINDOW_BIT, (EGLint)visual, alpha);
    return config ? p_eglCreateWindowSurface(gl->display, config, (EGLNativeWindowType)window, NULL) : EGL_NO_SURFACE;
}

unsigned bloodcast_gl_visual(Gl *gl, int (*depth)(void *, unsigned), void *native) {
    const EGLint want[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE,
    };
    EGLConfig all[128];
    EGLint n = 0;
    if (!p_eglChooseConfig(gl->display, want, all, 128, &n)) return 0;
    for (EGLint i = 0; i < n; i++) {
        EGLint visual = 0;
        p_eglGetConfigAttrib(gl->display, all[i], EGL_NATIVE_VISUAL_ID, &visual);
        if (visual && depth(native, (unsigned)visual) == 32) return (unsigned)visual;
    }
    return 0;
}

// --- Programs

static const char g_source[] = {
#embed "shaders.glsl.inc"
    , 0
};

static GLuint shader(GLenum stage, const char *kind) {
    char head[160];
    snprintf(head, sizeof head, "#version 300 es\n#define %s\n#define %s\n", stage == GL_VERTEX_SHADER ? "VERTEX" : "FRAGMENT", kind);
    const char *parts[] = {head, g_source};
    GLuint s = p_glCreateShader(stage);
    p_glShaderSource(s, 2, parts, NULL);
    p_glCompileShader(s);
    GLint ok = 0;
    p_glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048] = "";
        p_glGetShaderInfoLog(s, sizeof log, NULL, log);
        fprintf(stderr, "bloodcast: %s %s: %s\n", kind, stage == GL_VERTEX_SHADER ? "vertex" : "fragment", log);
    }
    return s;
}

GLuint bloodcast_gl_program(const char *kind) {
    GLuint p = p_glCreateProgram(), v = shader(GL_VERTEX_SHADER, kind), f = shader(GL_FRAGMENT_SHADER, kind);
    p_glAttachShader(p, v);
    p_glAttachShader(p, f);
    p_glLinkProgram(p);
    p_glDeleteShader(v);
    p_glDeleteShader(f);
    GLint ok = 0;
    p_glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (ok) return p;
    char log[2048] = "";
    p_glGetProgramInfoLog(p, sizeof log, NULL, log);
    fprintf(stderr, "bloodcast: %s: %s\n", kind, log);
    p_glDeleteProgram(p);
    return 0;
}
