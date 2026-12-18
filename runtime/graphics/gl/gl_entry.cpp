// The host's EGL, and the gl* functions a game imports or looks up: bound to the host GL's own entry points, so no
// runtime code runs per call, except for the few functions whose Apple and Linux calling conventions differ (thunks,
// tools/gen_gl_entries.py).

#include <dlfcn.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "../../core/logger.hpp"
#include "gl_api.hpp"
#include "gl_host.hpp"

namespace machlator::gfx::gl {
namespace {

constexpr const char* kTag = "MLR_GL";

enum class GlBind : uint8_t {
    kDirect,  // the host's entry point itself
    kThunk,   // kGlThunks[index], calling the host's entry point in g_gl_thunk_targets[index]
    kNone,    // not bound: an APPLE / ATI extension or a name gl.xml does not have
};
struct GlEntry {
    const char* name;
    GlBind bind;
    int index;
};

}  // namespace
}  // namespace machlator::gfx::gl

// The host entry points behind the thunks, by thunk index: C linkage, the stack-layout thunks load them by name.
// Hidden: the thunks address it PC-relative, which a shared library (Android's) links only for a local symbol.
extern "C" __attribute__((visibility("hidden"))) void* g_gl_thunk_targets[];

namespace machlator::gfx::gl {
#include "gl_entries.inc"
}  // namespace machlator::gfx::gl

extern "C" {
void* g_gl_thunk_targets[machlator::gfx::gl::kGlThunkCount] = {};

// GLhandleARB is a pointer on macOS, a 32-bit integer on Linux: the handles come back as 32-bit values and are widened
// into the game's array. The thunk index is looked up by name (gl_entries.inc lists it among the GLhandleARB thunks).
uint64_t mlr_gl_glGetAttachedObjectsARB_impl(void* target, uint32_t container, int32_t max_count, int32_t* count,
                                             void** objects) {
    const int32_t n = max_count > 0 ? max_count : 0;
    std::vector<uint32_t> handles(static_cast<size_t>(n));
    int32_t got = 0;
    reinterpret_cast<void (*)(uint32_t, int32_t, int32_t*, uint32_t*)>(target)(container, n, &got, handles.data());
    got = std::clamp(got, 0, n);
    for (int32_t i = 0; objects && i < got; ++i) objects[i] = reinterpret_cast<void*>(uintptr_t{handles[i]});
    if (count) *count = got;
    return 0;
}
}

namespace machlator::gfx::gl {
namespace {

void* thunk_target(const char* name);

}  // namespace
}  // namespace machlator::gfx::gl

extern "C" void mlr_gl_glGetAttachedObjectsARB(uint32_t container, int32_t max_count, int32_t* count, void** objects) {
    static void* const target = machlator::gfx::gl::thunk_target("glGetAttachedObjectsARB");
    mlr_gl_glGetAttachedObjectsARB_impl(target, container, max_count, count, objects);
}

namespace machlator::gfx::gl {
namespace {

std::once_flag g_egl_once;
Egl g_egl;
bool g_egl_ok = false;

// The host's libEGL, opened once for the imports and the contexts. Without it (Android, which has no desktop GL) the
// game has no OpenGL, logged here once.
void* egl_library() {
    static void* const lib = [] {
        void* l = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!l) MLR_LOGE(kTag, "EGL: libEGL.so.1 not loaded (%s): no OpenGL", dlerror());
        return l;
    }();
    return lib;
}

bool has_ext(const char* list, const char* name) {
    if (!list) return false;
    const size_t n = std::strlen(name);
    for (const char* p = list; (p = std::strstr(p, name)) != nullptr; p += n) {
        if ((p == list || p[-1] == ' ') && (p[n] == ' ' || p[n] == '\0')) return true;
    }
    return false;
}

template <typename F>
bool load(void* lib, F& out, const char* name) {
    out = reinterpret_cast<F>(dlsym(lib, name));
    return out != nullptr;
}

template <typename F>
bool load_gl(F& out, const char* name) {
    out = reinterpret_cast<F>(g_egl.GetProcAddress(name));
    return out != nullptr;
}

void init_egl() {
    void* lib = egl_library();
    if (!lib) return;
    Egl& e = g_egl;
    bool ok = load(lib, e.GetProcAddress, "eglGetProcAddress") && load(lib, e.GetError, "eglGetError") &&
              load(lib, e.Initialize, "eglInitialize") && load(lib, e.QueryString, "eglQueryString") &&
              load(lib, e.BindAPI, "eglBindAPI") && load(lib, e.ChooseConfig, "eglChooseConfig") &&
              load(lib, e.CreateContext, "eglCreateContext") && load(lib, e.DestroyContext, "eglDestroyContext") &&
              load(lib, e.CreatePbufferSurface, "eglCreatePbufferSurface") &&
              load(lib, e.DestroySurface, "eglDestroySurface") && load(lib, e.MakeCurrent, "eglMakeCurrent") &&
              load(lib, e.ReleaseThread, "eglReleaseThread") && load(lib, e.GetPlatformDisplay, "eglGetPlatformDisplay") &&
              load(lib, e.CreateImage, "eglCreateImage") && load(lib, e.DestroyImage, "eglDestroyImage");
    if (!ok) {
        MLR_LOGE(kTag, "EGL: libEGL.so.1 lacks an EGL 1.5 function: no OpenGL");
        return;
    }
    e.dpy = e.GetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, nullptr, nullptr);
    EGLint major = 0, minor = 0;
    if (!e.dpy || !e.Initialize(e.dpy, &major, &minor)) {
        MLR_LOGE(kTag, "EGL: no surfaceless display (EGL error 0x%x): no OpenGL", e.GetError());
        return;
    }
    const char* exts = e.QueryString(e.dpy, EGL_EXTENSIONS);
    e.surfaceless = has_ext(exts, "EGL_KHR_surfaceless_context");
    e.colorspace = has_ext(exts, "EGL_KHR_gl_colorspace");
    e.dma_buf = has_ext(exts, "EGL_EXT_image_dma_buf_import") && has_ext(exts, "EGL_EXT_image_dma_buf_import_modifiers");
    ok = load_gl(e.GetIntegerv, "glGetIntegerv") && load_gl(e.IsEnabled, "glIsEnabled") &&
         load_gl(e.Enable, "glEnable") && load_gl(e.Disable, "glDisable") && load_gl(e.GenTextures, "glGenTextures") &&
         load_gl(e.DeleteTextures, "glDeleteTextures") && load_gl(e.BindTexture, "glBindTexture") &&
         load_gl(e.ActiveTexture, "glActiveTexture") && load_gl(e.GenFramebuffers, "glGenFramebuffers") &&
         load_gl(e.DeleteFramebuffers, "glDeleteFramebuffers") && load_gl(e.BindFramebuffer, "glBindFramebuffer") &&
         load_gl(e.FramebufferTexture2D, "glFramebufferTexture2D") &&
         load_gl(e.CheckFramebufferStatus, "glCheckFramebufferStatus") && load_gl(e.ReadBuffer, "glReadBuffer") &&
         load_gl(e.BlitFramebuffer, "glBlitFramebuffer") &&
         load_gl(e.EGLImageTargetTexture2DOES, "glEGLImageTargetTexture2DOES") && load_gl(e.Finish, "glFinish") &&
         load_gl(e.Flush, "glFlush") && load_gl(e.GetString, "glGetString");
    e.GetStringi = reinterpret_cast<decltype(e.GetStringi)>(e.GetProcAddress("glGetStringi"));  // GL 3.0
    if (!ok) {
        MLR_LOGE(kTag, "EGL: the host GL lacks a function the runtime calls: no OpenGL");
        return;
    }
    MLR_LOGI(kTag, "EGL %d.%d (%s, %s): surfaceless contexts %s, sRGB pbuffers %s, dma-buf import %s", major, minor,
             e.QueryString(e.dpy, EGL_VENDOR), e.QueryString(e.dpy, EGL_VERSION), e.surfaceless ? "yes" : "no",
             e.colorspace ? "yes" : "no", e.dma_buf ? "yes" : "no");
    if (!e.dma_buf) MLR_LOGE(kTag, "EGL: no dma-buf import: frames cannot reach the screen");
    g_egl_ok = true;
}

const GlEntry* find_entry(std::string_view name) {
    const auto* end = std::end(kGlEntries);
    const auto* it = std::lower_bound(std::begin(kGlEntries), end, name,
                                      [](const GlEntry& e, std::string_view n) { return std::string_view(e.name) < n; });
    return it != end && name == it->name ? it : nullptr;
}

void* thunk_target(const char* name) {
    const GlEntry* e = find_entry(name);
    return e && e->bind == GlBind::kThunk ? g_gl_thunk_targets[e->index] : nullptr;
}

std::mutex g_resolve_mtx;

// What a Mac's OpenGL says of itself, from the host's answers: its version (2.1 for a legacy context, 4.1 for a core
// one; the host's if lower) and the host's extensions without those a Mac cannot have. A game told 4.6, or
// GL_KHR_debug, looks up functions dlsym does not give it (LOVE called a null glDebugMessageCallback).
struct MacAnswers {
    std::string version, glsl, extensions;  // GL_VERSION, GL_SHADING_LANGUAGE_VERSION, GL_EXTENSIONS
    std::vector<std::string> list;          // glGetStringi(GL_EXTENSIONS, i)
    GLint major = 0, minor = 0;
};
std::mutex g_answers_mtx;
std::unique_ptr<MacAnswers> g_answers[2];  // legacy, core

bool mac_has_extension(std::string_view name) {
    return !std::binary_search(std::begin(kGlExtensionsWithoutMacFunctions), std::end(kGlExtensionsWithoutMacFunctions),
                               name, [](std::string_view a, std::string_view b) { return a < b; });
}

// For the current context; nullptr without one.
const MacAnswers* mac_answers() {
    const CurrentProfile profile = current_profile();
    const Egl* e = profile == CurrentProfile::kNone ? nullptr : egl();
    if (!e) return nullptr;
    const bool core = profile == CurrentProfile::kCore;
    std::lock_guard lock(g_answers_mtx);
    if (g_answers[core]) return g_answers[core].get();
    const char* version = reinterpret_cast<const char*>(e->GetString(GL_VERSION));
    if (!version) return nullptr;
    auto a = std::make_unique<MacAnswers>();
    int major = 0, minor = 0, used = 0;
    std::sscanf(version, "%d.%d%n", &major, &minor, &used);
    const int mac_major = core ? 4 : 2, mac_minor = 1;
    const char* glsl = reinterpret_cast<const char*>(e->GetString(GL_SHADING_LANGUAGE_VERSION));
    if (major * 10 + minor > mac_major * 10 + mac_minor) {
        a->version = std::to_string(mac_major) + "." + std::to_string(mac_minor) + (version + used);
        a->glsl = core ? "4.10" : "1.20";
        a->major = mac_major;
        a->minor = mac_minor;
    } else {
        a->version = version;
        a->glsl = glsl ? glsl : "";
        a->major = major;
        a->minor = minor;
    }
    GLint n = 0;
    e->GetIntegerv(GL_NUM_EXTENSIONS, &n);
    for (GLint i = 0; e->GetStringi && i < n; ++i) {
        const char* name = reinterpret_cast<const char*>(e->GetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
        if (name && mac_has_extension(name)) a->list.emplace_back(name);
    }
    for (const std::string& name : a->list) a->extensions += (a->extensions.empty() ? "" : " ") + name;
    MLR_LOGI(kTag, "%s context: told GL %s (the host's %d.%d), %zu of %d extensions (the others have functions a Mac "
             "does not export)", core ? "Core" : "Legacy", a->version.c_str(), major, minor, a->list.size(), n);
    g_answers[core] = std::move(a);
    return g_answers[core].get();
}

// Without a current context these answer as on macOS (nothing), and a Metal game that asks does not make EGL's display.
const uint8_t* mac_glGetString(GLenum name) {
    if (current_profile() == CurrentProfile::kNone) return nullptr;
    if (name == GL_VERSION || name == GL_SHADING_LANGUAGE_VERSION || name == GL_EXTENSIONS) {
        if (const MacAnswers* a = mac_answers()) {
            const std::string& s = name == GL_VERSION ? a->version : name == GL_EXTENSIONS ? a->extensions : a->glsl;
            // A core context has no GL_EXTENSIONS string: the host's error for it stands.
            if (name != GL_EXTENSIONS || current_profile() != CurrentProfile::kCore) {
                return reinterpret_cast<const uint8_t*>(s.c_str());
            }
        }
    }
    const Egl* e = egl();
    return e ? e->GetString(name) : nullptr;
}

const uint8_t* mac_glGetStringi(GLenum name, GLuint index) {
    if (current_profile() == CurrentProfile::kNone) return nullptr;
    const Egl* e = egl();
    if (!e || !e->GetStringi) return nullptr;
    if (name == GL_EXTENSIONS) {
        if (const MacAnswers* a = mac_answers()) {
            if (index < a->list.size()) return reinterpret_cast<const uint8_t*>(a->list[index].c_str());
            index = ~0u;  // past the game's list: the host raises GL_INVALID_VALUE
        }
    }
    return e->GetStringi(name, index);
}

void mac_glGetIntegerv(GLenum name, GLint* data) {
    if (current_profile() == CurrentProfile::kNone) return;
    if (data && (name == GL_MAJOR_VERSION || name == GL_MINOR_VERSION || name == GL_NUM_EXTENSIONS)) {
        if (const MacAnswers* a = mac_answers()) {
            *data = name == GL_MAJOR_VERSION ? a->major : name == GL_MINOR_VERSION ? a->minor
                                                                                   : static_cast<GLint>(a->list.size());
            return;
        }
    }
    if (const Egl* e = egl()) e->GetIntegerv(name, data);
}

}  // namespace

const Egl* egl() {
    std::call_once(g_egl_once, init_egl);
    return g_egl_ok ? &g_egl : nullptr;
}

namespace {
// eglGetProcAddress alone, to bind a game's gl* imports: the display is made with the first context, so a Metal game
// that links GL functions only loads libEGL.
void* gl_proc(const char* name) {
    static const auto get_proc = [] {
        void* lib = egl_library();
        return lib ? reinterpret_cast<void* (*)(const char*)>(dlsym(lib, "eglGetProcAddress")) : nullptr;
    }();
    return get_proc ? get_proc(name) : nullptr;
}
}  // namespace

void* resolve_gl_import(const std::string& lib_base, const std::string& sym) {
    if (!(lib_base.empty() || lib_base == "OpenGL" || lib_base == "libGL.dylib")) return nullptr;
    if (sym.size() < 4 || sym[0] != '_' || sym[1] != 'g' || sym[2] != 'l') return nullptr;
    const GlEntry* entry = find_entry(std::string_view(sym).substr(1));
    if (!entry) return nullptr;  // macOS does not export it
    if (entry->bind == GlBind::kNone) {
        MLR_LOGW(kTag, "%s: not implemented (%s)", entry->name, lib_base.empty() ? "dlsym" : "import");
        return nullptr;
    }
    const std::string_view name = entry->name;
    if (name == "glGetString") return reinterpret_cast<void*>(&mac_glGetString);
    if (name == "glGetStringi") return gl_proc("glGetStringi") ? reinterpret_cast<void*>(&mac_glGetStringi) : nullptr;
    if (name == "glGetIntegerv") return reinterpret_cast<void*>(&mac_glGetIntegerv);
    void* host = gl_proc(entry->name);
    if (!host) {
        if (egl_library()) MLR_LOGW(kTag, "%s: the host GL has no such function", entry->name);
        return nullptr;
    }
    if (entry->bind == GlBind::kDirect) return host;
    std::lock_guard lock(g_resolve_mtx);
    if (!g_gl_thunk_targets[entry->index]) MLR_LOGI(kTag, "%s: bound through a calling-convention thunk", entry->name);
    g_gl_thunk_targets[entry->index] = host;
    return kGlThunks[entry->index];
}

}  // namespace machlator::gfx::gl
