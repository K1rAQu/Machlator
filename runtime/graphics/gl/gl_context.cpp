// CGL, NSOpenGLPixelFormat, NSOpenGLContext and NSOpenGLView over the host's EGL, and the present of a context's frames.
//
// A pixel format is kept as its attributes. A context is an EGL context of the host GL: a legacy pixel format gets a
// compatibility context (a superset of the GL 2.1 macOS gives), a core one a 4.1 core context, as on a Mac. Its
// drawable (framebuffer 0) is an EGL pbuffer of its view's size, so the game's own framebuffer 0 calls work unchanged.
// flushBuffer / CGLFlushDrawable blits framebuffer 0 into an image of a swapchain on the view's CAMetalLayer, made by
// the same code as a Vulkan game's (metal_runtime_vk_direct.inl): the image is a dma-buf the host GL draws into, and
// the acquire and present give the frame the window's pacing, overlay and statistics.

#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../../core/logger.hpp"
#include "../../objc/objc_runtime.hpp"
#include "../metal/metal_api.hpp"
#include "gl_api.hpp"
#include "gl_host.hpp"

namespace machlator::gfx::gl {
namespace {

constexpr const char* kTag = "MLR_GL";

vk::VkContext* g_vk = nullptr;

// --- CGL types (OpenGL.framework's CGLTypes.h) ------------------------------------------------------------------------

using CGLError = int32_t;
constexpr CGLError kCGLNoError = 0;
constexpr CGLError kCGLBadAttribute = 10000;
constexpr CGLError kCGLBadProperty = 10001;
constexpr CGLError kCGLBadPixelFormat = 10002;
constexpr CGLError kCGLBadContext = 10004;
constexpr CGLError kCGLBadDrawable = 10005;
constexpr CGLError kCGLBadState = 10007;
constexpr CGLError kCGLBadValue = 10008;
constexpr CGLError kCGLBadMatch = 10009;
constexpr CGLError kCGLBadAlloc = 10016;

// Pixel format attributes (CGLPixelFormatAttribute, NSOpenGLPixelFormatAttribute: the same values).
enum : int32_t {
    kPfaAllRenderers = 1, kPfaTripleBuffer = 3, kPfaDoubleBuffer = 5, kPfaStereo = 6, kPfaAuxBuffers = 7,
    kPfaColorSize = 8, kPfaAlphaSize = 11, kPfaDepthSize = 12, kPfaStencilSize = 13, kPfaAccumSize = 14,
    kPfaMinimumPolicy = 51, kPfaMaximumPolicy = 52, kPfaOffScreen = 53, kPfaFullScreen = 54, kPfaSampleBuffers = 55,
    kPfaSamples = 56, kPfaAuxDepthStencil = 57, kPfaColorFloat = 58, kPfaMultisample = 59, kPfaSupersample = 60,
    kPfaSampleAlpha = 61, kPfaRendererID = 70, kPfaSingleRenderer = 71, kPfaNoRecovery = 72, kPfaAccelerated = 73,
    kPfaClosestPolicy = 74, kPfaRobust = 75, kPfaBackingStore = 76, kPfaMPSafe = 78, kPfaWindow = 80,
    kPfaMultiScreen = 81, kPfaCompliant = 83, kPfaDisplayMask = 84, kPfaPBuffer = 90, kPfaRemotePBuffer = 91,
    kPfaAllowOfflineRenderers = 96, kPfaAcceleratedCompute = 97, kPfaOpenGLProfile = 99,
    kPfaSupportsAutomaticGraphicsSwitching = 101, kPfaVirtualScreenCount = 128,
};
constexpr int32_t kProfileLegacy = 0x1000;
constexpr int32_t kRendererId = 0x24000;  // what a context reports as its renderer (any accelerated id)

// The attributes followed by a value.
bool takes_value(int32_t a) {
    switch (a) {
    case kPfaAuxBuffers: case kPfaColorSize: case kPfaAlphaSize: case kPfaDepthSize: case kPfaStencilSize:
    case kPfaAccumSize: case kPfaSampleBuffers: case kPfaSamples: case kPfaRendererID: case kPfaDisplayMask:
    case kPfaOpenGLProfile: case kPfaVirtualScreenCount:
        return true;
    default:
        return false;
    }
}

// Context parameters (CGLContextParameter, NSOpenGLContextParameter).
enum : int32_t {
    kCpSwapRectangle = 200, kCpSwapInterval = 222, kCpSurfaceOrder = 235, kCpSurfaceOpacity = 236,
    kCpSurfaceBackingSize = 304, kCpCurrentRendererID = 309, kCpGpuVertexProcessing = 310,
    kCpGpuFragmentProcessing = 311, kCpHasDrawable = 314,
};

// --- objects ----------------------------------------------------------------------------------------------------------

struct PixelFormat {
    std::atomic<int32_t> refs{1};
    std::vector<int32_t> attrs;  // as the game gave them (CGLDescribePixelFormat answers from them)
    int32_t profile = kProfileLegacy;
    int32_t color = 24, alpha = 0, depth = 0, stencil = 0, samples = 0;
    bool double_buffer = false;
    bool core() const { return profile != kProfileLegacy; }
};

struct Presenter {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    uint32_t serial = 0;  // the context's drawable_serial it was made for (so for its view and size)
    uint32_t count = 0;
    EGLImage images[3] = {};
    GLuint textures[3] = {};
    GLuint framebuffers[3] = {};
    bool failed = false;  // logged once, not tried again until the drawable changes
};

struct Context {
    std::atomic<int32_t> refs{1};
    PixelFormat* pf = nullptr;  // retained
    EGLConfig config = nullptr;
    EGLContext egl_context = nullptr;
    std::recursive_mutex game_lock;  // CGLLockContext: the game's own lock, nothing of the runtime takes it
    std::mutex mtx;                  // the fields below
    void* view = nullptr;            // NSView (AppKit keeps no reference)
    EGLSurface pbuffer = nullptr;
    uint32_t width = 0, height = 0;
    uint32_t failed_w = 0, failed_h = 0;  // the size no pbuffer could be made for (not tried again)
    uint32_t drawable_serial = 0;         // bumped by setView: and each new pbuffer: the presenter is made again
    bool bound = false;
    pthread_t bound_thread{};
    EGLSurface bound_surface = nullptr;  // what is current with it on bound_thread
    int32_t swap_interval = 1;
    int32_t opacity = 1;
    void* ns = nullptr;  // its NSOpenGLContext, if any (not retained: the object owns the context)
    Presenter present;   // only on the thread that has it current
};

thread_local Context* t_current = nullptr;
pthread_key_t g_thread_key;

std::mutex g_tables_mtx;
std::unordered_map<const void*, PixelFormat*> g_ns_formats;  // NSOpenGLPixelFormat -> its pixel format
std::unordered_map<const void*, Context*> g_ns_contexts;     // NSOpenGLContext -> its context
struct GlView {
    void* format = nullptr;   // NSOpenGLPixelFormat, retained
    void* context = nullptr;  // NSOpenGLContext, retained; made at the first -openGLContext
    bool best_resolution = false;
};
std::unordered_map<const void*, GlView> g_gl_views;          // NSOpenGLView -> its state

objc::SEL sel(const char* name) { return objc::register_selector(name); }

template <typename R = void*, typename... A>
R msg(void* obj, const char* s, A... a) {
    return reinterpret_cast<R (*)(void*, objc::SEL, A...)>(&objc::mlr_objc_msgSend)(obj, sel(s), a...);
}

// From `from` up (the superclass implementation of an override).
template <typename R = void*, typename... A>
R msg_super(objc::ObjcClass* from, void* obj, const char* s, A... a) {
    objc::ObjcSuper sup{static_cast<objc::ObjcObject*>(obj), from};
    return reinterpret_cast<R (*)(objc::ObjcSuper*, objc::SEL, A...)>(&objc::mlr_objc_msgSendSuper)(&sup, sel(s), a...);
}

struct NSRect {
    double x, y, w, h;
};
struct CGSize {
    double w, h;
};

PixelFormat* new_pixel_format(const int32_t* attrs) {
    auto* pf = new PixelFormat;
    for (const int32_t* a = attrs; a && *a; ++a) {
        const int32_t key = *a;
        pf->attrs.push_back(key);
        if (!takes_value(key)) {
            if (key == kPfaDoubleBuffer || key == kPfaTripleBuffer) pf->double_buffer = true;
            continue;
        }
        const int32_t v = *++a;
        pf->attrs.push_back(v);
        switch (key) {
        case kPfaColorSize: pf->color = v; break;
        case kPfaAlphaSize: pf->alpha = v; break;
        case kPfaDepthSize: pf->depth = v; break;
        case kPfaStencilSize: pf->stencil = v; break;
        case kPfaSamples: pf->samples = v; break;
        case kPfaOpenGLProfile: pf->profile = v; break;
        default: break;
        }
    }
    MLR_LOGI(kTag, "Pixel format: %s profile (0x%x), color %d alpha %d depth %d stencil %d samples %d, %s buffered",
             pf->core() ? "core" : "legacy", pf->profile, pf->color, pf->alpha, pf->depth, pf->stencil, pf->samples,
             pf->double_buffer ? "double" : "single");
    return pf;
}

void release_pixel_format(PixelFormat* pf) {
    if (pf && pf->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) delete pf;
}

int32_t describe(const PixelFormat* pf, int32_t attr) {
    switch (attr) {
    case kPfaDoubleBuffer: return pf->double_buffer ? 1 : 0;
    case kPfaColorSize: return pf->color < 24 ? 24 : pf->color;
    case kPfaAlphaSize: return pf->alpha;
    case kPfaDepthSize: return pf->depth;
    case kPfaStencilSize: return pf->stencil;
    case kPfaSamples: return pf->samples;
    case kPfaSampleBuffers: return pf->samples > 0 ? 1 : 0;
    case kPfaOpenGLProfile: return pf->profile;
    case kPfaRendererID: return kRendererId;
    case kPfaAccelerated: case kPfaNoRecovery: case kPfaWindow: case kPfaCompliant: case kPfaMPSafe:
    case kPfaVirtualScreenCount: case kPfaDisplayMask: case kPfaBackingStore:
        return 1;
    default:
        break;
    }
    // Any other flag: set when the game asked for it.
    for (size_t i = 0; i < pf->attrs.size(); i += takes_value(pf->attrs[i]) ? 2 : 1) {
        if (pf->attrs[i] == attr) return takes_value(attr) && i + 1 < pf->attrs.size() ? pf->attrs[i + 1] : 1;
    }
    return 0;
}

// --- contexts ---------------------------------------------------------------------------------------------------------

EGLConfig choose_config(const Egl* e, const PixelFormat* pf) {
    const EGLint attrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
                            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, pf->alpha > 0 ? 8 : 0,
                            EGL_DEPTH_SIZE, pf->depth, EGL_STENCIL_SIZE, pf->stencil,
                            EGL_SAMPLE_BUFFERS, pf->samples > 0 ? 1 : 0, EGL_SAMPLES, pf->samples, EGL_NONE};
    EGLConfig cfg = nullptr;
    EGLint n = 0;
    if (!e->ChooseConfig(e->dpy, attrs, &cfg, 1, &n) || n < 1) return nullptr;
    return cfg;
}

Context* new_context(PixelFormat* pf, Context* share, CGLError& err) {
    const Egl* e = egl();
    if (!e) return err = kCGLBadAlloc, nullptr;
    EGLConfig cfg = choose_config(e, pf);
    if (!cfg) {
        MLR_LOGE(kTag, "No EGL config for the pixel format (depth %d stencil %d samples %d)", pf->depth, pf->stencil,
                 pf->samples);
        return err = kCGLBadPixelFormat, nullptr;
    }
    std::vector<EGLint> attrs;
    if (pf->core()) {
        // What a Mac gives for any core profile: 4.1 core, forward compatible.
        attrs = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 1, EGL_CONTEXT_OPENGL_PROFILE_MASK,
                 EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_CONTEXT_OPENGL_FORWARD_COMPATIBLE, 1};
    } else {
        attrs = {EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT};
    }
    attrs.push_back(EGL_NONE);
    e->BindAPI(EGL_OPENGL_API);  // per thread
    EGLContext ctx = e->CreateContext(e->dpy, cfg, share ? share->egl_context : nullptr, attrs.data());
    if (!ctx) {
        MLR_LOGE(kTag, "eglCreateContext (%s) failed: EGL error 0x%x", pf->core() ? "4.1 core" : "compatibility",
                 e->GetError());
        return err = kCGLBadMatch, nullptr;
    }
    auto* c = new Context;
    c->pf = pf;
    pf->refs.fetch_add(1, std::memory_order_relaxed);
    c->config = cfg;
    c->egl_context = ctx;
    MLR_LOGI(kTag, "Context %p: %s%s", static_cast<void*>(c), pf->core() ? "4.1 core" : "compatibility",
             share ? ", sharing objects with another" : "");
    err = kCGLNoError;
    return c;
}

void destroy_presenter(Context* c);
Context* cgl_retain_context(Context* c);

// The last reference: a context current on a thread holds one, so it is current nowhere.
void release_context(Context* c) {
    if (!c || c->refs.fetch_sub(1, std::memory_order_acq_rel) != 1) return;
    const Egl* e = egl();
    destroy_presenter(c);
    if (c->pbuffer) e->DestroySurface(e->dpy, c->pbuffer);
    e->DestroyContext(e->dpy, c->egl_context);
    release_pixel_format(c->pf);
    delete c;
}

// The view's size in pixels; 0 x 0 without a view.
void view_size(void* view, uint32_t& w, uint32_t& h) {
    w = h = 0;
    if (!view) return;
    const NSRect r = msg<NSRect>(view, "bounds");
    void* window = msg(view, "window");
    const double scale = window ? msg<double>(window, "backingScaleFactor") : 1.0;
    w = static_cast<uint32_t>(std::max(1.0, r.w * (scale > 0.0 ? scale : 1.0)));
    h = static_cast<uint32_t>(std::max(1.0, r.h * (scale > 0.0 ? scale : 1.0)));
}

// Framebuffer 0 for the view's size: a new pbuffer. Caller holds c->mtx.
bool make_drawable_locked(Context* c) {
    const Egl* e = egl();
    uint32_t w = 0, h = 0;
    view_size(c->view, w, h);
    if (w == 0 || h == 0) return false;
    if ((c->pbuffer || c->failed_w) && w == (c->pbuffer ? c->width : c->failed_w) &&
        h == (c->pbuffer ? c->height : c->failed_h)) {
        return c->pbuffer != nullptr;
    }
    auto create = [&](bool srgb) {
        std::vector<EGLint> attrs = {EGL_WIDTH, static_cast<EGLint>(w), EGL_HEIGHT, static_cast<EGLint>(h)};
        if (srgb) attrs.insert(attrs.end(), {EGL_GL_COLORSPACE, EGL_GL_COLORSPACE_SRGB});
        attrs.push_back(EGL_NONE);
        return e->CreatePbufferSurface(e->dpy, c->config, attrs.data());
    };
    // A Mac's framebuffer 0 is sRGB-capable: GL_FRAMEBUFFER_SRGB encodes into it (LOVE's gamma-correct mode).
    EGLSurface s = e->colorspace ? create(true) : nullptr;
    const bool srgb = s != nullptr;
    if (!s) s = create(false);
    if (!s) {
        MLR_LOGE(kTag, "Context %p: no %ux%u pbuffer (EGL error 0x%x)", static_cast<void*>(c), w, h, e->GetError());
        c->failed_w = w;
        c->failed_h = h;
        return false;
    }
    c->failed_w = c->failed_h = 0;
    // The old one stays alive while current; EGL destroys it once it is no longer.
    if (c->pbuffer) e->DestroySurface(e->dpy, c->pbuffer);
    c->pbuffer = s;
    c->width = w;
    c->height = h;
    ++c->drawable_serial;
    MLR_LOGI(kTag, "Context %p: framebuffer 0 is %ux%u%s", static_cast<void*>(c), w, h,
             srgb ? ", sRGB-capable" : (e->colorspace ? ", not sRGB-capable (the config refuses)" : ""));
    return true;
}

// Makes `c` (or none) current on this thread. A context current on another thread stays there: macOS lets two threads
// have one context current (CGLLockContext keeps them apart), EGL does not.
CGLError make_current(Context* c) {
    Context* old = t_current;
    if (!c && !old) return kCGLNoError;  // without making EGL's display: a Metal game may clear the current context
    const Egl* e = egl();
    EGLSurface surface = nullptr;
    if (c) {
        std::lock_guard lock(c->mtx);
        if (c->bound && !pthread_equal(c->bound_thread, pthread_self())) {
            static std::atomic<uint32_t> s_logged{0};
            if (s_logged.fetch_add(1, std::memory_order_relaxed) < 16) {
                MLR_LOGE(kTag, "Context %p made current on a second thread while current on another: refused",
                         static_cast<void*>(c));
            }
            return kCGLBadContext;
        }
        surface = c->pbuffer;
        if (old == c && c->bound_surface == surface) return kCGLNoError;
    }
    if (!e->MakeCurrent(e->dpy, surface, surface, c ? c->egl_context : nullptr)) {
        MLR_LOGE(kTag, "eglMakeCurrent(%p) failed: EGL error 0x%x", static_cast<void*>(c), e->GetError());
        return kCGLBadContext;
    }
    if (old && old != c) {
        std::lock_guard lock(old->mtx);
        old->bound = false;
        old->bound_surface = nullptr;
    }
    if (c) {
        std::lock_guard lock(c->mtx);
        c->bound = true;
        c->bound_thread = pthread_self();
        c->bound_surface = surface;
        pthread_setspecific(g_thread_key, c);
    } else {
        pthread_setspecific(g_thread_key, nullptr);
    }
    t_current = c;
    // The thread holds a reference to its current context, as on macOS.
    if (c != old) {
        if (c) c->refs.fetch_add(1, std::memory_order_relaxed);
        release_context(old);
    }
    return kCGLNoError;
}

// A thread ends with a context current: it is released, as macOS does.
void thread_exit(void* p) {
    auto* c = static_cast<Context*>(p);
    t_current = nullptr;  // nothing is current from here: the last release must not delete GL objects
    const Egl* e = egl();
    if (!c || !e) return;
    e->MakeCurrent(e->dpy, nullptr, nullptr, nullptr);
    e->ReleaseThread();
    {
        std::lock_guard lock(c->mtx);
        c->bound = false;
        c->bound_surface = nullptr;
    }
    release_context(c);  // the thread's reference
}

void set_view(Context* c, void* view) {
    bool rebind = false;
    {
        std::lock_guard lock(c->mtx);
        // By address: a view freed without clearDrawable and replaced at the same address is not seen as new.
        if (c->view == view && c->pbuffer) return;
        c->view = view;
        ++c->drawable_serial;
        if (view) make_drawable_locked(c);
        rebind = c->bound && pthread_equal(c->bound_thread, pthread_self());
    }
    MLR_LOGI(kTag, "Context %p: view %p", static_cast<void*>(c), view);
    // Current here: framebuffer 0 is the new pbuffer from now on. Current on another thread: from its next
    // makeCurrent or flush there.
    if (rebind) make_current(c);
}

// --- present ----------------------------------------------------------------------------------------------------------

template <typename F>
F vkd(const char* name) {
    return reinterpret_cast<F>(metal::vk_direct_function(name));
}

void destroy_presenter(Context* c) {
    Presenter& p = c->present;
    const Egl* e = egl();
    if (e && t_current == c) {
        for (uint32_t i = 0; i < p.count; ++i) {
            if (p.framebuffers[i]) e->DeleteFramebuffers(1, &p.framebuffers[i]);
            if (p.textures[i]) e->DeleteTextures(1, &p.textures[i]);
        }
    }
    for (uint32_t i = 0; e && i < p.count; ++i) {
        if (p.images[i]) e->DestroyImage(e->dpy, p.images[i]);
    }
    if (p.swapchain) vkd<PFN_vkDestroySwapchainKHR>("vkDestroySwapchainKHR")(g_vk->device(), p.swapchain, nullptr);
    if (p.surface) vkd<PFN_vkDestroySurfaceKHR>("vkDestroySurfaceKHR")(g_vk->instance(), p.surface, nullptr);
    if (p.fence) vkDestroyFence(g_vk->device(), p.fence, nullptr);
    p = Presenter{};
}

GLuint new_name(Context* c, void (*gen)(GLsizei, GLuint*)) {
    // Compatibility contexts: names of our own, far above the game's (a compatibility game may bind names it never
    // generated), one sequence for all contexts as a share group's objects are shared.
    static std::atomic<GLuint> s_next_name{0x7FFF0000};
    if (!c->pf->core()) return s_next_name.fetch_add(1, std::memory_order_relaxed);
    GLuint n = 0;
    gen(1, &n);
    return n;
}

// The swapchain on the view's layer and, for each of its images, a texture and framebuffer of the host GL over the
// image's dma-buf. On the thread that has `c` current.
bool make_presenter(Context* c, void* view, uint32_t w, uint32_t h, uint32_t serial) {
    Presenter& p = c->present;
    if (p.swapchain) return true;
    if (p.failed) return false;
    const Egl* e = egl();
    if (!view || w == 0 || h == 0) return false;
    auto fail = [&](const char* why) {
        MLR_LOGE(kTag, "Context %p: frames cannot be shown at %ux%u: %s", static_cast<void*>(c), w, h, why);
        destroy_presenter(c);
        p.failed = true;
        p.serial = serial;
        return false;
    };
    if (!g_vk || !g_vk->dma_buf_export()) return fail("the Vulkan device has no dma-buf export");
    if (!e->dma_buf) return fail("the host EGL has no dma-buf import");

    // The view draws through a CAMetalLayer of its own, as an MTKView does.
    void* layer = msg(view, "layer");
    if (!layer || !objc::lookup_class("CAMetalLayer") ||
        !msg<bool>(layer, "isKindOfClass:", static_cast<void*>(objc::lookup_class("CAMetalLayer")))) {
        layer = msg(objc::lookup_class("CAMetalLayer"), "layer");
        msg<void>(view, "setWantsLayer:", true);
        msg<void>(view, "setLayer:", layer);
    }
    msg<void>(layer, "setPixelFormat:", uint64_t{70});  // MTLPixelFormatRGBA8Unorm
    msg<void>(layer, "setDrawableSize:", CGSize{static_cast<double>(w), static_cast<double>(h)});

    struct {
        VkStructureType sType;
        const void* pNext;
        VkFlags flags;
        const void* layer;
    } sci{static_cast<VkStructureType>(1000217000) /* VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT */, nullptr, 0,
          layer};
    using CreateSurface = VkResult (*)(VkInstance, const void*, const VkAllocationCallbacks*, VkSurfaceKHR*);
    if (vkd<CreateSurface>("vkCreateMetalSurfaceEXT")(g_vk->instance(), &sci, nullptr, &p.surface) != VK_SUCCESS) {
        return fail("no surface on the view's layer");
    }
    metal::SwapchainDmaBuf dmabuf;
    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.pNext = &dmabuf;
    ci.surface = p.surface;
    ci.minImageCount = 3;
    ci.imageFormat = VK_FORMAT_R8G8B8A8_UNORM;
    ci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    ci.imageExtent = {w, h};
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ci.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;  // the player's setting decides (vk_direct)
    ci.clipped = VK_TRUE;
    if (vkd<PFN_vkCreateSwapchainKHR>("vkCreateSwapchainKHR")(g_vk->device(), &ci, nullptr, &p.swapchain) != VK_SUCCESS) {
        return fail("no dma-buf swapchain");
    }
    vkd<PFN_vkGetSwapchainImagesKHR>("vkGetSwapchainImagesKHR")(g_vk->device(), p.swapchain, &p.count, nullptr);
    p.count = std::min<uint32_t>(p.count, 3);
    p.serial = serial;

    GLint old_tex = 0, old_unit = 0, old_draw = 0;
    e->GetIntegerv(GL_ACTIVE_TEXTURE, &old_unit);
    e->ActiveTexture(GL_TEXTURE0);
    e->GetIntegerv(GL_TEXTURE_BINDING_2D, &old_tex);
    e->GetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &old_draw);
    bool ok = true;
    for (uint32_t i = 0; ok && i < p.count; ++i) {
        vk::VkContext::DmaBuf buf;
        if (!metal::vk_direct_dmabuf(p.swapchain, i, buf)) {
            ok = false;
            break;
        }
        const intptr_t attrs[] = {EGL_WIDTH, static_cast<intptr_t>(w), EGL_HEIGHT, static_cast<intptr_t>(h),
                                  EGL_LINUX_DRM_FOURCC_EXT, kDrmFormatAbgr8888, EGL_DMA_BUF_PLANE0_FD_EXT, buf.fd,
                                  EGL_DMA_BUF_PLANE0_OFFSET_EXT, static_cast<intptr_t>(buf.offset),
                                  EGL_DMA_BUF_PLANE0_PITCH_EXT, static_cast<intptr_t>(buf.pitch),
                                  EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, 0, EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, 0,
                                  EGL_NONE};
        p.images[i] = e->CreateImage(e->dpy, nullptr, EGL_LINUX_DMA_BUF_EXT, nullptr, attrs);
        if (!p.images[i]) {
            MLR_LOGE(kTag, "eglCreateImage of a %ux%u dma-buf (pitch %llu) failed: EGL error 0x%x", w, h,
                     static_cast<unsigned long long>(buf.pitch), e->GetError());
            ok = false;
            break;
        }
        p.textures[i] = new_name(c, e->GenTextures);
        e->BindTexture(GL_TEXTURE_2D, p.textures[i]);
        e->EGLImageTargetTexture2DOES(GL_TEXTURE_2D, p.images[i]);
        p.framebuffers[i] = new_name(c, e->GenFramebuffers);
        e->BindFramebuffer(GL_DRAW_FRAMEBUFFER, p.framebuffers[i]);
        e->FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, p.textures[i], 0);
        if (e->CheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            MLR_LOGE(kTag, "The framebuffer over a swapchain image is incomplete");
            ok = false;
        }
    }
    e->BindTexture(GL_TEXTURE_2D, static_cast<GLuint>(old_tex));
    e->ActiveTexture(static_cast<GLenum>(old_unit));
    e->BindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(old_draw));
    if (!ok) return fail("the swapchain images could not be imported into the host GL");

    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence(g_vk->device(), &fci, nullptr, &p.fence) != VK_SUCCESS) return fail("no fence");
    MLR_LOGI(kTag, "Context %p: frames go to a %u-image swapchain %ux%u on the layer %p of view %p",
             static_cast<void*>(c), p.count, w, h, layer, view);
    return true;
}

// Framebuffer 0 into the next swapchain image, then the present. On the thread that has `c` current.
void present(Context* c) {
    const Egl* e = egl();
    EGLSurface pbuffer = nullptr;
    void* view = nullptr;
    uint32_t width = 0, height = 0, serial = 0;
    {
        // A new view or view size: a new pbuffer, and below a new swapchain.
        std::lock_guard lock(c->mtx);
        if (c->view) make_drawable_locked(c);
        view = c->view;
        pbuffer = c->pbuffer;
        width = c->width;
        height = c->height;
        serial = c->drawable_serial;
    }
    if (c->bound_surface != pbuffer) make_current(c);
    Presenter& p = c->present;
    if (p.serial != serial) destroy_presenter(c);
    if (!make_presenter(c, view, width, height, serial)) {
        e->Flush();
        return;
    }
    const VkDevice dev = g_vk->device();
    uint32_t idx = 0;
    const VkResult ar =
        vkd<PFN_vkAcquireNextImageKHR>("vkAcquireNextImageKHR")(dev, p.swapchain, UINT64_MAX, VK_NULL_HANDLE, p.fence, &idx);
    if (ar != VK_SUCCESS && ar != VK_SUBOPTIMAL_KHR) {
        MLR_LOGW(kTag, "Context %p: acquire failed (VkResult %d): a new swapchain", static_cast<void*>(c),
                 static_cast<int>(ar));
        destroy_presenter(c);
        return;
    }
    // The image is free once the copy of the frame it held before is done.
    vkWaitForFences(dev, 1, &p.fence, VK_TRUE, UINT64_MAX);
    vkResetFences(dev, 1, &p.fence);

    // The blit sees only the pixel ownership and scissor tests and sRGB encoding (and rasterizer discard): the game's
    // state of those, its framebuffer bindings and framebuffer 0's read buffer are put back after it.
    GLint read_fb = 0, draw_fb = 0, read_buffer = 0;
    e->GetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_fb);
    e->GetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw_fb);
    const bool scissor = e->IsEnabled(GL_SCISSOR_TEST);
    const bool srgb = e->IsEnabled(GL_FRAMEBUFFER_SRGB);
    const bool discard = e->IsEnabled(GL_RASTERIZER_DISCARD);
    e->BindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    e->GetIntegerv(GL_READ_BUFFER, &read_buffer);
    e->ReadBuffer(GL_BACK);
    e->BindFramebuffer(GL_DRAW_FRAMEBUFFER, p.framebuffers[idx]);
    if (scissor) e->Disable(GL_SCISSOR_TEST);
    if (srgb) e->Disable(GL_FRAMEBUFFER_SRGB);
    if (discard) e->Disable(GL_RASTERIZER_DISCARD);
    // GL's rows go up from the bottom, the image's down from the top.
    e->BlitFramebuffer(0, 0, static_cast<GLint>(width), static_cast<GLint>(height), 0,
                       static_cast<GLint>(height), static_cast<GLint>(width), 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    if (discard) e->Enable(GL_RASTERIZER_DISCARD);
    if (srgb) e->Enable(GL_FRAMEBUFFER_SRGB);
    if (scissor) e->Enable(GL_SCISSOR_TEST);
    e->ReadBuffer(static_cast<GLenum>(read_buffer));
    e->BindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(read_fb));
    e->BindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(draw_fb));
    // The image is complete before the present reads it.
    e->Finish();

    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.swapchainCount = 1;
    pi.pSwapchains = &p.swapchain;
    pi.pImageIndices = &idx;
    const VkResult pr = vkd<PFN_vkQueuePresentKHR>("vkQueuePresentKHR")(g_vk->graphics_queue(), &pi);
    static std::atomic<uint32_t> s_frames{0};
    const uint32_t n = s_frames.fetch_add(1, std::memory_order_relaxed);
    if (n < 3 || pr < 0) {
        MLR_LOGI(kTag, "Context %p: frame %u presented (image %u, VkResult %d)", static_cast<void*>(c), n, idx,
                 static_cast<int>(pr));
    }
}

void flush(Context* c) {
    if (!c) return;
    if (t_current == c) {
        present(c);
        return;
    }
    // Not current here: current for the flush if no thread has it, as macOS allows.
    // The thread's reference to `old` is dropped while `c` is current: hold one so it can be made current again.
    Context* old = cgl_retain_context(t_current);
    if (make_current(c) == kCGLNoError) {
        present(c);
        make_current(old);
    }
    release_context(old);
}

// --- CGL --------------------------------------------------------------------------------------------------------------

CGLError cgl_choose_pixel_format(const int32_t* attrs, PixelFormat** pix, int32_t* npix) {
    if (!pix) return kCGLBadAttribute;
    *pix = new_pixel_format(attrs);
    if (npix) *npix = 1;
    return kCGLNoError;
}
CGLError cgl_destroy_pixel_format(PixelFormat* pf) {
    release_pixel_format(pf);
    return kCGLNoError;
}
PixelFormat* cgl_retain_pixel_format(PixelFormat* pf) {
    if (pf) pf->refs.fetch_add(1, std::memory_order_relaxed);
    return pf;
}
void cgl_release_pixel_format(PixelFormat* pf) { release_pixel_format(pf); }
uint32_t cgl_get_pixel_format_retain_count(PixelFormat* pf) {
    return pf ? static_cast<uint32_t>(pf->refs.load(std::memory_order_relaxed)) : 0;
}
CGLError cgl_describe_pixel_format(PixelFormat* pf, int32_t, int32_t attr, int32_t* value) {
    if (!pf) return kCGLBadPixelFormat;
    if (!value) return kCGLBadValue;
    *value = describe(pf, attr);
    return kCGLNoError;
}
CGLError cgl_create_context(PixelFormat* pf, Context* share, Context** out) {
    if (!out) return kCGLBadValue;
    *out = nullptr;
    if (!pf) return kCGLBadPixelFormat;
    CGLError err = kCGLNoError;
    *out = new_context(pf, share, err);
    return err;
}
CGLError cgl_destroy_context(Context* c) {
    release_context(c);
    return kCGLNoError;
}
Context* cgl_retain_context(Context* c) {
    if (c) c->refs.fetch_add(1, std::memory_order_relaxed);
    return c;
}
void cgl_release_context(Context* c) { release_context(c); }
uint32_t cgl_get_context_retain_count(Context* c) {
    return c ? static_cast<uint32_t>(c->refs.load(std::memory_order_relaxed)) : 0;
}
PixelFormat* cgl_get_pixel_format(Context* c) { return c ? c->pf : nullptr; }
CGLError cgl_set_current_context(Context* c) { return make_current(c); }
Context* cgl_get_current_context() { return t_current; }
CGLError cgl_flush_drawable(Context* c) {
    if (!c) return kCGLBadContext;
    flush(c);
    return kCGLNoError;
}
CGLError cgl_lock_context(Context* c) {
    if (!c) return kCGLBadContext;
    c->game_lock.lock();
    return kCGLNoError;
}
CGLError cgl_unlock_context(Context* c) {
    if (!c) return kCGLBadContext;
    c->game_lock.unlock();
    return kCGLNoError;
}
CGLError cgl_set_parameter(Context* c, int32_t param, const int32_t* v) {
    if (!c) return kCGLBadContext;
    if (!v) return kCGLBadValue;
    std::lock_guard lock(c->mtx);
    switch (param) {
    case kCpSwapInterval: c->swap_interval = v[0]; break;  // the player's setting decides the pacing
    case kCpSurfaceOpacity: c->opacity = v[0]; break;
    default: break;
    }
    return kCGLNoError;
}
CGLError cgl_get_parameter(Context* c, int32_t param, int32_t* v) {
    if (!c) return kCGLBadContext;
    if (!v) return kCGLBadValue;
    std::lock_guard lock(c->mtx);
    switch (param) {
    case kCpSwapInterval: v[0] = c->swap_interval; break;
    case kCpSurfaceOpacity: v[0] = c->opacity; break;
    case kCpSurfaceBackingSize: v[0] = static_cast<int32_t>(c->width); v[1] = static_cast<int32_t>(c->height); break;
    case kCpCurrentRendererID: v[0] = kRendererId; break;
    case kCpGpuVertexProcessing: case kCpGpuFragmentProcessing: v[0] = 1; break;
    case kCpHasDrawable: v[0] = c->view ? 1 : 0; break;
    default: v[0] = 0; break;
    }
    return kCGLNoError;
}
CGLError cgl_enable(Context* c, int32_t) { return c ? kCGLNoError : kCGLBadContext; }
CGLError cgl_disable(Context* c, int32_t) { return c ? kCGLNoError : kCGLBadContext; }
CGLError cgl_is_enabled(Context* c, int32_t, int32_t* enable) {
    if (!c) return kCGLBadContext;
    if (enable) *enable = 0;
    return kCGLNoError;
}
CGLError cgl_update_context(Context* c) { return c ? kCGLNoError : kCGLBadContext; }
CGLError cgl_clear_drawable(Context* c) {
    if (!c) return kCGLBadContext;
    set_view(c, nullptr);
    return kCGLNoError;
}
CGLError cgl_set_virtual_screen(Context* c, int32_t) { return c ? kCGLNoError : kCGLBadContext; }
CGLError cgl_get_virtual_screen(Context* c, int32_t* screen) {
    if (!c) return kCGLBadContext;
    if (screen) *screen = 0;
    return kCGLNoError;
}
void cgl_get_version(int32_t* major, int32_t* minor) {
    if (major) *major = 1;
    if (minor) *minor = 2;
}
const char* cgl_error_string(CGLError err) {
    switch (err) {
    case kCGLNoError: return "no error";
    case kCGLBadAttribute: return "invalid pixel format attribute";
    case kCGLBadProperty: return "invalid renderer property";
    case kCGLBadPixelFormat: return "invalid pixel format object";
    case kCGLBadContext: return "invalid context object";
    case kCGLBadDrawable: return "invalid drawable";
    case kCGLBadState: return "invalid context state";
    case kCGLBadValue: return "invalid numerical value";
    case kCGLBadMatch: return "invalid share context";
    case kCGLBadAlloc: return "invalid memory allocation";
    default: return "unknown error";
    }
}
void* cgl_get_share_group(Context* c) { return c ? c->egl_context : nullptr; }
CGLError cgl_set_option(int32_t, int32_t) { return kCGLNoError; }
CGLError cgl_get_option(int32_t, int32_t* v) {
    if (v) *v = 0;
    return kCGLNoError;
}

// One renderer: the host GPU, accelerated.
int g_renderer_info;
CGLError cgl_query_renderer_info(uint32_t, void** rend, int32_t* n) {
    if (rend) *rend = &g_renderer_info;
    if (n) *n = 1;
    return kCGLNoError;
}
CGLError cgl_describe_renderer(void* rend, int32_t index, int32_t prop, int32_t* v) {
    if (rend != &g_renderer_info || index != 0) return kCGLBadValue;
    if (!v) return kCGLBadValue;
    switch (prop) {
    case 70: *v = kRendererId; break;                                    // kCGLRPRendererID
    case 73: case 83: case 129: *v = 1; break;                           // Accelerated, Compliant, Online
    case 84: *v = 1; break;                                              // DisplayMask
    case 131: case 132: *v = 4096; break;                                // Video / texture memory, MB
    case 133: *v = 4; break;                                             // MajorGLVersion
    case 128: *v = 1; break;                                             // RendererCount
    default: *v = 0; break;
    }
    return kCGLNoError;
}
CGLError cgl_destroy_renderer_info(void*) { return kCGLNoError; }

// --- NSOpenGLPixelFormat / NSOpenGLContext ---------------------------------------------------------------------------
// The objects' state lives in side tables, keyed by the object: a game subclasses NSOpenGLContext (SDL's
// SDLOpenGLContext) and its own instance variables follow NSObject's.

PixelFormat* ns_format(const void* obj) {
    std::lock_guard lock(g_tables_mtx);
    const auto it = g_ns_formats.find(obj);
    return it != g_ns_formats.end() ? it->second : nullptr;
}
Context* ns_context(const void* obj) {
    std::lock_guard lock(g_tables_mtx);
    const auto it = g_ns_contexts.find(obj);
    return it != g_ns_contexts.end() ? it->second : nullptr;
}

void forget_format(objc::ObjcObject* obj) {
    PixelFormat* pf = nullptr;
    {
        std::lock_guard lock(g_tables_mtx);
        const auto it = g_ns_formats.find(obj);
        if (it == g_ns_formats.end()) return;
        pf = it->second;
        g_ns_formats.erase(it);
    }
    release_pixel_format(pf);
}
void forget_context(objc::ObjcObject* obj) {
    Context* c = nullptr;
    {
        std::lock_guard lock(g_tables_mtx);
        const auto it = g_ns_contexts.find(obj);
        if (it == g_ns_contexts.end()) return;
        c = it->second;
        g_ns_contexts.erase(it);
    }
    {
        std::lock_guard lock(c->mtx);
        if (c->ns == obj) c->ns = nullptr;  // still current somewhere: +currentContext no longer answers it
    }
    release_context(c);
}

void* ns_format_init(objc::ObjcObject* self, PixelFormat* pf) {
    if (!self || !pf) return nullptr;
    {
        std::lock_guard lock(g_tables_mtx);
        g_ns_formats[self] = pf;
    }
    objc::set_object_dtor(self, forget_format);
    return self;
}

void* ns_context_init(objc::ObjcObject* self, Context* c) {
    if (!self) {
        release_context(c);
        return nullptr;
    }
    if (!c) {
        objc::release_object(self);
        return nullptr;
    }
    c->ns = self;
    {
        std::lock_guard lock(g_tables_mtx);
        g_ns_contexts[self] = c;
    }
    objc::set_object_dtor(self, forget_context);
    return self;
}

void register_classes() {
    using objc::ObjcObject;
    using objc::SEL;
    objc::ObjcClass* nsobject = objc::lookup_class("NSObject");
    objc::ObjcClass* fmt = objc::register_class("NSOpenGLPixelFormat", nsobject);
    objc::register_method(fmt, "initWithAttributes:", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL, const int32_t* a) {
        return ns_format_init(self, new_pixel_format(a));
    }));
    objc::register_method(fmt, "initWithCGLPixelFormatObj:", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL, PixelFormat* pf) {
        return ns_format_init(self, cgl_retain_pixel_format(pf));
    }));
    objc::register_method(fmt, "CGLPixelFormatObj", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL) -> void* {
        return ns_format(self);
    }));
    objc::register_method(fmt, "numberOfVirtualScreens", reinterpret_cast<objc::IMP>(+[](ObjcObject*, SEL) -> int32_t {
        return 1;
    }));
    objc::register_method(fmt, "getValues:forAttribute:forVirtualScreen:",
                          reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL, int32_t* v, uint32_t attr, int32_t) {
                              const PixelFormat* pf = ns_format(self);
                              if (v) *v = pf ? describe(pf, static_cast<int32_t>(attr)) : 0;
                          }));

    objc::ObjcClass* ctx = objc::register_class("NSOpenGLContext", nsobject);
    objc::register_method(ctx, "initWithFormat:shareContext:",
                          reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL, void* format, void* share) -> void* {
                              PixelFormat* pf = ns_format(format);
                              CGLError err = kCGLBadPixelFormat;
                              Context* c = pf ? new_context(pf, ns_context(share), err) : nullptr;
                              return ns_context_init(self, c);
                          }));
    objc::register_method(ctx, "initWithCGLContextObj:", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL, Context* c) {
        return ns_context_init(self, cgl_retain_context(c));
    }));
    objc::register_method(ctx, "CGLContextObj", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL) -> void* {
        return ns_context(self);
    }));
    objc::register_method(ctx, "pixelFormat", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL) -> void* {
        Context* c = ns_context(self);
        if (!c) return nullptr;
        void* f = msg(objc::lookup_class("NSOpenGLPixelFormat"), "alloc");
        f = msg(f, "initWithCGLPixelFormatObj:", static_cast<void*>(c->pf));
        return f ? objc::autorelease_object(static_cast<ObjcObject*>(f)) : nullptr;
    }));
    objc::register_method(ctx, "makeCurrentContext", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL) {
        make_current(ns_context(self));
    }));
    objc::register_class_method(ctx, "currentContext", reinterpret_cast<objc::IMP>(+[](ObjcObject*, SEL) -> void* {
        return t_current ? t_current->ns : nullptr;
    }));
    objc::register_class_method(ctx, "clearCurrentContext", reinterpret_cast<objc::IMP>(+[](ObjcObject*, SEL) {
        make_current(nullptr);
    }));
    objc::register_method(ctx, "flushBuffer", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL) {
        flush(ns_context(self));
    }));
    objc::register_method(ctx, "setView:", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL, void* view) {
        if (Context* c = ns_context(self)) set_view(c, view);
    }));
    objc::register_method(ctx, "view", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL) -> void* {
        Context* c = ns_context(self);
        if (!c) return nullptr;
        std::lock_guard lock(c->mtx);
        return c->view;
    }));
    objc::register_method(ctx, "clearDrawable", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL) {
        if (Context* c = ns_context(self)) set_view(c, nullptr);
    }));
    // The view's size is followed at each flush.
    objc::register_method(ctx, "update", reinterpret_cast<objc::IMP>(+[](ObjcObject*, SEL) {}));
    objc::register_method(ctx, "setValues:forParameter:",
                          reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL, const int32_t* v, int64_t param) {
                              cgl_set_parameter(ns_context(self), static_cast<int32_t>(param), v);
                          }));
    objc::register_method(ctx, "getValues:forParameter:",
                          reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL, int32_t* v, int64_t param) {
                              cgl_get_parameter(ns_context(self), static_cast<int32_t>(param), v);
                          }));
    objc::register_method(ctx, "currentVirtualScreen", reinterpret_cast<objc::IMP>(+[](ObjcObject*, SEL) -> int32_t {
        return 0;
    }));
    objc::register_method(ctx, "setCurrentVirtualScreen:", reinterpret_cast<objc::IMP>(+[](ObjcObject*, SEL, int32_t) {}));

    // NSOpenGLView: an NSView with a pixel format and a context of its own, made at the first -openGLContext. A game's
    // GL view class names it as its superclass (Godot's content view) and gets the rest of NSView from it.
    static objc::ObjcClass* const nsview = objc::lookup_class("NSView");
    if (!nsview) {
        MLR_LOGE(kTag, "No NSView class: NSOpenGLView is not registered");
        return;
    }
    objc::ObjcClass* view = objc::register_class("NSOpenGLView", nsview);
    // The view's state, made (with its cleanup) at its first use, however the view was initialized. Caller holds
    // g_tables_mtx.
    static GlView& (*const state_locked)(ObjcObject*) = +[](ObjcObject* self) -> GlView& {
        const auto [it, made] = g_gl_views.try_emplace(self);
        if (made) {
            objc::set_object_dtor(self, +[](ObjcObject* o) {
                GlView v;
                {
                    std::lock_guard lock(g_tables_mtx);
                    const auto at = g_gl_views.find(o);
                    if (at == g_gl_views.end()) return;
                    v = at->second;
                    g_gl_views.erase(at);
                }
                if (v.context) {
                    msg<void>(v.context, "clearDrawable");
                    objc::release_object(static_cast<ObjcObject*>(v.context));
                }
                if (v.format) objc::release_object(static_cast<ObjcObject*>(v.format));
            });
        }
        return it->second;
    };
    static void* (*const get)(ObjcObject*, void* GlView::*) = +[](ObjcObject* self, void* GlView::*field) -> void* {
        std::lock_guard lock(g_tables_mtx);
        const auto it = g_gl_views.find(self);
        return it == g_gl_views.end() ? nullptr : it->second.*field;
    };
    // Retains `value` in place of the field's object, which is released.
    static void (*const set)(ObjcObject*, void* GlView::*, void*) = +[](ObjcObject* self, void* GlView::*field, void* value) {
        if (value) objc::retain_object(static_cast<ObjcObject*>(value));
        void* old = nullptr;
        {
            std::lock_guard lock(g_tables_mtx);
            old = std::exchange(state_locked(self).*field, value);
        }
        if (old) objc::release_object(static_cast<ObjcObject*>(old));
    };
    objc::register_class_method(view, "defaultPixelFormat", reinterpret_cast<objc::IMP>(+[](ObjcObject*, SEL) -> void* {
        static const int32_t kNone[] = {0};
        void* f = msg(msg(objc::lookup_class("NSOpenGLPixelFormat"), "alloc"), "initWithAttributes:", kNone);
        return f ? objc::autorelease_object(static_cast<ObjcObject*>(f)) : nullptr;
    }));
    objc::register_method(view, "initWithFrame:pixelFormat:",
                          reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL, NSRect frame, void* format) -> void* {
                              self = static_cast<ObjcObject*>(msg_super(nsview, self, "initWithFrame:", frame));
                              if (self) set(self, &GlView::format, format);
                              return self;
                          }));
    objc::register_method(view, "pixelFormat", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL) -> void* {
        return get(self, &GlView::format);
    }));
    objc::register_method(view, "setPixelFormat:", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL, void* format) {
        set(self, &GlView::format, format);
    }));
    objc::register_method(view, "openGLContext", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL) -> void* {
        if (void* c = get(self, &GlView::context)) return c;
        void* format = get(self, &GlView::format);
        if (!format) format = msg(const_cast<objc::ObjcClass*>(objc::object_class(self)), "defaultPixelFormat");
        void* c = msg(msg(objc::lookup_class("NSOpenGLContext"), "alloc"), "initWithFormat:shareContext:", format,
                      static_cast<void*>(nullptr));
        if (!c) return nullptr;
        set(self, &GlView::context, c);
        objc::release_object(static_cast<ObjcObject*>(c));  // the view's reference is the one `set` took
        msg<void>(c, "setView:", static_cast<void*>(self));
        msg<void>(c, "makeCurrentContext");
        msg<void>(self, "prepareOpenGL");
        return c;
    }));
    objc::register_method(view, "setOpenGLContext:", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL, void* c) {
        void* old = get(self, &GlView::context);
        if (old == c) return;
        if (old) msg<void>(old, "clearDrawable");
        if (c) msg<void>(c, "setView:", static_cast<void*>(self));
        set(self, &GlView::context, c);
    }));
    objc::register_method(view, "clearGLContext", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL) {
        if (void* c = get(self, &GlView::context)) msg<void>(c, "clearDrawable");
        set(self, &GlView::context, nullptr);
    }));
    for (const char* s : {"prepareOpenGL", "reshape"}) objc::register_method(view, s, reinterpret_cast<objc::IMP>(+[](ObjcObject*, SEL) {}));
    objc::register_method(view, "update", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL) {
        if (void* c = get(self, &GlView::context)) msg<void>(c, "update");
    }));
    objc::register_method(view, "wantsBestResolutionOpenGLSurface", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL) -> bool {
        std::lock_guard lock(g_tables_mtx);
        const auto it = g_gl_views.find(self);
        return it != g_gl_views.end() && it->second.best_resolution;
    }));
    objc::register_method(view, "setWantsBestResolutionOpenGLSurface:", reinterpret_cast<objc::IMP>(+[](ObjcObject* self, SEL, bool on) {
        std::lock_guard lock(g_tables_mtx);
        state_locked(self).best_resolution = on;
    }));
}

}  // namespace

CurrentProfile current_profile() {
    if (!t_current) return CurrentProfile::kNone;
    return t_current->pf->core() ? CurrentProfile::kCore : CurrentProfile::kLegacy;
}

void register_opengl_framework(loader::SymbolResolver& resolver, vk::VkContext* vk_ctx) {
    g_vk = vk_ctx;
    pthread_key_create(&g_thread_key, thread_exit);
    auto reg = [&](const char* name, auto fn) {
        resolver.register_host_library_symbol("OpenGL", name, reinterpret_cast<void*>(fn));
    };
    reg("_CGLChoosePixelFormat", &cgl_choose_pixel_format);
    reg("_CGLDestroyPixelFormat", &cgl_destroy_pixel_format);
    reg("_CGLRetainPixelFormat", &cgl_retain_pixel_format);
    reg("_CGLReleasePixelFormat", &cgl_release_pixel_format);
    reg("_CGLGetPixelFormatRetainCount", &cgl_get_pixel_format_retain_count);
    reg("_CGLDescribePixelFormat", &cgl_describe_pixel_format);
    reg("_CGLCreateContext", &cgl_create_context);
    reg("_CGLDestroyContext", &cgl_destroy_context);
    reg("_CGLRetainContext", &cgl_retain_context);
    reg("_CGLReleaseContext", &cgl_release_context);
    reg("_CGLGetContextRetainCount", &cgl_get_context_retain_count);
    reg("_CGLGetPixelFormat", &cgl_get_pixel_format);
    reg("_CGLSetCurrentContext", &cgl_set_current_context);
    reg("_CGLGetCurrentContext", &cgl_get_current_context);
    reg("_CGLFlushDrawable", &cgl_flush_drawable);
    reg("_CGLLockContext", &cgl_lock_context);
    reg("_CGLUnlockContext", &cgl_unlock_context);
    reg("_CGLSetParameter", &cgl_set_parameter);
    reg("_CGLGetParameter", &cgl_get_parameter);
    reg("_CGLEnable", &cgl_enable);
    reg("_CGLDisable", &cgl_disable);
    reg("_CGLIsEnabled", &cgl_is_enabled);
    reg("_CGLUpdateContext", &cgl_update_context);
    reg("_CGLClearDrawable", &cgl_clear_drawable);
    reg("_CGLSetVirtualScreen", &cgl_set_virtual_screen);
    reg("_CGLGetVirtualScreen", &cgl_get_virtual_screen);
    reg("_CGLGetVersion", &cgl_get_version);
    reg("_CGLErrorString", &cgl_error_string);
    reg("_CGLGetShareGroup", &cgl_get_share_group);
    reg("_CGLSetOption", &cgl_set_option);
    reg("_CGLGetOption", &cgl_get_option);
    reg("_CGLSetGlobalOption", &cgl_set_option);
    reg("_CGLGetGlobalOption", &cgl_get_option);
    reg("_CGLQueryRendererInfo", &cgl_query_renderer_info);
    reg("_CGLDescribeRenderer", &cgl_describe_renderer);
    reg("_CGLDestroyRendererInfo", &cgl_destroy_renderer_info);
    register_classes();
    resolver.set_lazy_provider(resolve_gl_import);
}

}  // namespace machlator::gfx::gl
