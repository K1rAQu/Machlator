// No message here returns a structure larger than two registers: the x86-64 message stub below has no form for it.
#include <dlfcn.h>
#include <signal.h>
#include <ucontext.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "audio/audio_shim.hpp"
#include "core/logger.hpp"
#include "frameworks/frameworks_core.hpp"
#include "loader/macho_mapper.hpp"
#include "loader/symbol_resolver.hpp"
#include "objc/objc_runtime.hpp"

namespace machlator::frameworks {
void register_extended_framework_shims(loader::SymbolResolver& resolver);
}

namespace fw = machlator::frameworks;
namespace objc = machlator::objc;
using objc::IMP;
using objc::ObjcClass;
using objc::ObjcObject;
using objc::SEL;

static int g_checks = 0, g_failed = 0;
#define CHECK(x)                                                        \
    do {                                                                \
        ++g_checks;                                                     \
        if (!(x)) {                                                     \
            ++g_failed;                                                 \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x);  \
        }                                                               \
    } while (0)
static void check_text(int line, const std::string& got, const std::string& want) {
    ++g_checks;
    if (got == want) return;
    ++g_failed;
    std::printf("FAILED line %d: got '%s', want '%s'\n", line, got.c_str(), want.c_str());
}
#define CHECK_TEXT(got, want) check_text(__LINE__, got, want)

static std::string g_log;
namespace machlator {
void log_msg(LogLevel, const char*, const char* fmt, ...) {
    char b[4096];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    g_log += b;
    g_log += '\n';
    if (std::getenv("APP_EXTRAS_LOG")) std::printf("    [log] %s\n", b);
}
bool log_first_time(const char*) { return true; }
void flush_log() {}
namespace darwin {
std::string remap_darwin_path(const char* p) { return p ? p : ""; }
int* darwin_errno_ptr() { return &errno; }
}  // namespace darwin
namespace audio {
ChannelLayoutDesc default_channel_layout(uint32_t) { return {}; }
}  // namespace audio
namespace frameworks::av {
void register_pixel_buffer_class(void*) {}
void register_av_object_classes(objc::ObjcClass*) {}
}  // namespace frameworks::av
}  // namespace machlator
extern "C" int dladdr(const void*, Dl_info*) { return 0; }

// --- What the frameworks take from the darwin layer: a main queue, blocks -------------------------------------------
static std::mutex g_queue_mtx;
static std::deque<std::pair<void*, void (*)(void*)>> g_queue;
extern "C" {
uint8_t darwin_dispatch_main_q[256];
void* darwin_dispatch_get_global_queue(long, unsigned long) { return darwin_dispatch_main_q; }
void darwin_dispatch_async_f(void*, void* ctx, void (*fn)(void*)) {
    std::lock_guard lock(g_queue_mtx);
    g_queue.emplace_back(ctx, fn);
}
void darwin_dispatch_drain_main_queue() {
    for (;;) {
        std::pair<void*, void (*)(void*)> job;
        {
            std::lock_guard lock(g_queue_mtx);
            if (g_queue.empty()) return;
            job = g_queue.front();
            g_queue.pop_front();
        }
        job.second(job.first);
    }
}
void darwin_dispatch_set_main_queue_waker(void (*)()) {}
void* darwin_NSConcreteStackBlock[32];
void* darwin_NSConcreteMallocBlock[32];
void* darwin_NSConcreteGlobalBlock[32];
void* darwin_Block_copy(void* b) { return b; }
void darwin_Block_release(void*) {}

// objc_msgSend for x86-64: the arguments go on to the method as they came.
IMP mlr_objc_lookup_imp(void* self, SEL op);
__attribute__((naked)) void* mlr_objc_msgSend(void*, SEL, ...) {
    __asm__(
        "testq %rdi, %rdi\n jz 1f\n"
        "pushq %rbp\n movq %rsp, %rbp\n"
        "pushq %rdi\n pushq %rsi\n pushq %rdx\n pushq %rcx\n pushq %r8\n pushq %r9\n"
        "subq $128, %rsp\n"
        "movups %xmm0, 0(%rsp)\n movups %xmm1, 16(%rsp)\n movups %xmm2, 32(%rsp)\n movups %xmm3, 48(%rsp)\n"
        "movups %xmm4, 64(%rsp)\n movups %xmm5, 80(%rsp)\n movups %xmm6, 96(%rsp)\n movups %xmm7, 112(%rsp)\n"
        "call mlr_objc_lookup_imp\n"
        "movq %rax, %r11\n"
        "movups 0(%rsp), %xmm0\n movups 16(%rsp), %xmm1\n movups 32(%rsp), %xmm2\n movups 48(%rsp), %xmm3\n"
        "movups 64(%rsp), %xmm4\n movups 80(%rsp), %xmm5\n movups 96(%rsp), %xmm6\n movups 112(%rsp), %xmm7\n"
        "addq $128, %rsp\n"
        "popq %r9\n popq %r8\n popq %rcx\n popq %rdx\n popq %rsi\n popq %rdi\n popq %rbp\n"
        "jmp *%r11\n"
        "1:\n xorl %eax, %eax\n xorps %xmm0, %xmm0\n xorps %xmm1, %xmm1\n ret\n");
}
void* mlr_objc_msgSendSuper2(objc::ObjcSuper*, SEL, ...) { std::abort(); }
void* mlr_objc_msgSendSuper(objc::ObjcSuper*, SEL, ...) { std::abort(); }
}

template <typename R = void*, typename... A>
static R msg(const void* obj, const char* sel, A... args) {
    return reinterpret_cast<R (*)(const void*, SEL, A...)>(&objc::mlr_objc_msgSend)(obj, objc::register_selector(sel), args...);
}
static void* cls(const char* name) { return objc::lookup_class(name); }
static machlator::loader::SymbolResolver g_resolver;

// The view of SDL 3's GLES path on ANGLE (Astro Duel 2): the view wants a layer, [view layer] goes to
// eglCreateWindowSurface, and ANGLE's Metal back end takes it only when [layer isKindOfClass:[CALayer class]].
static void register_layers_as_metal_runtime() {
    // As runtime/graphics/metal/metal_runtime_setup_register.inl does it (the Metal runtime is not linked here).
    ObjcClass* nsobj = objc::lookup_class("NSObject");
    ObjcClass* ca_layer = objc::lookup_class("CALayer");
    if (!ca_layer) ca_layer = objc::register_class("CALayer", nsobj);
    ObjcClass* metal = objc::lookup_class("CAMetalLayer");
    if (!metal) metal = objc::register_class("CAMetalLayer", ca_layer, 64);
    else metal->instance_size = std::max<size_t>(metal->instance_size, 64);
    objc::register_class_method(metal, "layer", reinterpret_cast<IMP>(+[](ObjcClass* c, SEL) -> void* {
        return objc::autorelease_object(static_cast<ObjcObject*>(objc::alloc_object(c, 64)));
    }));
}

static void test_view_layer() {
    void* view = msg(msg(cls("NSView"), "alloc"), "init");
    CHECK(view != nullptr);
    msg<void>(view, "setWantsLayer:", true);
    void* layer = msg(view, "layer");
    CHECK(layer != nullptr);
    CHECK(layer == msg(view, "layer"));  // made once
    CHECK(msg<bool>(layer, "isKindOfClass:", cls("CALayer")));
    CHECK(msg<bool>(layer, "isKindOfClass:", cls("CAMetalLayer")));
    // A layer the game set itself stays.
    void* view2 = msg(msg(cls("NSView"), "alloc"), "init");
    void* own = msg(cls("CAMetalLayer"), "layer");
    msg<void>(view2, "setLayer:", own);
    msg<void>(view2, "setWantsLayer:", true);
    CHECK(msg(view2, "layer") == own);
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    fw::set_display_config({2560, 1440, 60.0f, 1.0f});
    objc::register_objc_runtime(g_resolver);
    fw::register_framework_shims(g_resolver);  // as in the app: the frameworks first, then the Metal runtime
    register_layers_as_metal_runtime();
    objc::AutoreleasePoolScope pool;
    test_view_layer();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    std::fflush(stdout);
    _Exit(g_failed ? 1 : 0);
}
