#pragma once

#include <cstdint>

// The host's EGL and the GL functions the runtime itself calls, loaded at run time (libEGL.so.1): no EGL or GL
// headers at build time. Only what graphics/gl uses is declared.
namespace machlator::gfx::gl {

using EGLDisplay = void*;
using EGLConfig = void*;
using EGLContext = void*;
using EGLSurface = void*;
using EGLImage = void*;
using EGLint = int32_t;
using EGLBoolean = uint32_t;
using EGLenum = uint32_t;
using GLenum = uint32_t;
using GLuint = uint32_t;
using GLint = int32_t;
using GLsizei = int32_t;
using GLbitfield = uint32_t;
using GLboolean = uint8_t;

constexpr EGLint EGL_NONE = 0x3038;
constexpr EGLint EGL_ALPHA_SIZE = 0x3021;
constexpr EGLint EGL_BLUE_SIZE = 0x3022;
constexpr EGLint EGL_GREEN_SIZE = 0x3023;
constexpr EGLint EGL_RED_SIZE = 0x3024;
constexpr EGLint EGL_DEPTH_SIZE = 0x3025;
constexpr EGLint EGL_STENCIL_SIZE = 0x3026;
constexpr EGLint EGL_SAMPLES = 0x3031;
constexpr EGLint EGL_SAMPLE_BUFFERS = 0x3032;
constexpr EGLint EGL_SURFACE_TYPE = 0x3033;
constexpr EGLint EGL_PBUFFER_BIT = 0x0001;
constexpr EGLint EGL_RENDERABLE_TYPE = 0x3040;
constexpr EGLint EGL_OPENGL_BIT = 0x0008;
constexpr EGLint EGL_HEIGHT = 0x3056;
constexpr EGLint EGL_WIDTH = 0x3057;
constexpr EGLint EGL_EXTENSIONS = 0x3055;
constexpr EGLint EGL_VERSION = 0x3054;
constexpr EGLint EGL_VENDOR = 0x3053;
constexpr EGLenum EGL_OPENGL_API = 0x30A2;
constexpr EGLint EGL_CONTEXT_MAJOR_VERSION = 0x3098;
constexpr EGLint EGL_CONTEXT_MINOR_VERSION = 0x30FB;
constexpr EGLint EGL_CONTEXT_OPENGL_PROFILE_MASK = 0x30FD;
constexpr EGLint EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT = 0x0001;
constexpr EGLint EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT = 0x0002;
constexpr EGLint EGL_CONTEXT_OPENGL_FORWARD_COMPATIBLE = 0x31B1;
constexpr EGLint EGL_GL_COLORSPACE = 0x309D;
constexpr EGLint EGL_GL_COLORSPACE_SRGB = 0x3089;
constexpr EGLenum EGL_PLATFORM_SURFACELESS_MESA = 0x31DD;
constexpr EGLenum EGL_LINUX_DMA_BUF_EXT = 0x3270;
constexpr EGLint EGL_LINUX_DRM_FOURCC_EXT = 0x3271;
constexpr EGLint EGL_DMA_BUF_PLANE0_FD_EXT = 0x3272;
constexpr EGLint EGL_DMA_BUF_PLANE0_OFFSET_EXT = 0x3273;
constexpr EGLint EGL_DMA_BUF_PLANE0_PITCH_EXT = 0x3274;
constexpr EGLint EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT = 0x3443;
constexpr EGLint EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT = 0x3444;
constexpr EGLint kDrmFormatAbgr8888 = 0x34324241;  // 'AB24': R8G8B8A8 in memory order

constexpr GLenum GL_TEXTURE_2D = 0x0DE1;
constexpr GLenum GL_TEXTURE_BINDING_2D = 0x8069;
constexpr GLenum GL_ACTIVE_TEXTURE = 0x84E0;
constexpr GLenum GL_TEXTURE0 = 0x84C0;
constexpr GLenum GL_FRAMEBUFFER = 0x8D40;
constexpr GLenum GL_READ_FRAMEBUFFER = 0x8CA8;
constexpr GLenum GL_DRAW_FRAMEBUFFER = 0x8CA9;
constexpr GLenum GL_READ_FRAMEBUFFER_BINDING = 0x8CAA;
constexpr GLenum GL_DRAW_FRAMEBUFFER_BINDING = 0x8CA6;
constexpr GLenum GL_COLOR_ATTACHMENT0 = 0x8CE0;
constexpr GLenum GL_FRAMEBUFFER_COMPLETE = 0x8CD5;
constexpr GLenum GL_READ_BUFFER = 0x0C02;
constexpr GLenum GL_BACK = 0x0405;
constexpr GLenum GL_SCISSOR_TEST = 0x0C11;
constexpr GLenum GL_FRAMEBUFFER_SRGB = 0x8DB9;
constexpr GLenum GL_RASTERIZER_DISCARD = 0x8C89;
constexpr GLbitfield GL_COLOR_BUFFER_BIT = 0x4000;
constexpr GLenum GL_NEAREST = 0x2600;
constexpr GLenum GL_VENDOR = 0x1F00;
constexpr GLenum GL_RENDERER = 0x1F01;
constexpr GLenum GL_VERSION = 0x1F02;
constexpr GLenum GL_EXTENSIONS = 0x1F03;
constexpr GLenum GL_SHADING_LANGUAGE_VERSION = 0x8B8C;
constexpr GLenum GL_MAJOR_VERSION = 0x821B;
constexpr GLenum GL_MINOR_VERSION = 0x821C;
constexpr GLenum GL_NUM_EXTENSIONS = 0x821D;

struct Egl {
    EGLDisplay dpy = nullptr;
    bool surfaceless = false;   // EGL_KHR_surfaceless_context: a context current without a drawable
    bool colorspace = false;    // EGL_KHR_gl_colorspace: sRGB pbuffers
    bool dma_buf = false;       // EGL_EXT_image_dma_buf_import(_modifiers)

    void* (*GetProcAddress)(const char*) = nullptr;
    EGLint (*GetError)() = nullptr;
    EGLDisplay (*GetPlatformDisplay)(EGLenum, void*, const intptr_t*) = nullptr;
    EGLBoolean (*Initialize)(EGLDisplay, EGLint*, EGLint*) = nullptr;
    const char* (*QueryString)(EGLDisplay, EGLint) = nullptr;
    EGLBoolean (*BindAPI)(EGLenum) = nullptr;
    EGLBoolean (*ChooseConfig)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*) = nullptr;
    EGLContext (*CreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint*) = nullptr;
    EGLBoolean (*DestroyContext)(EGLDisplay, EGLContext) = nullptr;
    EGLSurface (*CreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint*) = nullptr;
    EGLBoolean (*DestroySurface)(EGLDisplay, EGLSurface) = nullptr;
    EGLBoolean (*MakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext) = nullptr;
    EGLBoolean (*ReleaseThread)() = nullptr;
    EGLImage (*CreateImage)(EGLDisplay, EGLContext, EGLenum, void*, const intptr_t*) = nullptr;
    EGLBoolean (*DestroyImage)(EGLDisplay, EGLImage) = nullptr;

    // GL, through GetProcAddress (the dispatch's entry points, valid in any context).
    void (*GetIntegerv)(GLenum, GLint*) = nullptr;
    GLboolean (*IsEnabled)(GLenum) = nullptr;
    void (*Enable)(GLenum) = nullptr;
    void (*Disable)(GLenum) = nullptr;
    void (*GenTextures)(GLsizei, GLuint*) = nullptr;
    void (*DeleteTextures)(GLsizei, const GLuint*) = nullptr;
    void (*BindTexture)(GLenum, GLuint) = nullptr;
    void (*ActiveTexture)(GLenum) = nullptr;
    void (*GenFramebuffers)(GLsizei, GLuint*) = nullptr;
    void (*DeleteFramebuffers)(GLsizei, const GLuint*) = nullptr;
    void (*BindFramebuffer)(GLenum, GLuint) = nullptr;
    void (*FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint) = nullptr;
    GLenum (*CheckFramebufferStatus)(GLenum) = nullptr;
    void (*ReadBuffer)(GLenum) = nullptr;
    void (*BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum) = nullptr;
    void (*EGLImageTargetTexture2DOES)(GLenum, void*) = nullptr;
    void (*Finish)() = nullptr;
    void (*Flush)() = nullptr;
    const uint8_t* (*GetString)(GLenum) = nullptr;
    const uint8_t* (*GetStringi)(GLenum, GLuint) = nullptr;  // nullptr: a host GL before 3.0
};

// The host's EGL on its surfaceless platform, loaded and initialized at the first call (any thread); nullptr when it
// cannot be (logged once).
const Egl* egl();

// The profile of the calling thread's current context.
enum class CurrentProfile { kNone, kLegacy, kCore };
CurrentProfile current_profile();

}  // namespace machlator::gfx::gl
