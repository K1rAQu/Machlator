// CGL, NSOpenGLPixelFormat, NSOpenGLContext and NSOpenGLView over the host's EGL, and the present of a context's frames.
//
// A pixel format is kept as its attributes. A context is an EGL context of the host GL: a legacy pixel format gets a
// compatibility context (a superset of the GL 2.1 macOS gives), a core one a 4.1 core context, as on a Mac. Its
// drawable (framebuffer 0) is an EGL pbuffer of its view's size, so the game's own framebuffer 0 calls work unchanged.
// flushBuffer / CGLFlushDrawable blits framebuffer 0 into an image of a swapchain on the view's CAMetalLayer, made by
// the same code as a Vulkan game's (metal_runtime_vk_direct.inl): the host GL draws into the image's memory (a dma-buf,
// or an opaque fd where the driver has no dma-bufs) or reads the frame back into it (gl_frames.hpp), and the acquire and
// present give the frame the window's pacing, overlay and statistics.

#include <fcntl.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../../core/logger.hpp"
#include "../../darwin/darwin_libsystem_ext.hpp"
#include "../../darwin/darwin_sync.hpp"
#include "../../frameworks/frameworks_core.hpp"
#include "../../objc/objc_runtime.hpp"
#include "../../x86/guest.hpp"
#include "../metal/metal_api.hpp"
#include "../metal/metal_runtime_program.hpp"
#include "gl_answers.hpp"
#include "gl_queries.hpp"
#include "gl_api.hpp"
#include "gl_frame_shot.hpp"
#include "gl_frames.hpp"
#include "gl_host.hpp"
#include "gl_selftest.hpp"
#include "gl_surface_texture.hpp"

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
constexpr int32_t kCeSurfaceBackingSize = 305;  // CGLContextEnable: kCpSurfaceBackingSize counts

// --- objects ----------------------------------------------------------------------------------------------------------

struct PixelFormat {
    std::atomic<int32_t> refs{1};
    std::vector<int32_t> attrs;  // as the game gave them (CGLDescribePixelFormat answers from them)
    int32_t profile = kProfileLegacy;
    int32_t color = 24, alpha = 0, depth = 0, stencil = 0, samples = 0;
    bool double_buffer = false;
    bool core() const { return profile != kProfileLegacy; }
};

// How framebuffer 0 gets into a swapchain image.
enum class FrameWay : uint8_t {
    kDmaBuf,    // a blit into a texture over the image's dma-buf
    kMemoryFd,  // a blit into a texture over the image's memory (an opaque fd)
    kReadBack,  // glReadPixels into the mapped image
};

struct Presenter {
    FrameWay way = FrameWay::kDmaBuf;
    LinearImage linear[3];  // kMemoryFd, kReadBack
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    uint32_t serial = 0;  // the context's drawable_serial it was made for (so for its view and size)
    uint32_t count = 0;
    EGLImage images[3] = {};
    GLuint textures[3] = {};
    GLuint framebuffers[3] = {};
    Stretch stretch;               // framebuffer 0 has another size than the view
    EGLContext made_in = nullptr;  // the context the framebuffers belong to
    VkSemaphore drawn[3] = {};     // by image: OpenGL is done with it (frame_drawn)
    bool waits_here = false;       // the driver cannot say so to the queue: this thread waits for the frame
    int last_fd = -1;              // the last frame's end, for the GPU time
    int64_t last_began_ns = 0, last_done_ns = 0;
    bool failed = false;  // logged once, not tried again until the drawable changes
};

// The contexts that share objects.
struct Group {
    std::atomic<int32_t> current{0};          // how many of them threads have current, helpers too
    std::atomic<const void*> last{nullptr};   // the last one that became current
    std::atomic<int64_t> changed_ns{0};       // when that was another one than before (turn_ns)
};

// The program's vertex arrays by its own names, and what each is in the EGL contexts that stand for its one context (gl_host.hpp).
// As long as one EGL context has made them all, the names are the host's and nothing is looked up.
struct Arrays {
    struct Here {
        EGLContext context;
        GLuint name;
    };
    std::mutex mtx;
    std::unordered_map<GLuint, std::vector<Here>> made;
    std::vector<Here> dead;                 // deleted while another EGL context was current
    std::atomic<EGLContext> only{nullptr};  // that one context; nullptr: no names yet, kGone: the table says
    std::atomic<GLuint> bound{0};           // what the program has bound last, on any thread
    GLuint next = 0x4000;                   // for a name that two hosts' have given
};

struct Context {
    std::atomic<int32_t> refs{1};
    PixelFormat* pf = nullptr;  // retained
    EGLConfig config = nullptr;
    std::atomic<EGLContext> egl_context{nullptr};  // changes hands in take_over
    std::shared_ptr<Group> group;      // one for all contexts that share objects (current_share_group)
    std::mutex game_lock;  // CGLLockContext: the game's own lock, nothing of the runtime takes it; lock_owner may take it again
    std::atomic<pthread_t> lock_owner{};  // the thread that has it; 0: none
    uint32_t lock_depth = 0;              // that thread's
    std::atomic<int32_t> helpers{0};  // threads that have it current through a helper (make_current)
    std::atomic<bool> shown{false};   // a frame was given to be shown
    std::mutex mtx;                  // the fields below
    void* view = nullptr;            // NSView (AppKit keeps no reference)
    std::atomic<EGLSurface> pbuffer{nullptr};
    uint32_t width = 0, height = 0;       // framebuffer 0's: the view's, or what the game has set
    uint32_t view_w = 0, view_h = 0;      // the view's, which the picture is shown over
    int32_t backing[2] = {};              // kCpSurfaceBackingSize; 0 x 0: never set
    bool backing_on = false;
    bool samples = false;                 // framebuffer 0 has several samples a pixel
    uint32_t failed_w = 0, failed_h = 0;  // the size no pbuffer could be made for (not tried again)
    uint32_t drawable_serial = 0;         // bumped by setView:, each new pbuffer and view size: the presenter is made again
    std::atomic<bool> bound{false};
    std::atomic<bool> with_main{false};  // the program has it current on the main thread (set_drawn_apart)
    bool errors_reported = false;  // report_gl_errors was called
    pthread_t bound_thread{};
    std::atomic<EGLSurface> bound_surface{nullptr};  // what is current with it on bound_thread
    std::condition_variable left;        // bound_thread has left it, or waits for the game's lock with it
    std::atomic<bool> left_after_lock{false};  // the threads leave it after CGLUnlockContext (wait_until_left)
    std::atomic<bool> kept_after_lock{false};  // one did not
    bool holder_waits = false;           // bound_thread is in CGLLockContext
    // What a parked turn reads and writes without the lock (park, take_parked), on bound_thread alone except for `wanted`.
    std::atomic<bool> parked{false};     // the program has left it on bound_thread, EGL has not been told (park)
    std::atomic<int32_t> wanted{0};      // threads that wait for bound_thread to leave it
    uint32_t turns_alone = 0;            // one thread's turns in a row
    std::atomic<uint32_t> turns_parked{0};  // for log_turns
    bool waited_in_vain = false;         // it was not given up in the time a wait has, and has been parked since (stays_parked)
    bool may_park = false;               // set once, in new_context
    pthread_t last_thread{};             // the one that had it last
    std::atomic<int64_t> no_park_until_ns{0};  // another thread had to wait long for a parked one (turn_ns)
    std::atomic<int64_t> flushed_ns{0};  // hand_over's last flush (turn_ns)
    int32_t swap_interval = 1;
    int32_t opacity = 1;
    void* ns = nullptr;  // its NSOpenGLContext, if any (not retained: the object owns the context)
    // The framebuffer objects the program has bound last (draw << 32 | read), and the EGL context it did that in: nullptr none yet,
    // kGone one that is no more (follow_binding).
    std::atomic<uint64_t> framebuffers{0};
    std::atomic<EGLContext> framebuffers_in{nullptr};
    Arrays arrays;
    std::atomic<GLint> unpack_alignment{4}, pack_alignment{4};  // glPixelStorei
    // How far the program's viewports go (width << 32 | height): the last one, and all of this frame's in framebuffer 0.
    std::atomic<uint64_t> viewport{0}, frame_extent{0};
    struct {  // fit_to_picture, on the thread that shows frames
        uint64_t extent = 0;  // what the last frames filled, and how many of them did
        uint32_t frames = 0;
        uint32_t changes = 0;
        uint32_t full_w = 0, full_h = 0;  // the screen's own size, while it is told to be another one; 0: it is not
    } fit;
    Presenter present;   // only on the thread that has it current
};

thread_local Context* t_current = nullptr;
// What this thread really has for t_current: its egl_context, or a helper while that one is another thread's (make_current).
struct Mine {
    EGLContext context = nullptr;
    EGLSurface surface = nullptr;  // a helper's own framebuffer 0, of this size; nullptr: it has none
    uint32_t width = 0, height = 0;
};
thread_local Mine t_mine;
const EGLContext kGone = reinterpret_cast<EGLContext>(uintptr_t{1});
thread_local const Context* t_unlocked = nullptr;  // the context this thread has left the game's lock of last (put_down)
thread_local Context* t_parked = nullptr;          // t_mine is still this one's, although t_current is none (park)
pthread_key_t g_thread_key;
bool (*g_drawn_apart)() noexcept = nullptr;  // set_drawn_apart

// Another thread's waits for a parked context (log_turns).
std::atomic<uint32_t> g_parked_waits{0};
std::atomic<int64_t> g_parked_longest_ns{0};

int64_t mono_ns() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return int64_t{t.tv_sec} * 1'000'000'000 + t.tv_nsec;
}

// The clock of the turns, read thousands of times a frame: the processor's counter itself. clock_gettime waits for everything
// before it first (isb), 0.1 us on a phone. Only to be compared with itself.
#if defined(__aarch64__)
const uint64_t g_tick_ns = [] {  // nanoseconds a tick, << 32
    uint64_t hz = 0;
    asm("mrs %0, cntfrq_el0" : "=r"(hz));
    return (uint64_t{1'000'000'000} << 32) / (hz ? hz : 1'000'000'000);
}();
int64_t turn_ns() {
    uint64_t ticks = 0;
    asm volatile("mrs %0, cntvct_el0" : "=r"(ticks));
    return static_cast<int64_t>(static_cast<unsigned __int128>(ticks) * g_tick_ns >> 32);
}
#else
int64_t turn_ns() { return mono_ns(); }
#endif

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

// The errors the host GL raises and the messages of shaders it does not compile, into the log: the game sees them too,
// but rarely says so. MACHLATOR_GL_ERRORS=0 turns it off. Any thread of the driver may call this.
void on_gl_message(GLenum source, GLenum type, GLuint, GLenum, GLsizei len, const char* text, const void*) {
    constexpr uint32_t kMost = 80;
    static std::atomic<uint32_t> s_logged{0};
    if (type != GL_DEBUG_TYPE_ERROR || !text || s_logged.load(std::memory_order_relaxed) >= kMost) return;
    const uint32_t n = s_logged.fetch_add(1, std::memory_order_relaxed);
    if (n >= kMost) return;
    const int size = len >= 0 ? static_cast<int>(len) : static_cast<int>(std::strlen(text));
    MLR_LOGW(kTag, "OpenGL %s: %.*s%s", source == GL_DEBUG_SOURCE_SHADER_COMPILER ? "shader compiler" : "error",
             std::min(size, 900), text, n + 1 == kMost ? " (no more of these are logged)" : "");
}

// On the thread that has the context current, once per context.
void report_gl_errors(const Egl* e) {
    static const bool s_off = [] {
        const char* v = std::getenv("MACHLATOR_GL_ERRORS");
        return v && std::strcmp(v, "0") == 0;
    }();
    if (s_off || !e->DebugMessageCallback || !e->DebugMessageControl) return;
    e->DebugMessageControl(GL_DONT_CARE, GL_DONT_CARE, GL_DONT_CARE, 0, nullptr, 0);
    e->DebugMessageControl(GL_DONT_CARE, GL_DEBUG_TYPE_ERROR, GL_DONT_CARE, 0, nullptr, 1);
    e->DebugMessageCallback(&on_gl_message, nullptr);
    e->Enable(GL_DEBUG_OUTPUT);
}

// Mesa puts a context's commands into a queue that a thread of its own works off (glthread; Zink has it on). On a Mac
// two threads with one context see each other's work at once; two contexts with a queue each do not: the shader one
// thread compiles is not compiled yet when the other asks (Divinity: Original Sin took it for a faulty one and threw it
// away). Done at once from here on; it stays so for this context.
void no_queue(const Egl* e) { e->Enable(GL_DEBUG_OUTPUT_SYNCHRONOUS); }

// The queue of the context that is current here has been worked off when this returns: a call with an answer waits for it.
void work_off(const Egl* e) { e->GetString(0x1F02 /* GL_VERSION */); }

// The program's framebuffer binding, where another thread's context has it. Unity 4 in full screen with another resolution than
// the screen's makes a framebuffer object on its main thread and leaves it bound; the thread that draws asked what is bound,
// heard "none", drew the whole game into a corner of framebuffer 0 and then the object's empty texture over it: a black screen
// (Caveman World). The objects themselves are the share group's in Mesa; a binding is a context's own.
void follow_binding(const Egl* e, Context* c) {
    EGLContext in = c->framebuffers_in.load(std::memory_order_acquire);
    if (!in || in == t_mine.context || !t_mine.context) return;
    const uint64_t names = c->framebuffers.load(std::memory_order_relaxed);
    const auto draw = static_cast<GLuint>(names >> 32), read = static_cast<GLuint>(names);
    e->BindFramebuffer(GL_DRAW_FRAMEBUFFER, draw);
    e->BindFramebuffer(GL_READ_FRAMEBUFFER, read);
    if (in == kGone) c->framebuffers_in.compare_exchange_strong(in, t_mine.context, std::memory_order_acq_rel);
    static std::atomic<uint32_t> s_logged{0};
    if (draw && s_logged.load(std::memory_order_relaxed) < 4 && s_logged.fetch_add(1, std::memory_order_relaxed) < 4) {
        MLR_LOGI(kTag, "Context %p: framebuffer %u, which the program has bound on another thread, is bound on this one too",
                 static_cast<void*>(c), draw);
    }
}

// What the program's vertex array `name` is in this thread's context. None yet: a new one, without what the program has set in it
// on another thread.
GLuint array_here(const Egl* e, Context* c, GLuint name) {
    Arrays& a = c->arrays;
    const EGLContext here = t_mine.context;
    if (!name || !here || a.only.load(std::memory_order_acquire) == here) return name;
    std::lock_guard lock(a.mtx);
    const auto it = a.made.find(name);
    if (it == a.made.end()) return ~GLuint{0};  // the program never had it: the host says so
    for (const Arrays::Here& h : it->second) {
        if (h.context == here) return h.name;
    }
    if (!e->GenVertexArrays) return name;
    GLuint made = 0;
    e->GenVertexArrays(1, &made);
    it->second.push_back({here, made});
    a.only.store(kGone, std::memory_order_release);
    static std::atomic<uint32_t> s_logged{0};
    if (s_logged.fetch_add(1, std::memory_order_relaxed) < 6) {
        MLR_LOGI(kTag, "Context %p: vertex array %u of another thread has an empty one of its own on this thread", static_cast<void*>(c), name);
    }
    return made;
}

// This thread has just got a helper of its own: what a program sets once and never again, as its one context has it. BioShock
// Infinite binds its only vertex array as it starts and draws on another thread, where every draw was refused: a black screen.
void follow_start(const Egl* e, Context* c) {
    const GLint unpack = c->unpack_alignment.load(std::memory_order_relaxed), pack = c->pack_alignment.load(std::memory_order_relaxed);
    if (e->PixelStorei && unpack != 4) e->PixelStorei(GL_UNPACK_ALIGNMENT, unpack);
    if (e->PixelStorei && pack != 4) e->PixelStorei(GL_PACK_ALIGNMENT, pack);
    const GLuint bound = c->arrays.bound.load(std::memory_order_acquire);
    if (!bound || !e->BindVertexArray) return;
    if (const GLuint here = array_here(e, c, bound); here != ~GLuint{0}) e->BindVertexArray(here);
}

// The EGL context is about to be no more, and the vertex arrays in it: another one may get its address.
void forget_arrays(Context* c, EGLContext gone) {
    Arrays& a = c->arrays;
    std::lock_guard lock(a.mtx);
    const auto in_it = [gone](const Arrays::Here& h) { return h.context == gone; };
    for (auto& [name, all] : a.made) std::erase_if(all, in_it);
    std::erase_if(a.dead, in_it);
    EGLContext only = gone;
    a.only.compare_exchange_strong(only, a.made.empty() ? nullptr : kGone, std::memory_order_acq_rel);
}

// The EGL context for a pixel format; nullptr when EGL refuses.
EGLContext new_egl_context(const Egl* e, const PixelFormat* pf, EGLConfig cfg, EGLContext share) {
    std::vector<EGLint> attrs;
    if (pf->core()) {
        // What a Mac gives for any core profile: 4.1 core, forward compatible. Asked for with the flag of
        // EGL_KHR_create_context: the attribute of the same meaning belongs to EGL 1.5, and Mesa refuses it
        // (EGL_BAD_ATTRIBUTE) where its display says 1.4, as ours on Android did: no game got a core context there.
        attrs = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 1, EGL_CONTEXT_OPENGL_PROFILE_MASK,
                 EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_CONTEXT_FLAGS_KHR,
                 EGL_CONTEXT_OPENGL_FORWARD_COMPATIBLE_BIT_KHR};
    } else {
        attrs = {EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT};
    }
    if (e->flush_control) {
        attrs.insert(attrs.end(), {EGL_CONTEXT_RELEASE_BEHAVIOR_KHR, EGL_CONTEXT_RELEASE_BEHAVIOR_NONE_KHR});  // hand_over
    }
    attrs.push_back(EGL_NONE);
    e->BindAPI(EGL_OPENGL_API);  // per thread
    return e->CreateContext(e->dpy, cfg, share, attrs.data());
}

Context* new_context(PixelFormat* pf, Context* share, CGLError& err) {
    const Egl* e = egl();
    if (!e) return err = kCGLBadAlloc, nullptr;
    EGLConfig cfg = choose_config(e, pf->alpha > 0, pf->depth, pf->stencil, pf->samples);
    if (!cfg) {
        MLR_LOGE(kTag, "No EGL config for the pixel format (depth %d stencil %d samples %d)", pf->depth, pf->stencil,
                 pf->samples);
        return err = kCGLBadPixelFormat, nullptr;
    }
    EGLContext ctx = nullptr;
    if (share) {
        std::lock_guard lock(share->mtx);
        ctx = new_egl_context(e, pf, cfg, share->egl_context);
    } else {
        ctx = new_egl_context(e, pf, cfg, nullptr);
    }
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
    static const bool s_keep = [] {
        const char* const v = std::getenv("MACHLATOR_GL_KEEP");  // Debug, Runtime switches
        return !(v && std::strcmp(v, "0") == 0);
    }();
    c->may_park = s_keep && e->flush_control && !g_drawn_apart;
    c->group = share ? share->group : std::make_shared<Group>();
    EGLint bits[7] = {};
    constexpr EGLint kSizes[7] = {EGL_RED_SIZE, EGL_GREEN_SIZE, EGL_BLUE_SIZE, EGL_ALPHA_SIZE, EGL_DEPTH_SIZE, EGL_STENCIL_SIZE,
                                  EGL_SAMPLES};
    for (int i = 0; i < 7; ++i) e->GetConfigAttrib(e->dpy, cfg, kSizes[i], &bits[i]);
    c->samples = bits[6] > 1;
    MLR_LOGI(kTag, "Context %p: %s, color bits %d %d %d %d, depth %d stencil %d samples %d%s", static_cast<void*>(c),
             pf->core() ? "4.1 core" : "compatibility", bits[0], bits[1], bits[2], bits[3], bits[4], bits[5], bits[6],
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
    if (c->group.use_count() == 1) forget_surface_textures(c->group.get());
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

// A framebuffer 0. A Mac's is sRGB-capable: GL_FRAMEBUFFER_SRGB encodes into it (LOVE's gamma-correct mode).
EGLSurface new_pbuffer(const Egl* e, const Context* c, uint32_t w, uint32_t h, bool& srgb) {
    auto create = [&](bool encodes) {
        std::vector<EGLint> attrs = {EGL_WIDTH, static_cast<EGLint>(w), EGL_HEIGHT, static_cast<EGLint>(h)};
        if (encodes) attrs.insert(attrs.end(), {EGL_GL_COLORSPACE, EGL_GL_COLORSPACE_SRGB});
        attrs.push_back(EGL_NONE);
        return e->CreatePbufferSurface(e->dpy, c->config, attrs.data());
    };
    EGLSurface s = e->colorspace ? create(true) : nullptr;
    srgb = s != nullptr;
    return s ? s : create(false);
}

// Framebuffer 0 for the view's size, or for the one the game has set: a new pbuffer. Caller holds c->mtx.
bool make_drawable_locked(Context* c) {
    const Egl* e = egl();
    uint32_t w = 0, h = 0;
    view_size(c->view, w, h);
    if (w == 0 || h == 0) return false;
    if (w != c->view_w || h != c->view_h) {
        c->view_w = w;
        c->view_h = h;
        ++c->drawable_serial;
    }
    if (c->backing_on && c->backing[0] > 0 && c->backing[1] > 0) {
        w = static_cast<uint32_t>(c->backing[0]);
        h = static_cast<uint32_t>(c->backing[1]);
    }
    if ((c->pbuffer || c->failed_w) && w == (c->pbuffer ? c->width : c->failed_w) &&
        h == (c->pbuffer ? c->height : c->failed_h)) {
        return c->pbuffer != nullptr;
    }
    bool srgb = false;
    EGLSurface s = new_pbuffer(e, c, w, h, srgb);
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
    char over[64] = "";
    if (w != c->view_w || h != c->view_h) {
        std::snprintf(over, sizeof(over), ", as the game wants it, over the whole view of %ux%u", c->view_w, c->view_h);
    }
    MLR_LOGI(kTag, "Context %p: framebuffer 0 is %ux%u%s%s", static_cast<void*>(c), w, h, over,
             srgb ? ", sRGB-capable" : (e->colorspace ? ", not sRGB-capable (the config refuses)" : ""));
    return true;
}

bool has_helper(Context* c) {
    std::lock_guard lock(c->mtx);
    return t_mine.context != c->egl_context;
}

// The thread that keeps `c` after the program has left it was waited for in vain already: it computes without a call, and each
// further turn of another thread would cost the whole wait again. Caller holds c->mtx.
bool stays_parked(const Context* c) { return c->parked && c->waited_in_vain; }

// The context is another thread's, and this one has the game's lock on it. Threads that take turns with one context do
// CGLLockContext, CGLSetCurrentContext, their work, CGLUnlockContext and only then CGLSetCurrentContext(NULL) (the games of
// Feral Interactive): the next thread is here before the one before is out, which EGL makes slow, since it ends with a flush.
// With a helper instead it had none of the state the program believes in: no buffer was bound where Sleeping Dogs mapped one,
// it wrote to address zero; Deus Ex drew without its vertex array. So the thread before is waited for. Not where threads keep
// the context after the lock: the first one that does costs this short wait once.
void wait_until_left(Context* c, std::unique_lock<std::mutex>& lock) {
    if (c->kept_after_lock || stays_parked(c) || !pthread_equal(c->lock_owner.load(std::memory_order_relaxed), pthread_self())) return;
    darwin::WaitNote note(darwin::WaitFor::kPicture);
    const auto most = std::chrono::milliseconds(c->left_after_lock ? 5000 : 250);
    ++c->wanted;
    const bool left = c->left.wait_for(lock, most, [c] { return !c->bound || c->holder_waits; }) && !c->bound;
    --c->wanted;
    if (left) return;
    if (c->parked) {  // left on that thread a moment before this one came, which goes on without a call here
        c->no_park_until_ns = INT64_MAX;
        c->waited_in_vain = true;
        MLR_LOGW(kTag, "Context %p: the thread that left it as this one came did not give it up in 5 s: not kept on threads any more",
                 static_cast<void*>(c));
        return;
    }
    c->kept_after_lock = true;
    MLR_LOGI(kTag, "Context %p: the thread before keeps it after CGLUnlockContext: each works with a state of its own",
             static_cast<void*>(c));
}

// The context is another thread's that the program has left it on (park): that thread gives it up at its next call here or
// before it sleeps, and one that polls at the next lock it takes (if_wanted). One that works for long without any of them is not
// left with a context for a while.
void wait_for_parked(Context* c, std::unique_lock<std::mutex>& lock) {
    if (stays_parked(c)) return;
    darwin::WaitNote note(darwin::WaitFor::kPicture);
    constexpr int64_t kLong = 20'000'000, kPause = 5'000'000'000;
    const pthread_t from = c->bound_thread;
    const int64_t began = turn_ns();
    ++c->wanted;
    const bool left =
        c->left.wait_for(lock, std::chrono::seconds(5), [&] { return !c->bound || !pthread_equal(c->bound_thread, from); });
    --c->wanted;
    const int64_t now = turn_ns(), took = now - began;
    g_parked_waits.fetch_add(1, std::memory_order_relaxed);
    if (took > g_parked_longest_ns.load(std::memory_order_relaxed)) g_parked_longest_ns.store(took, std::memory_order_relaxed);
    if (took > kLong) c->no_park_until_ns = now + kPause;
    if (!left) {
        c->no_park_until_ns = INT64_MAX;
        c->waited_in_vain = true;
        MLR_LOGW(kTag, "Context %p: the thread the program has left it on did not give it up in 5 s: not kept on threads any more",
                 static_cast<void*>(c));
    }
}

// The thread the program draws on has come for the context (set_drawn_apart), which the main thread gives up at its next lock or
// before it sleeps (follow_drawing).
void wait_for_main(Context* c, std::unique_lock<std::mutex>& lock) {
    darwin::WaitNote note(darwin::WaitFor::kPicture);
    const pthread_t from = c->bound_thread;
    if (c->left.wait_for(lock, std::chrono::seconds(5), [&] { return !c->bound || !pthread_equal(c->bound_thread, from); })) return;
    MLR_LOGW(kTag, "Context %p: the main thread did not give it up in 5 s: the thread that draws works through a helper",
             static_cast<void*>(c));
}

std::atomic<uint32_t> g_left{0}, g_left_flushed{0};  // hand_over's, for log_turns

// This thread is one of those that take turns with `c` (wait_until_left).
bool takes_turns(const Context* c, const Mine& had) {
    constexpr auto kNow = std::memory_order_relaxed;
    return had.context == c->egl_context.load(kNow) && t_unlocked == c && c->left_after_lock.load(kNow) && !c->kept_after_lock.load(kNow);
}
// Whether to send the commands off now (hand_over says why not each time); it counts as done.
bool flush_due(Context* c, bool turns, int64_t now) {
    constexpr int64_t kEvery = 5'000'000, kAlone = 1'000'000'000;
    const Group& g = *c->group;
    if (turns && g.current.load(std::memory_order_acquire) <= 1 &&
        now - g.changed_ns.load(std::memory_order_relaxed) > kAlone && now - c->flushed_ns.load(std::memory_order_relaxed) < kEvery) {
        return false;
    }
    c->flushed_ns.store(now, std::memory_order_relaxed);
    return true;
}

// This thread is about to leave what it has for `c`, which is current here: its commands go to the GPU, so that the other
// contexts have what it made. EGL would do it each time. Threads that take turns with one context (wait_until_left) leave it
// after every few calls, more than a thousand times in a frame of Sleeping Dogs, and a flush is a submission: 1.5 - 2.5 s a
// frame with the GPU 0 % busy. The next one has the same context, whose commands stay in order without it, as on a Mac. So
// there it is done from time to time only: the GPU has work meanwhile, and a program that asks for a fence without a flush
// gets its answer. While another context of the group is in use it is done each time.
void hand_over(const Egl* e, Context* c, const Mine& had) {
    if (!e->flush_control || !had.context) return;
    g_left.fetch_add(1, std::memory_order_relaxed);
    if (!flush_due(c, takes_turns(c, had), turn_ns())) return;
    g_left_flushed.fetch_add(1, std::memory_order_relaxed);
    e->Flush();
}

// The program leaves `c` on this thread, and nearly always the same thread takes it again a few microseconds later: a level of
// Sleeping Dogs does so 8000 times a frame, for each call of the Direct3D it was written for. Each time EGL and Mesa bind the
// framebuffers anew and the next draw sets them again. So with a thread that has had many turns in a row the context stays as it
// is, and only the program is told that there is none. EGL can take a context from no other thread than the one that has it: that
// one gives it up (leave_parked) at its next call here or the next lock it takes if somebody waits for it (Context::wanted,
// darwin::let_go_if_wanted), when it asks for a lock or a context somebody else has, and before it sleeps or stands in line for
// anything (darwin::let_go).
//
// All of it happens thousands of times a frame, so nothing is locked here. This thread is the one EGL has the context on, and
// Context::bound, which says so to the others, does not change: a thread that asks meanwhile waits as before, `wanted` is
// seen at the next turn at the latest.
bool park(Context* c) {
    constexpr uint32_t kAlone = 64;
    constexpr auto kNow = std::memory_order_relaxed;
    if (!c->may_park || c->helpers.load(kNow) > 0 || !takes_turns(c, t_mine) || c->turns_alone < kAlone || c->wanted.load(kNow) > 0) return false;
    const int64_t now = turn_ns();
    if (now < c->no_park_until_ns.load(kNow)) return false;
    c->parked.store(true, std::memory_order_release);
    c->turns_parked.store(c->turns_parked.load(kNow) + 1, kNow);
    if (flush_due(c, true, now)) {
        g_left_flushed.fetch_add(1, kNow);
        egl()->Flush();
    }
    t_parked = c;
    t_current = nullptr;  // the thread's reference and g_thread_key's value stay
    darwin::set_keeps(true);
    return true;
}

// `c` is current on this thread now, or not any more.
void count_current(Context* c, bool here) {
    Group& g = *c->group;
    g.current.fetch_add(here ? 1 : -1, std::memory_order_acq_rel);
    if (here && g.last.exchange(c, std::memory_order_relaxed) != c) g.changed_ns.store(turn_ns(), std::memory_order_relaxed);
}

// What this thread had for `c` is not current any more.
void put_down(const Egl* e, Context* c, const Mine& had) {
    count_current(c, false);
    {
        std::lock_guard lock(c->mtx);
        if (had.context == c->egl_context) {
            c->bound = false;
            c->parked = false;
            c->bound_surface = nullptr;
            if (t_unlocked == c) {
                c->left_after_lock = true;
                c->kept_after_lock = false;
            }
            c->left.notify_all();
            return;
        }
    }
    EGLContext last = had.context;
    c->framebuffers_in.compare_exchange_strong(last, kGone, std::memory_order_acq_rel);
    forget_arrays(c, had.context);
    e->DestroyContext(e->dpy, had.context);
    if (had.surface) e->DestroySurface(e->dpy, had.surface);
    c->helpers.fetch_sub(1, std::memory_order_relaxed);
}

void leave_parked() {
    Context* const c = std::exchange(t_parked, nullptr);
    if (!c) return;
    darwin::set_keeps(false);
    const Egl* e = egl();
    const Mine had = std::exchange(t_mine, Mine{});
    hand_over(e, c, had);
    e->MakeCurrent(e->dpy, nullptr, nullptr, nullptr);
    put_down(e, c, had);
    pthread_setspecific(g_thread_key, nullptr);
    release_context(c);
}

// The program takes the context it left on this thread: nothing to do, unless somebody waits for it or its framebuffer 0 is
// another one by now.
bool take_parked(Context* c) {
    constexpr auto kNow = std::memory_order_relaxed;
    if (c->wanted.load(kNow) > 0 || c->bound_surface.load(kNow) != c->pbuffer.load(kNow)) return false;
    c->parked.store(false, std::memory_order_release);
    t_parked = nullptr;
    t_current = c;
    darwin::set_keeps(false);
    return true;
}

// Makes `c` (or none) current on this thread. macOS lets two threads have one context current (they take turns under
// CGLLockContext or a lock of their own), EGL does not: the second thread gets a helper, a context of its own that shares
// the objects. So a game's loader threads compile shaders and fill textures and buffers through it (Divinity: Original
// Sin); the state, vertex arrays and framebuffer objects stay the first thread's. A thread that may come to draw has a
// framebuffer 0 of its own in it, and the first frame it shows makes its helper the context itself (take_over): Unity
// leaves the context current on the main thread and draws on another (ENDLESS Legend). Once the first thread has left
// `c`, the next makeCurrent here takes the real one. Threads that take turns by CGLLockContext and leave the context after it
// get the context itself, each in its turn (wait_until_left).
[[gnu::noinline]] CGLError change_current(Context* c) {
    if (c) leave_parked();
    Context* const old = t_current;
    if (!c && !old) return kCGLNoError;  // without making EGL's display: a Metal game may clear the current context
    const Egl* e = egl();
    const Mine had = t_mine;
    Mine now;
    const bool main = g_drawn_apart && darwin::on_game_main_thread();
    for (;;) {
        bool helper = false;
        if (c) {
            std::unique_lock lock(c->mtx);
            const auto others = [c] { return c->bound && !pthread_equal(c->bound_thread, pthread_self()); };
            if (others() && c->parked) wait_for_parked(c, lock);
            if (old != c && others()) wait_until_left(c, lock);
            if (g_drawn_apart && !main && old != c && others() && c->with_main && g_drawn_apart()) wait_for_main(c, lock);
            helper = others();
            // The main thread has none of its own while the program draws elsewhere, and keeps its claim until then.
            if (g_drawn_apart && !helper) helper = main ? old == c && g_drawn_apart() : c->with_main && had.context != c->egl_context && !g_drawn_apart();
            if (old == c && (had.context != c->egl_context ? helper : !helper && c->bound_surface == c->pbuffer)) {
                lock.unlock();
                follow_binding(e, c);
                return kCGLNoError;
            }
            if (!helper) {
                now = {c->egl_context.load(), nullptr, 0, 0};
                c->bound = true;  // taken before EGL is asked: no other thread tries
                c->turns_alone = pthread_equal(c->last_thread, pthread_self()) ? c->turns_alone + 1 : 0;
                c->bound_thread = c->last_thread = pthread_self();
                c->bound_surface = c->pbuffer.load();
            } else {
                now = {new_egl_context(e, c->pf, c->config, c->egl_context), nullptr, 0, 0};
                bool srgb = false;
                if (now.context && c->pbuffer && !darwin::on_dispatch_worker()) {
                    now.surface = new_pbuffer(e, c, c->width, c->height, srgb);
                    now.width = c->width, now.height = c->height;
                }
            }
        }
        if (helper) {
            static std::atomic<uint32_t> s_logged{0};
            if (!now.context || s_logged.fetch_add(1, std::memory_order_relaxed) < 8) {
                MLR_LOGI(kTag, "Context %p is current on another thread too: this one works through a helper that shares its "
                         "objects%s", static_cast<void*>(c),
                         !now.context ? " -- which EGL refuses" : now.surface ? ", with a framebuffer 0 of its own" : "");
            }
            if (!now.context) return kCGLBadContext;
        }
        EGLSurface surface = helper ? now.surface : nullptr;
        if (c && !helper) {
            std::lock_guard lock(c->mtx);
            surface = c->bound_surface;
        }
        if (old) hand_over(e, old, had);
        if (e->MakeCurrent(e->dpy, surface, surface, now.context)) {
            if (now.context && had.context != now.context) count_current(c, true);
            if (had.context && had.context != now.context) put_down(e, old, had);
            if (helper) {
                c->helpers.fetch_add(1, std::memory_order_relaxed);
                report_gl_errors(e);
                // The thread that draws keeps the queue: it saves it a good part of its time.
                if (!surface || c->shown.load(std::memory_order_relaxed)) no_queue(e);
                if (surface) name_only_buffer(e);
            } else if (c) {
                std::unique_lock lock(c->mtx);
                const bool first = !std::exchange(c->errors_reported, true);
                lock.unlock();
                if (first) report_gl_errors(e);
                if (surface) {
                    name_only_buffer(e);
                } else if (darwin::on_dispatch_worker()) {
                    no_queue(e);  // a loader too, only the first one to have this context: it works like a helper
                }
            }
            break;
        }
        const EGLint error = e->GetError();
        if (helper) {
            e->DestroyContext(e->dpy, now.context);
            if (now.surface) e->DestroySurface(e->dpy, now.surface);
        } else if (c) {
            std::lock_guard lock(c->mtx);
            if (now.context == c->egl_context) {
                c->bound = old == c && had.context == c->egl_context;
                c->bound_surface = nullptr;
            }
        }
        MLR_LOGE(kTag, "eglMakeCurrent(%p%s) failed: EGL error 0x%x", static_cast<void*>(c), helper ? ", helper" : "", error);
        return kCGLBadContext;
    }
    t_mine = now;
    pthread_setspecific(g_thread_key, c);
    t_current = c;
    if (c) follow_binding(e, c);
    if (c && now.context != had.context && now.context != c->egl_context) follow_start(e, c);
    if (main) {
        if (old && old != c) old->with_main = false;
        if (c) c->with_main = true;
        darwin::set_keeps(c != nullptr);  // follow_drawing is asked from now on
    } else if (g_drawn_apart && c && c != old && c->with_main && now.context == c->egl_context) {
        static std::atomic<uint32_t> s_logged{0};
        char name[16] = {};
        pthread_getname_np(pthread_self(), name, sizeof(name));
        if (s_logged.fetch_add(1, std::memory_order_relaxed) < 8) {
            MLR_LOGI(kTag, "Context %p: the program draws on the thread '%s' from now on, which has the context itself", static_cast<void*>(c), name);
        }
    }
    // The thread holds a reference to its current context, as on macOS.
    if (c != old) {
        if (c) c->refs.fetch_add(1, std::memory_order_relaxed);
        release_context(old);
    }
    return kCGLNoError;
}

CGLError make_current(Context* c) {
    if (c ? t_parked == c && take_parked(c) : t_current && park(t_current)) return kCGLNoError;
    return change_current(c);
}

// On the main thread: the context goes to the thread the program draws on, or comes back from it (set_drawn_apart).
void follow_drawing() noexcept {
    Context* const c = t_current;
    if (!g_drawn_apart || !c || !darwin::on_game_main_thread()) return;
    const bool apart = g_drawn_apart(), itself = t_mine.context == c->egl_context.load(std::memory_order_relaxed);
    if (apart != itself || (!apart && c->bound)) return;  // as it should be, or the other thread has not left it yet
    const int saved = errno;  // the callers are functions that leave it alone
    change_current(c);
    errno = saved;
    static std::atomic<uint32_t> s_logged{0};
    if (!apart && s_logged.fetch_add(1, std::memory_order_relaxed) < 8) {
        MLR_LOGI(kTag, "Context %p: the thread that drew has left it, the main thread has it again", static_cast<void*>(c));
    }
}

// This thread shows a frame of `c` it drew through its helper: the helper is the context from now on. What was the context
// is the helper of the thread that has it, or goes if no thread does.
void take_over(const Egl* e, Context* c) {
    std::lock_guard lock(c->mtx);
    if (t_mine.context == c->egl_context) return;
    const EGLContext before = c->egl_context.exchange(t_mine.context);
    if (c->pbuffer) e->DestroySurface(e->dpy, c->pbuffer);  // alive while the other thread has it current
    c->bound_surface = t_mine.surface;
    c->pbuffer = std::exchange(t_mine.surface, nullptr);
    c->width = t_mine.width;
    c->height = t_mine.height;
    c->failed_w = c->failed_h = 0;
    ++c->drawable_serial;
    if (!c->bound) {
        EGLContext last = before;
        c->framebuffers_in.compare_exchange_strong(last, kGone, std::memory_order_acq_rel);
        forget_arrays(c, before);
        e->DestroyContext(e->dpy, before);
        c->helpers.fetch_sub(1, std::memory_order_relaxed);
    }
    c->bound = true;
    c->bound_thread = pthread_self();
    static std::atomic<uint32_t> s_logged{0};
    if (s_logged.fetch_add(1, std::memory_order_relaxed) < 8) {
        char name[16] = {};
        pthread_getname_np(pthread_self(), name, sizeof(name));
        MLR_LOGI(kTag, "Context %p: the thread '%s' shows its frames: what it works through is the context from now on",
                 static_cast<void*>(c), name);
    }
}

// A thread ends with a context current: it is released, as macOS does.
void thread_exit(void* p) {
    auto* c = static_cast<Context*>(p);
    t_current = t_parked = nullptr;  // nothing is current from here: the last release must not delete GL objects
    darwin::set_keeps(false);
    const Mine had = std::exchange(t_mine, Mine{});
    const Egl* e = egl();
    if (!c || !e) return;
    hand_over(e, c, had);
    e->MakeCurrent(e->dpy, nullptr, nullptr, nullptr);
    put_down(e, c, had);
    e->ReleaseThread();
    release_context(c);  // the thread's reference
}

void set_view(Context* c, void* view) {
    if (t_parked == c) leave_parked();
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

// The game changes the size it has set for framebuffer 0, or whether that counts. At once where the context is current, as the
// game goes on with a viewport of the new size; current on another thread: from its next makeCurrent or flush there.
template <typename F>
void change_backing(Context* c, F&& change) {
    if (t_parked == c) leave_parked();
    bool rebind = false;
    {
        std::lock_guard lock(c->mtx);
        const EGLSurface before = c->pbuffer;
        change();
        if (c->view) make_drawable_locked(c);
        rebind = c->pbuffer != before && c->bound && pthread_equal(c->bound_thread, pthread_self());
    }
    if (rebind) make_current(c);
}

// --- present ----------------------------------------------------------------------------------------------------------

template <typename F>
F vkd(const char* name) {
    return reinterpret_cast<F>(metal::vk_direct_function(name));
}

// The GL side of the swapchain's images.
void destroy_imports(Context* c) {
    Presenter& p = c->present;
    const Egl* e = egl();
    for (uint32_t i = 0; e && i < p.count; ++i) {
        if (t_current == c) {
            if (p.framebuffers[i] && p.made_in == t_mine.context) e->DeleteFramebuffers(1, &p.framebuffers[i]);
            if (p.textures[i]) e->DeleteTextures(1, &p.textures[i]);
        }
        if (p.images[i]) e->DestroyImage(e->dpy, p.images[i]);
        p.framebuffers[i] = p.textures[i] = 0;
        p.images[i] = nullptr;
    }
    if (e && t_current == c) drop_stretch(e, p.stretch, p.made_in == t_mine.context);
    p.stretch = Stretch{};
}

void destroy_swapchain(Context* c) {
    destroy_imports(c);
    Presenter& p = c->present;
    if (p.swapchain) vkd<PFN_vkDestroySwapchainKHR>("vkDestroySwapchainKHR")(g_vk->device(), p.swapchain, nullptr);
    p.swapchain = VK_NULL_HANDLE;
    p.count = 0;
}

// A semaphore that is signaled when the GPU has done the frame just drawn into the image `idx`. VK_NULL_HANDLE: the caller
// waits for it itself.
VkSemaphore frame_drawn(Presenter& p, uint32_t idx) {
    if (p.waits_here) return VK_NULL_HANDLE;
    const int64_t now = mono_ns();
    const int fd = gpu_done_fence(egl());
    if (fd < 0) return VK_NULL_HANDLE;
    if (!p.drawn[idx]) {
        VkSemaphoreCreateInfo ci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (vkCreateSemaphore(g_vk->device(), &ci, nullptr, &p.drawn[idx]) != VK_SUCCESS) p.drawn[idx] = VK_NULL_HANDLE;
    }
    const int watched = ::fcntl(fd, F_DUPFD_CLOEXEC, 0);
    // The image's last present is done (the fence of its acquire), and with it the wait for this semaphore.
    if (!p.drawn[idx] || !g_vk->import_ready_fd(p.drawn[idx], fd)) {
        ::close(fd);
        if (watched >= 0) ::close(watched);
        p.waits_here = true;
        MLR_LOGW(kTag, "The driver takes no fence of OpenGL's: each frame is waited for");
        return VK_NULL_HANDLE;
    }
    if (p.last_fd >= 0) ::close(p.last_fd);
    p.last_fd = watched;
    p.last_began_ns = now;
    return p.drawn[idx];
}

// The GPU time of the frame before, which is done by now.
void count_last_frame(Presenter& p) {
    if (p.last_fd < 0) return;
    const int64_t done = ready_since_ns(p.last_fd);
    ::close(std::exchange(p.last_fd, -1));
    const int64_t busy = done - std::max(p.last_began_ns, p.last_done_ns);
    if (done > 0) p.last_done_ns = done;
    if (done > 0 && busy > 0) metal::note_opengl_gpu_time(static_cast<uint64_t>(busy), /*waited_for=*/true);
}

void destroy_presenter(Context* c) {
    Presenter& p = c->present;
    if (p.drawn[0] || p.drawn[1] || p.drawn[2]) {  // the last waits for them may still be on the queue
        VkResult r;
        {
            std::lock_guard qlock(g_vk->queue_mutex());
            r = vkQueueSubmit(g_vk->graphics_queue(), 0, nullptr, p.fence);
        }
        if (r == VK_SUCCESS) r = vkWaitForFences(g_vk->device(), 1, &p.fence, VK_TRUE, 2'000'000'000);
        for (VkSemaphore& s : p.drawn) {
            if (s && r != VK_TIMEOUT) vkDestroySemaphore(g_vk->device(), s, nullptr);
            s = VK_NULL_HANDLE;
        }
    }
    if (p.last_fd >= 0) ::close(p.last_fd);
    destroy_swapchain(c);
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

bool make_swapchain(Context* c, uint32_t w, uint32_t h, bool dma_buf) {
    Presenter& p = c->present;
    metal::SwapchainForHostGl host_gl;
    host_gl.dma_buf = dma_buf;
    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.pNext = &host_gl;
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
        p.swapchain = VK_NULL_HANDLE;
        return false;
    }
    vkd<PFN_vkGetSwapchainImagesKHR>("vkGetSwapchainImagesKHR")(g_vk->device(), p.swapchain, &p.count, nullptr);
    p.count = std::min<uint32_t>(p.count, 3);
    return true;
}

// The storage of the new texture bound to GL_TEXTURE_2D is the swapchain image `i`.
bool import_image(Context* c, uint32_t i, uint32_t w, uint32_t h) {
    Presenter& p = c->present;
    const Egl* e = egl();
    if (p.way == FrameWay::kMemoryFd) {
        if (!import_memory_fd(e, p.linear[i], w, h)) {
            MLR_LOGW(kTag, "OpenGL takes no %ux%u image over a memory fd (pitch %llu, %llu bytes)", w, h,
                     static_cast<unsigned long long>(p.linear[i].pitch),
                     static_cast<unsigned long long>(p.linear[i].memory_size));
            return false;
        }
        return true;
    }
    vk::VkContext::SharedImage buf;
    if (!metal::vk_direct_shared_image(p.swapchain, i, buf)) return false;
    p.images[i] = import_dma_buf(e, buf.fd, buf.offset, buf.pitch, w, h);
    if (!p.images[i]) {
        MLR_LOGE(kTag, "eglCreateImage of a %ux%u dma-buf (pitch %llu) failed: EGL error 0x%x", w, h,
                 static_cast<unsigned long long>(buf.pitch), e->GetError());
        return false;
    }
    return true;
}

// A texture and framebuffer of the host GL over each swapchain image.
bool import_images(Context* c, uint32_t w, uint32_t h) {
    Presenter& p = c->present;
    const Egl* e = egl();
    p.made_in = t_mine.context;
    GLint old_tex = 0, old_unit = 0, old_draw = 0;
    e->GetIntegerv(GL_ACTIVE_TEXTURE, &old_unit);
    e->ActiveTexture(GL_TEXTURE0);
    e->GetIntegerv(GL_TEXTURE_BINDING_2D, &old_tex);
    e->GetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &old_draw);
    bool ok = true;
    for (uint32_t i = 0; ok && i < p.count; ++i) {
        p.textures[i] = new_name(c, e->GenTextures);
        e->BindTexture(GL_TEXTURE_2D, p.textures[i]);
        ok = import_image(c, i, w, h);
        if (!ok) break;
        p.framebuffers[i] = new_name(c, e->GenFramebuffers);
        e->BindFramebuffer(GL_DRAW_FRAMEBUFFER, p.framebuffers[i]);
        e->FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, p.textures[i], 0);
        if (e->CheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            MLR_LOGE(kTag, "The framebuffer over a swapchain image is incomplete");
            ok = false;
        } else if (p.way == FrameWay::kMemoryFd && i == 0 && !layout_matches(e, p.linear[i], w, h)) {
            MLR_LOGW(kTag, "OpenGL lays a %ux%u image out in another way than Vulkan (pitch %llu)", w, h,
                     static_cast<unsigned long long>(p.linear[i].pitch));
            ok = false;
        }
    }
    e->BindTexture(GL_TEXTURE_2D, static_cast<GLuint>(old_tex));
    e->ActiveTexture(static_cast<GLenum>(old_unit));
    e->BindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(old_draw));
    return ok;
}

// The swapchain on the view's layer, its images ready for frames in the best way the two drivers share. On the thread
// that has `c` current.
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
    if (!g_vk) return fail("no Vulkan device");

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
    p.serial = serial;
    p.made_in = t_mine.context;
    const char* const wait = std::getenv("MACHLATOR_GL_WAIT");  // Debug, Runtime switches
    p.waits_here = !e->CreateSync || (wait && std::strcmp(wait, "1") == 0);
    bool ready = false;
    if (g_vk->dma_buf_export() && e->dma_buf) {
        p.way = FrameWay::kDmaBuf;
        ready = make_swapchain(c, w, h, /*dma_buf=*/true) && import_images(c, w, h);
        if (!ready) destroy_swapchain(c);
    }
    if (!ready) {
        if (!make_swapchain(c, w, h, /*dma_buf=*/false)) return fail("no images OpenGL and Vulkan could share");
        bool fds = true, mapped = true;
        for (uint32_t i = 0; i < p.count; ++i) {
            vk::VkContext::SharedImage s;
            if (!metal::vk_direct_shared_image(p.swapchain, i, s)) return fail("the swapchain's images are not shared ones");
            LinearImage& l = p.linear[i];
            l = {s.fd, s.memory_size, s.dedicated,
                 s.mapped ? static_cast<uint8_t*>(s.mapped) + s.offset : nullptr, s.pitch};
            fds &= s.fd >= 0 && s.offset == 0;
            mapped &= l.pixels != nullptr && s.pitch % 4 == 0;
        }
        p.way = FrameWay::kMemoryFd;
        ready = fds && can_import_memory_fd(e) && import_images(c, w, h);
        if (!ready) {
            destroy_imports(c);
            p.way = FrameWay::kReadBack;
            if (!mapped || !can_read_back(e)) return fail("neither a shared memory fd nor a CPU copy works here");
        }
    }

    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence(g_vk->device(), &fci, nullptr, &p.fence) != VK_SUCCESS) return fail("no fence");
    static std::atomic<bool> s_tested{false};
    if (!s_tested.exchange(true)) {
        const SelfTest t = run_self_test(e);
        if (!e->MakeCurrent(e->dpy, c->bound_surface, c->bound_surface, c->egl_context)) {
            return fail("the context could not be made current again");
        }
        MLR_LOGI(kTag, "OpenGL self-test %s: %s", t.ok ? "passed" : "FAILED", t.text.c_str());
    }
    MLR_LOGI(kTag, "Context %p: frames go to a %u-image swapchain %ux%u on the layer %p of view %p, %s; %s",
             static_cast<void*>(c), p.count, w, h, layer, view,
             p.way == FrameWay::kDmaBuf     ? "through dma-bufs"
             : p.way == FrameWay::kMemoryFd ? "through shared memory (the driver has no dma-bufs)"
                                            : "read back by the CPU (slower: the driver shares no memory with OpenGL)",
             p.waits_here || p.way == FrameWay::kReadBack ? "each is waited for" : "the GPU says when each is done");
    return true;
}

std::atomic<bool> g_frame_seen{false};
bool frame_look_due(uint32_t n) {
    return !g_frame_seen.load(std::memory_order_relaxed) && (n == 30 || n == 150 || n == 600 || (n != 0 && n % 1800 == 0));
}

// What the game drew and what the shown image holds, at a few frames: a black screen whose frames come regularly is
// either the game's drawing or the way to the screen, and nothing else in the log tells which (The Witcher, log
// 2026-12-19 172656). Over once a picture was seen. Framebuffer 0 is bound for reading; the frame is finished.
void log_frame_look(const Egl* e, Context* c, uint32_t n, const LinearImage& shown, uint32_t w, uint32_t h, uint32_t shown_w,
                    uint32_t shown_h) {
    if (!frame_look_due(n) || !can_read_back(e)) return;
    std::vector<uint8_t> frame(size_t{w} * h * 4);
    LinearImage copy;
    copy.pixels = frame.data();
    copy.pitch = uint64_t{w} * 4;
    read_back_frame(e, copy, w, h);
    const FrameLook drawn = look_at(frame.data(), copy.pitch, w, h);
    char arrived[96] = "its memory is not visible here";
    bool dark = false;
    if (shown.pixels) {
        const FrameLook l = look_at(shown.pixels, shown.pitch, shown_w, shown_h);
        std::snprintf(arrived, sizeof(arrived), "%u.%u %% lit, mean color %u %u %u %u", l.lit / 10, l.lit % 10, l.mean[0],
                      l.mean[1], l.mean[2], l.mean[3]);
        dark = drawn.lit > 0 && l.lit == 0;
    }
    MLR_LOGI(kTag, "Context %p: frame %u as the game drew it: %u.%u %% lit, mean color %u %u %u %u | in the image that is "
             "shown: %s%s", static_cast<void*>(c), n, drawn.lit / 10, drawn.lit % 10, drawn.mean[0], drawn.mean[1],
             drawn.mean[2], drawn.mean[3], arrived, dark ? " -- LOST on the way" : "");
    if (drawn.lit > 0 && !dark) g_frame_seen.store(true, std::memory_order_relaxed);
}

// Every 10 s in a game whose threads leave the context often: how often, and how often with a flush.
// With the line of answers_of_frame: what the buffers a 32-bit game maps have cost since the last one. Their memory lies outside
// of what such a game can reach, it writes to copies (third_party/aarchx/src/m32_gl.c).
std::string copies_of_frames(bool now) {
    static std::atomic<uint32_t> s_frames{0};
    const uint32_t frames = s_frames.fetch_add(1, std::memory_order_relaxed) + 1;
    uint64_t sums[5];
    if (!now || !x86::buffer_copies32(sums)) return {};
    s_frames.store(0, std::memory_order_relaxed);
    static uint64_t s_had[5] = {};
    double a[5];
    for (int i = 0; i < 5; ++i) {
        a[i] = static_cast<double>(sums[i] - s_had[i]) / frames;
        s_had[i] = sums[i];
    }
    if (a[0] < 1) return {};
    char b[256];
    std::snprintf(b, sizeof(b), "Mapped buffers of the 32-bit game, a frame: %.1f written to, %.2f MiB mapped, %.2f MiB copied to the driver "
                  "in %.2f ms, %.1f faults at closed pages", a[0], a[1] / 1048576, a[2] / 1048576, a[4] * 1e-6, a[3]);
    return b;
}

void log_turns(Context* c) {
    static std::atomic<int64_t> s_from{0};
    static std::atomic<uint32_t> s_frames{0};
    const uint32_t frames = s_frames.fetch_add(1, std::memory_order_relaxed) + 1;
    const int64_t now = mono_ns();
    int64_t from = s_from.load(std::memory_order_relaxed);
    if (now - from < 10'000'000'000 || !s_from.compare_exchange_strong(from, now)) return;
    s_frames.store(0, std::memory_order_relaxed);
    const uint32_t parked = c->turns_parked.exchange(0, std::memory_order_relaxed);
    const uint32_t left = g_left.exchange(0, std::memory_order_relaxed) + parked;
    const uint32_t flushed = g_left_flushed.exchange(0, std::memory_order_relaxed);
    const uint32_t waits = g_parked_waits.exchange(0, std::memory_order_relaxed);
    const int64_t longest = g_parked_longest_ns.exchange(0, std::memory_order_relaxed);
    if (!from || left < frames * 4) return;
    MLR_LOGI(kTag, "Context turns %.1fs: a thread left its context %u times in %u frames, %u of them with a flush; %u times it "
             "stayed with the thread, %u times another one waited for it then (%.1f ms at most)",
             static_cast<double>(now - from) * 1e-9, left, frames, flushed, parked, waits, static_cast<double>(longest) * 1e-6);
}

// A game with an engine of its own asks for a window of 1024 x 768 and draws 1024 x 768 from then on, without a look at what it
// got. The window is the screen here, so its picture stood in a corner of it. Once its frames have filled just the size it asked
// for for a second, the screen it is told of has that size: the picture is shown over the whole screen and the pointer is counted
// in it, as on a display in that mode. When the game draws more than that later, the screen's own size is back.
void fit_to_picture(Context* c, void* view, uint32_t width, uint32_t height) {
    constexpr uint32_t kLong = 60, kShort = 3, kMost = 8;
    uint64_t extent = c->frame_extent.exchange(0, std::memory_order_relaxed);
    if (!extent && c->framebuffers.load(std::memory_order_relaxed) >> 32 == 0) extent = c->viewport.load(std::memory_order_relaxed);
    auto& f = c->fit;
    if (!extent || !view || c->backing_on || f.changes >= kMost) return;
    if (extent != f.extent) f.extent = extent, f.frames = 0;
    const auto w = static_cast<uint32_t>(extent >> 32), h = static_cast<uint32_t>(extent);
    if ((w == width && h == height) || f.frames > kLong) return;
    ++f.frames;
    const bool over = f.full_w && (w > width || h > height);
    if (over ? f.frames != kShort : f.frames != kLong) return;
    if (over) {
        MLR_LOGI(kTag, "Context %p: the game's frames are %ux%u now: the screen has its own %ux%u again", static_cast<void*>(c), w, h, f.full_w,
                 f.full_h);
        frameworks::request_display_resize(f.full_w, f.full_h);
        f.full_w = f.full_h = 0;
    } else {
        if (!frameworks::window_was_asked_at(view, w, h)) return;
        MLR_LOGI(kTag, "Context %p: the game asked for a window of %ux%u and draws only that part of the %ux%u it has: the screen it is "
                 "told of gets that size", static_cast<void*>(c), w, h, width, height);
        if (!f.full_w) f.full_w = width, f.full_h = height;
        frameworks::request_display_resize(w, h);
    }
    ++f.changes;
    f.extent = 0;
}

// Framebuffer 0 into the next swapchain image, then the present. On the thread that has `c` current.
void present(Context* c) {
    const Egl* e = egl();
    EGLSurface pbuffer = nullptr;
    void* view = nullptr;
    uint32_t width = 0, height = 0, serial = 0;  // framebuffer 0's size
    uint32_t shown_w = 0, shown_h = 0;           // the view's: macOS stretches the one over the other
    {
        // A new view or view size: a new pbuffer, and below a new swapchain.
        std::lock_guard lock(c->mtx);
        if (c->view) make_drawable_locked(c);
        view = c->view;
        pbuffer = c->pbuffer;
        width = c->width;
        height = c->height;
        shown_w = c->view_w;
        shown_h = c->view_h;
        serial = c->drawable_serial;
    }
    if (c->bound_surface != pbuffer) make_current(c);
    frame_shot_boundary(width, height);
    fit_to_picture(c, view, width, height);
    const std::string answers = answers_of_frame();
    if (!answers.empty()) MLR_LOGI(kTag, "%s", answers.c_str());
    if (const std::string line = copies_of_frames(!answers.empty()); !line.empty()) MLR_LOGI(kTag, "%s", line.c_str());
    if (const std::string line = t_early.frame(); !line.empty()) MLR_LOGI(kTag, "Context %p: %s", static_cast<void*>(c), line.c_str());
    log_turns(c);
    Presenter& p = c->present;
    if (p.serial != serial) destroy_presenter(c);
    if (!make_presenter(c, view, shown_w, shown_h, serial)) {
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
    if (vkWaitForFences(dev, 1, &p.fence, VK_TRUE, 5'000'000'000) == VK_TIMEOUT) {
        MLR_LOGW(kTag, "Context %p: the frame before is not done after 5 s%s", static_cast<void*>(c),
                 p.waits_here ? "" : "; from here on each frame is waited for");
        p.waits_here = true;
        vkWaitForFences(dev, 1, &p.fence, VK_TRUE, UINT64_MAX);
    }
    vkResetFences(dev, 1, &p.fence);
    count_last_frame(p);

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
    const bool stretched = width != shown_w || height != shown_h;
    const bool reads_back = p.way == FrameWay::kReadBack;
    if (stretched || !reads_back) {
        if (scissor) e->Disable(GL_SCISSOR_TEST);
        if (srgb) e->Disable(GL_FRAMEBUFFER_SRGB);
        if (discard) e->Disable(GL_RASTERIZER_DISCARD);
        if (stretched) {
            stretch_frame(e, p.stretch, c->samples, width, height, reads_back ? 0 : p.framebuffers[idx], shown_w, shown_h,
                          [c](auto gen) { return new_name(c, gen); });
        } else {
            // GL's rows go up from the bottom, the image's down from the top.
            e->BindFramebuffer(GL_DRAW_FRAMEBUFFER, p.framebuffers[idx]);
            e->BlitFramebuffer(0, 0, static_cast<GLint>(width), static_cast<GLint>(height), 0,
                               static_cast<GLint>(height), static_cast<GLint>(width), 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
        if (discard) e->Enable(GL_RASTERIZER_DISCARD);
        if (srgb) e->Enable(GL_FRAMEBUFFER_SRGB);
        if (scissor) e->Enable(GL_SCISSOR_TEST);
        e->BindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(draw_fb));
    }
    if (reads_back) read_back_frame(e, p.linear[idx], shown_w, shown_h);  // returns with the pixels written
    if (stretched) e->BindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    static std::atomic<uint32_t> s_frames{0};
    const uint32_t n = s_frames.fetch_add(1, std::memory_order_relaxed);
    // The image is complete before the present reads it. The GPU waits for that, not this thread: the game goes on with its
    // next frame while this one is drawn. (Waiting here, the two worked in turns: 7 - 18 ms of each frame of the first
    // Intel games on a phone.) At most one frame is on its way: the acquire's fence above comes after it.
    VkSemaphore drawn = VK_NULL_HANDLE;
    if (p.way != FrameWay::kReadBack) {
        if (!frame_look_due(n)) drawn = frame_drawn(p, idx);
        if (!drawn) {
            const int64_t from = mono_ns();
            e->Finish();
            p.last_done_ns = mono_ns();
            metal::note_opengl_gpu_time(static_cast<uint64_t>(p.last_done_ns - from), /*waited_for=*/false);
        }
    }
    log_frame_look(e, c, n, p.linear[idx], width, height, shown_w, shown_h);
    e->ReadBuffer(static_cast<GLenum>(read_buffer));
    e->BindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(read_fb));

    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.swapchainCount = 1;
    pi.pSwapchains = &p.swapchain;
    pi.pImageIndices = &idx;
    pi.waitSemaphoreCount = drawn ? 1 : 0;
    pi.pWaitSemaphores = &drawn;
    const VkResult pr = vkd<PFN_vkQueuePresentKHR>("vkQueuePresentKHR")(g_vk->graphics_queue(), &pi);
    if (n < 3 || pr < 0) {
        MLR_LOGI(kTag, "Context %p: frame %u presented (image %u, VkResult %d)", static_cast<void*>(c), n, idx,
                 static_cast<int>(pr));
    }
}

void flush(Context* c) {
    if (!c) return;
    if (t_parked == c) leave_parked();
    follow_drawing();
    darwin::WaitNote note(darwin::WaitFor::kPicture);
    const Egl* e = egl();
    if (t_current == c && !c->view && !c->shown.load(std::memory_order_relaxed)) {
        e->Flush();     // a loader's: from here on the other contexts have what it made
        work_off(e);
        return;
    }
    if (t_current == c && has_helper(c)) {
        if (!t_mine.surface) make_current(c);  // the real one, if the other thread has left it
        if (has_helper(c)) {
            if (!t_mine.surface && c->view) {  // a thread that did not look like one that draws: this frame is lost
                std::unique_lock lock(c->mtx);
                bool srgb = false;
                if (c->pbuffer) t_mine.surface = new_pbuffer(e, c, c->width, c->height, srgb);
                t_mine.width = c->width, t_mine.height = c->height;
                lock.unlock();
                if (t_mine.surface && !e->MakeCurrent(e->dpy, t_mine.surface, t_mine.surface, t_mine.context)) {
                    e->DestroySurface(e->dpy, std::exchange(t_mine.surface, nullptr));
                }
            }
            if (!t_mine.surface) return e->Flush();
            take_over(e, c);
        }
    }
    c->shown.store(true, std::memory_order_relaxed);
    if (t_current == c) {
        present(c);
        return follow_binding(e, c);
    }
    // Not current here: current for the flush if no thread has it, as macOS allows.
    // The thread's reference to `old` is dropped while `c` is current: hold one so it can be made current again.
    {
        std::unique_lock lock(c->mtx);
        if (c->parked) wait_for_parked(c, lock);
        if (c->bound) {  // its frame is that thread's to show
            static std::atomic<bool> s_told{false};
            if (!s_told.exchange(true)) {
                MLR_LOGW(kTag, "Context %p: a thread shows a frame of a context that only another thread has current: not "
                         "possible here, the frame is lost", static_cast<void*>(c));
            }
            return;
        }
    }
    Context* old = cgl_retain_context(t_current);
    if (make_current(c) == kCGLNoError) {
        if (!has_helper(c)) present(c);
        make_current(old);
        // Not kept on this thread, which has done its part of the frame and may compute without a call from here on: whoever takes
        // the context for the next one would wait for it (wait_for_parked).
        if (t_parked == c) leave_parked();
    }
    release_context(old);
}

// --- CGL --------------------------------------------------------------------------------------------------------------

// The texture bound to `target` in `c` shows a plane of an IOSurface from now on (gl_surface_texture.hpp).
CGLError cgl_tex_image_io_surface(Context* c, uint32_t target, uint32_t internal_format, int32_t width, int32_t height,
                                  uint32_t format, uint32_t type, void* surface, uint32_t plane) {
    if (!c) return kCGLBadContext;
    Context* const old = cgl_retain_context(t_current);
    CGLError err = old == c ? kCGLNoError : make_current(c);
    if (err == kCGLNoError) {
        const Egl* const e = egl();
        const bool dma_buf = g_vk && g_vk->dma_buf_export() && e->dma_buf;
        const SurfaceImage image{target, internal_format, width, height, format, type, surface, plane};
        if (!show_surface(image, dma_buf)) err = kCGLBadValue;
        if (old != c) make_current(old);
    }
    release_context(old);
    return err;
}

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
    if (c && t_parked == c) leave_parked();
    release_context(c);
    return kCGLNoError;
}
Context* cgl_retain_context(Context* c) {
    if (c) c->refs.fetch_add(1, std::memory_order_relaxed);
    return c;
}
void cgl_release_context(Context* c) {
    if (c && t_parked == c) leave_parked();
    release_context(c);
}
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
    if (pthread_equal(c->lock_owner.load(std::memory_order_relaxed), pthread_self())) return ++c->lock_depth, kCGLNoError;
    if (!c->game_lock.try_lock()) {
        leave_parked();  // the thread that has the lock may wait for it
        // With the context current here the thread that has the lock would wait for this one, and this one for it.
        const bool mine = t_current == c && !has_helper(c);
        if (mine) {
            std::lock_guard lock(c->mtx);
            c->holder_waits = true;
            c->left.notify_all();
        }
        c->game_lock.lock();
        if (mine) {
            std::lock_guard lock(c->mtx);
            c->holder_waits = false;
        }
    }
    c->lock_depth = 1;
    c->lock_owner.store(pthread_self(), std::memory_order_relaxed);
    if (t_current == c) follow_binding(egl(), c);
    return kCGLNoError;
}
CGLError cgl_unlock_context(Context* c) {
    if (!c) return kCGLBadContext;
    // One context on a Mac: the next thread that takes the lock sees what this one did.
    if (t_current == c && c->helpers.load(std::memory_order_relaxed) > 0) {
        egl()->Flush();
        work_off(egl());
    }
    if (!pthread_equal(c->lock_owner.load(std::memory_order_relaxed), pthread_self())) return kCGLNoError;  // not this thread's
    if (--c->lock_depth > 0) return kCGLNoError;
    c->lock_owner.store(pthread_t{}, std::memory_order_relaxed);
    t_unlocked = c;
    c->game_lock.unlock();
    return kCGLNoError;
}
CGLError cgl_set_parameter(Context* c, int32_t param, const int32_t* v) {
    if (!c) return kCGLBadContext;
    if (!v) return kCGLBadValue;
    if (param == kCpSurfaceBackingSize) {
        if (v[0] <= 0 || v[1] <= 0) return kCGLBadValue;
        change_backing(c, [&] { c->backing[0] = v[0], c->backing[1] = v[1]; });
        return kCGLNoError;
    }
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
    case kCpSurfaceBackingSize:
        v[0] = c->backing[0] > 0 ? c->backing[0] : static_cast<int32_t>(c->width);
        v[1] = c->backing[0] > 0 ? c->backing[1] : static_cast<int32_t>(c->height);
        break;
    case kCpCurrentRendererID: v[0] = kRendererId; break;
    case kCpGpuVertexProcessing: case kCpGpuFragmentProcessing: v[0] = 1; break;
    case kCpHasDrawable: v[0] = c->view ? 1 : 0; break;
    default: v[0] = 0; break;
    }
    return kCGLNoError;
}
CGLError switch_enable(Context* c, int32_t what, bool on) {
    if (!c) return kCGLBadContext;
    if (what == kCeSurfaceBackingSize) change_backing(c, [&] { c->backing_on = on; });
    return kCGLNoError;
}
CGLError cgl_enable(Context* c, int32_t what) { return switch_enable(c, what, true); }
CGLError cgl_disable(Context* c, int32_t what) { return switch_enable(c, what, false); }
CGLError cgl_is_enabled(Context* c, int32_t what, int32_t* enable) {
    if (!c) return kCGLBadContext;
    std::lock_guard lock(c->mtx);
    if (enable) *enable = what == kCeSurfaceBackingSize && c->backing_on;
    return kCGLNoError;
}
CGLError cgl_update_context(Context* c) { return c ? kCGLNoError : kCGLBadContext; }
CGLError cgl_clear_drawable(Context* c) {
    if (!c) return kCGLBadContext;
    set_view(c, nullptr);
    return kCGLNoError;
}
// Up to Mac OS X 10.6: a drawable without a window, the size of the screen, which is what a view made here says it is.
void fill_screen(Context* c) {
    static void* const s_view = msg(msg(objc::lookup_class("NSView"), "alloc"), "init");
    if (c && !c->view) set_view(c, s_view);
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
void* cgl_get_share_group(Context* c) { return c ? c->egl_context.load() : nullptr; }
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
    case 54: case 76: case 80: *v = 1; break;                            // FullScreen, BackingStore, Window
    case 84: *v = 1; break;                                              // DisplayMask
    case 105: *v = 0x1C01; break;                                        // DepthModes: none, 16, 24 and 32 bits
    case 106: *v = 0x81; break;                                          // StencilModes: none and 8 bits
    // Video / texture memory: in bytes up to Mac OS X 10.6, a number with a sign, so less than is there; in MB after that.
    // Hearts of Iron III reads the first two and warned that it needs 128 MB and has 0 (2027-01-01).
    case 120: case 121: *v = 1 << 30; break;
    case 131: case 132: *v = 4096; break;
    case 122: case 123: *v = 1; break;                                   // vertex and fragment programs run on the GPU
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
    objc::register_method(fmt, "initWithAttributes:", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL, const int32_t* a) {
        return ns_format_init(self, new_pixel_format(a));
    }));
    objc::register_method(fmt, "initWithCGLPixelFormatObj:", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL, PixelFormat* pf) {
        return ns_format_init(self, cgl_retain_pixel_format(pf));
    }));
    objc::register_method(fmt, "CGLPixelFormatObj", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL) -> void* {
        return ns_format(self);
    }));
    objc::register_method(fmt, "numberOfVirtualScreens", ::machlator::x86::host_fn(+[](ObjcObject*, SEL) -> int32_t {
        return 1;
    }));
    objc::register_method(fmt, "getValues:forAttribute:forVirtualScreen:",
                          ::machlator::x86::host_fn(+[](ObjcObject* self, SEL, int32_t* v, uint32_t attr, int32_t) {
                              const PixelFormat* pf = ns_format(self);
                              if (v) *v = pf ? describe(pf, static_cast<int32_t>(attr)) : 0;
                          }));

    objc::ObjcClass* ctx = objc::register_class("NSOpenGLContext", nsobject);
    objc::register_method(ctx, "initWithFormat:shareContext:",
                          ::machlator::x86::host_fn(+[](ObjcObject* self, SEL, void* format, void* share) -> void* {
                              PixelFormat* pf = ns_format(format);
                              CGLError err = kCGLBadPixelFormat;
                              Context* c = pf ? new_context(pf, ns_context(share), err) : nullptr;
                              return ns_context_init(self, c);
                          }));
    objc::register_method(ctx, "initWithCGLContextObj:", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL, Context* c) {
        return ns_context_init(self, cgl_retain_context(c));
    }));
    objc::register_method(ctx, "CGLContextObj", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL) -> void* {
        return ns_context(self);
    }));
    objc::register_method(ctx, "pixelFormat", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL) -> void* {
        Context* c = ns_context(self);
        if (!c) return nullptr;
        void* f = msg(objc::lookup_class("NSOpenGLPixelFormat"), "alloc");
        f = msg(f, "initWithCGLPixelFormatObj:", static_cast<void*>(c->pf));
        return f ? objc::autorelease_object(static_cast<ObjcObject*>(f)) : nullptr;
    }));
    objc::register_method(ctx, "makeCurrentContext", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL) {
        make_current(ns_context(self));
    }));
    objc::register_class_method(ctx, "currentContext", ::machlator::x86::host_fn(+[](ObjcObject*, SEL) -> void* {
        return t_current ? t_current->ns : nullptr;
    }));
    objc::register_class_method(ctx, "clearCurrentContext", ::machlator::x86::host_fn(+[](ObjcObject*, SEL) {
        make_current(nullptr);
    }));
    objc::register_method(ctx, "flushBuffer", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL) {
        flush(ns_context(self));
    }));
    objc::register_method(ctx, "setView:", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL, void* view) {
        if (Context* c = ns_context(self)) set_view(c, view);
    }));
    objc::register_method(ctx, "view", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL) -> void* {
        Context* c = ns_context(self);
        if (!c) return nullptr;
        std::lock_guard lock(c->mtx);
        return c->view;
    }));
    objc::register_method(ctx, "clearDrawable", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL) {
        if (Context* c = ns_context(self)) set_view(c, nullptr);
    }));
    // Up to Mac OS X 10.6, as CGLSetFullScreen.
    objc::register_method(ctx, "setFullScreen", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL) { fill_screen(ns_context(self)); }));
    // The view's size is followed at each flush.
    objc::register_method(ctx, "update", ::machlator::x86::host_fn(+[](ObjcObject*, SEL) {}));
    objc::register_method(ctx, "setValues:forParameter:",
                          ::machlator::x86::host_fn(+[](ObjcObject* self, SEL, const int32_t* v, int64_t param) {
                              cgl_set_parameter(ns_context(self), static_cast<int32_t>(param), v);
                          }));
    objc::register_method(ctx, "getValues:forParameter:",
                          ::machlator::x86::host_fn(+[](ObjcObject* self, SEL, int32_t* v, int64_t param) {
                              cgl_get_parameter(ns_context(self), static_cast<int32_t>(param), v);
                          }));
    objc::register_method(ctx, "currentVirtualScreen", ::machlator::x86::host_fn(+[](ObjcObject*, SEL) -> int32_t {
        return 0;
    }));
    objc::register_method(ctx, "setCurrentVirtualScreen:", ::machlator::x86::host_fn(+[](ObjcObject*, SEL, int32_t) {}));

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
    objc::register_class_method(view, "defaultPixelFormat", ::machlator::x86::host_fn(+[](ObjcObject*, SEL) -> void* {
        static const int32_t kNone[] = {0};
        void* f = msg(msg(objc::lookup_class("NSOpenGLPixelFormat"), "alloc"), "initWithAttributes:", kNone);
        return f ? objc::autorelease_object(static_cast<ObjcObject*>(f)) : nullptr;
    }));
    objc::register_method(view, "initWithFrame:pixelFormat:",
                          ::machlator::x86::host_fn(+[](ObjcObject* self, SEL, NSRect frame, void* format) -> void* {
                              self = static_cast<ObjcObject*>(msg_super(nsview, self, "initWithFrame:", frame));
                              if (self) set(self, &GlView::format, format);
                              return self;
                          }));
    objc::register_method(view, "pixelFormat", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL) -> void* {
        return get(self, &GlView::format);
    }));
    objc::register_method(view, "setPixelFormat:", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL, void* format) {
        set(self, &GlView::format, format);
    }));
    objc::register_method(view, "openGLContext", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL) -> void* {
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
    objc::register_method(view, "setOpenGLContext:", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL, void* c) {
        void* old = get(self, &GlView::context);
        if (old == c) return;
        if (old) msg<void>(old, "clearDrawable");
        if (c) msg<void>(c, "setView:", static_cast<void*>(self));
        set(self, &GlView::context, c);
    }));
    objc::register_method(view, "clearGLContext", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL) {
        if (void* c = get(self, &GlView::context)) msg<void>(c, "clearDrawable");
        set(self, &GlView::context, nullptr);
    }));
    for (const char* s : {"prepareOpenGL", "reshape"}) objc::register_method(view, s, ::machlator::x86::host_fn(+[](ObjcObject*, SEL) {}));
    objc::register_method(view, "update", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL) {
        if (void* c = get(self, &GlView::context)) msg<void>(c, "update");
    }));
    objc::register_method(view, "wantsBestResolutionOpenGLSurface", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL) -> bool {
        std::lock_guard lock(g_tables_mtx);
        const auto it = g_gl_views.find(self);
        return it != g_gl_views.end() && it->second.best_resolution;
    }));
    objc::register_method(view, "setWantsBestResolutionOpenGLSurface:", ::machlator::x86::host_fn(+[](ObjcObject* self, SEL, bool on) {
        std::lock_guard lock(g_tables_mtx);
        state_locked(self).best_resolution = on;
    }));
}

#include "gl_agl.inl"
#include "gl_utility.inl"

}  // namespace

CurrentProfile current_profile() {
    if (!t_current) return CurrentProfile::kNone;
    return t_current->pf->core() ? CurrentProfile::kCore : CurrentProfile::kLegacy;
}

void follow_framebuffer() noexcept {
    if (Context* const c = t_current) follow_binding(egl(), c);
}

void framebuffer_bound(GLenum target, GLuint name) noexcept {
    Context* const c = t_current;
    if (!c || !t_mine.context) return;
    uint64_t names = c->framebuffers.load(std::memory_order_relaxed);
    if (target != GL_READ_FRAMEBUFFER) names = (names & 0xFFFFFFFFu) | uint64_t{name} << 32;
    if (target != GL_DRAW_FRAMEBUFFER) names = (names & ~uint64_t{0xFFFFFFFFu}) | name;
    c->framebuffers.store(names, std::memory_order_relaxed);
    c->framebuffers_in.store(t_mine.context, std::memory_order_release);
}

void framebuffers_deleted(GLsizei n, const GLuint* names) noexcept {
    const Context* const c = t_current;
    if (!c || !names) return;
    for (GLsizei i = 0; i < n; ++i) {
        const uint64_t now = c->framebuffers.load(std::memory_order_relaxed);
        if (names[i] && names[i] == static_cast<GLuint>(now >> 32)) framebuffer_bound(GL_DRAW_FRAMEBUFFER, 0);
        if (names[i] && names[i] == static_cast<GLuint>(now)) framebuffer_bound(GL_READ_FRAMEBUFFER, 0);
    }
}

void arrays_made(GLsizei n, GLuint* names) noexcept {
    Context* const c = t_current;
    const EGLContext here = t_mine.context;
    if (!c || !here || !names) return;
    Arrays& a = c->arrays;
    std::lock_guard lock(a.mtx);
    if (!a.dead.empty()) {
        if (const Egl* const e = egl(); e->DeleteVertexArrays) {
            for (const Arrays::Here& h : a.dead) {
                if (h.context == here) e->DeleteVertexArrays(1, &h.name);
            }
        }
        std::erase_if(a.dead, [here](const Arrays::Here& h) { return h.context == here; });
    }
    bool same = a.only.load(std::memory_order_relaxed) == here || a.made.empty();
    for (GLsizei i = 0; i < n; ++i) {
        const GLuint host = names[i];
        if (!host) continue;
        if (a.made.count(host)) {
            do ++a.next;
            while (a.made.count(a.next));
            names[i] = a.next;
            same = false;
        }
        a.made[names[i]].push_back({here, host});
    }
    if (!a.made.empty()) a.only.store(same ? here : kGone, std::memory_order_release);
}

GLuint array_bound(GLuint name) noexcept {
    Context* const c = t_current;
    if (!c) return name;
    c->arrays.bound.store(name, std::memory_order_release);
    return array_here(egl(), c, name);
}

GLuint array_named(GLuint host) noexcept {
    Context* const c = t_current;
    if (!c || !host || c->arrays.only.load(std::memory_order_acquire) == t_mine.context) return host;
    std::lock_guard lock(c->arrays.mtx);
    for (const auto& [name, all] : c->arrays.made) {
        for (const Arrays::Here& h : all) {
            if (h.context == t_mine.context && h.name == host) return name;
        }
    }
    return host;
}

GLuint array_deleted(GLuint name) noexcept {
    Context* const c = t_current;
    if (!c || !name) return name;
    Arrays& a = c->arrays;
    std::lock_guard lock(a.mtx);
    const auto it = a.made.find(name);
    if (it == a.made.end()) return 0;
    GLuint here = 0;
    for (const Arrays::Here& h : it->second) {
        if (h.context == t_mine.context) here = h.name;
        else a.dead.push_back(h);
    }
    a.made.erase(it);
    GLuint bound = name;
    a.bound.compare_exchange_strong(bound, 0, std::memory_order_acq_rel);
    return here;
}

bool is_array(GLuint name) noexcept {
    Context* const c = t_current;
    if (!c || !name) return false;
    std::lock_guard lock(c->arrays.mtx);
    return c->arrays.made.count(name) != 0;
}

void rows_aligned(GLenum which, GLint bytes) noexcept {
    Context* const c = t_current;
    if (!c || (bytes != 1 && bytes != 2 && bytes != 4 && bytes != 8)) return;
    (which == GL_PACK_ALIGNMENT ? c->pack_alignment : c->unpack_alignment).store(bytes, std::memory_order_relaxed);
}

void viewport_set(GLint x, GLint y, GLsizei width, GLsizei height) noexcept {
    Context* const c = t_current;
    if (!c || width <= 0 || height <= 0 || x + width <= 0 || y + height <= 0) return;
    const auto w = static_cast<uint32_t>(x + width), h = static_cast<uint32_t>(y + height);
    c->viewport.store(uint64_t{w} << 32 | h, std::memory_order_relaxed);
    if (c->framebuffers.load(std::memory_order_relaxed) >> 32 != 0) return;
    const uint64_t so_far = c->frame_extent.load(std::memory_order_relaxed);
    const uint64_t all = uint64_t{std::max(w, static_cast<uint32_t>(so_far >> 32))} << 32 | std::max(h, static_cast<uint32_t>(so_far));
    if (all != so_far) c->frame_extent.store(all, std::memory_order_relaxed);
}

void settle() noexcept {
    const Context* const c = t_current;
    if (c && t_mine.context && !c->shown.load(std::memory_order_relaxed)) work_off(egl());
}

void* current_context() noexcept { return t_current; }
const void* current_share_group() noexcept { return t_current ? t_current->group.get() : nullptr; }
uint32_t new_texture_name() { return t_current ? new_name(t_current, egl()->GenTextures) : 0; }
bool make_context_current(void* context) { return make_current(static_cast<Context*>(context)) == kCGLNoError; }
int lock_context(void* context) { return cgl_lock_context(static_cast<Context*>(context)); }
int unlock_context(void* context) { return cgl_unlock_context(static_cast<Context*>(context)); }

void set_drawn_apart(bool (*drawn_apart)() noexcept) { g_drawn_apart = drawn_apart; }

void before_sleep() noexcept {
    leave_parked();
    follow_drawing();
    const Context* const c = t_current;
    if (c && t_mine.context && (c->helpers.load(std::memory_order_relaxed) > 0 || !c->shown.load(std::memory_order_relaxed))) {
        work_off(egl());
    }
}

void if_wanted() noexcept {
    follow_drawing();
    const Context* const c = t_parked;
    if (!c || c->wanted.load(std::memory_order_relaxed) <= 0) return;
    const int saved = errno;  // the callers are functions that leave it alone
    leave_parked();
    errno = saved;
}

void register_opengl_framework(loader::SymbolResolver& resolver, vk::VkContext* vk_ctx) {
    darwin::set_before_sleep(&before_sleep);
    darwin::set_if_wanted(&if_wanted);
    g_vk = vk_ctx;
    pthread_key_create(&g_thread_key, thread_exit);
    auto reg = [&](const char* name, auto fn) {
        resolver.register_host_library_symbol("OpenGL", name, ::machlator::x86::host_fn(fn));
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
    reg("_CGLSetFullScreen", +[](Context* c) -> int32_t { return fill_screen(c), 0; });
    reg("_CGLSetFullScreenOnDisplay", +[](Context* c, uint32_t) -> int32_t { return fill_screen(c), 0; });
    register_agl(resolver);
    glu::register_all(resolver);
    reg("_CGLTexImageIOSurface2D", &cgl_tex_image_io_surface);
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
    // A first check of the GL without an OpenGL game (Debug switch): a few seconds in, once the game's Vulkan device
    // stands, so Zink takes the same driver.
    if (const char* probe = std::getenv("MACHLATOR_GL_PROBE"); probe && std::strcmp(probe, "1") == 0) {
        std::thread([] {
            std::this_thread::sleep_for(std::chrono::seconds(8));
            probe_opengl();
        }).detach();
    }
}

}  // namespace machlator::gfx::gl
