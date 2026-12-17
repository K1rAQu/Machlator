// runtime/frameworks/frameworks_app_extra.inl through the names and messages a game uses: array literals, JSON, sizes,
// NSTask, NSPasteboard, colour space names, IOSurface, a storyboard start-up and MTKView's frames. Run by
// run_app_extras_test.py on the PC (x86-64 Android in WSL); argv[1] is the app folder that script makes.
//
// No message here returns a structure larger than two registers: the x86-64 message stub below has no form for it.
#include <dlfcn.h>
#include <signal.h>
#include <ucontext.h>
#include <unistd.h>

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
static void* str(const std::string& s) { return fw::cf_make_string(s); }
static std::string text(const void* s) { return s ? fw::cf_string_utf8(s) : "<nil>"; }
static machlator::loader::SymbolResolver g_resolver;
template <typename F>
static F sym(const char* lib, const char* name) {
    void* p = g_resolver.resolve(lib, name, true);
    if (!p) std::printf("not registered: %s\n", name);
    return reinterpret_cast<F>(p);
}
static void* constant(const char* lib, const char* name) {
    void** p = sym<void**>(lib, name);
    return p ? *p : nullptr;
}
struct Size {
    double w, h;
};
// A block of one function, as the compiler lays it out.
struct Block {
    void* isa = nullptr;
    int32_t flags = 0, reserved = 0;
    void* invoke;
    void* descriptor = nullptr;
};

// ---------------------------------------------------------------------------------------------------------------------
static void test_literals() {
    // __objc_arrayobj of an image, with the class pointer already bound.
    static void* objects[] = {str("one"), str("two"), str("three")};
    struct Literal {
        void* isa;
        uint64_t count;
        void** objects;
    };
    static Literal arrays[3] = {{cls("NSConstantArray"), 3, objects}, {cls("NSConstantArray"), 1, objects + 1}, {cls("NSConstantArray"), 0, objects}};
    machlator::loader::LoadedImage img;
    img.min_vm = 0x1000;
    img.slide = reinterpret_cast<intptr_t>(arrays) - 0x1000;
    img.span_start = reinterpret_cast<uintptr_t>(arrays);
    img.span_size = sizeof(arrays);
    img.parsed.segments.resize(1);
    img.parsed.segments[0].segname = "__DATA_CONST";
    img.parsed.segments[0].sections.resize(1);
    auto& sec = img.parsed.segments[0].sections[0];
    sec.segname = "__DATA_CONST";
    sec.sectname = "__objc_arrayobj";
    sec.addr = 0x1000;
    sec.size = sizeof(arrays);
    CHECK(img.vm_to_host(0x1000) == arrays);
    objc::register_macho_objc_metadata(img);
    img.span_start = img.span_size = 0;  // not a mapping of its own
    CHECK(msg<uint64_t>(&arrays[0], "count") == 3);
    CHECK_TEXT(text(msg(&arrays[0], "objectAtIndex:", uint64_t{2})), "three");
    CHECK_TEXT(text(msg(&arrays[0], "firstObject")), "one");
    CHECK(msg<uint64_t>(&arrays[1], "count") == 1);
    CHECK_TEXT(text(msg(&arrays[1], "lastObject")), "two");
    CHECK(msg<uint64_t>(&arrays[2], "count") == 0);
    CHECK(fw::cf_kind_of(&arrays[0]) == fw::CfKind::kArray);
    msg(&arrays[0], "retain");
    msg<void>(&arrays[0], "release");
    msg<void>(&arrays[0], "release");
    CHECK(msg<uint64_t>(&arrays[0], "count") == 3);
    void* joined = msg(&arrays[0], "componentsJoinedByString:", str("-"));
    CHECK_TEXT(text(joined), "one-two-three");
    void* yes = sym<void*>("CoreFoundation", "___kCFBooleanTrue");
    CHECK(fw::cf_kind_of(yes) == fw::CfKind::kBoolean && msg<bool>(yes, "boolValue"));
    CHECK(yes == constant("CoreFoundation", "_kCFBooleanTrue"));
}

static void* data_of(const std::string& s) { return msg(cls("NSData"), "dataWithBytes:length:", s.data(), s.size()); }
static void* parse(const std::string& s, uint64_t options, void** error) {
    return msg(cls("NSJSONSerialization"), "JSONObjectWithData:options:error:", data_of(s), options, error);
}
static std::string write(const void* obj, uint64_t options) {
    void* error = nullptr;
    void* d = msg(cls("NSJSONSerialization"), "dataWithJSONObject:options:error:", obj, options, &error);
    if (!d) return error ? "<error>" : "<nil>";
    return std::string(msg<const char*>(d, "bytes"), msg<size_t>(d, "length"));
}
static void test_json() {
    void* error = reinterpret_cast<void*>(1);
    void* d = parse(R"( {"name":"Wraeclast \u00e9\ud83d\ude00\n","list":[1,-2.5,true,false,null,1e3],"o":{"a":{}},"big":9007199254740993} )", 0, &error);
    CHECK(d && !error);
    CHECK_TEXT(text(msg(d, "objectForKey:", str("name"))), "Wraeclast \xC3\xA9\xF0\x9F\x98\x80\n");
    void* list = msg(d, "objectForKey:", str("list"));
    CHECK(msg<uint64_t>(list, "count") == 6);
    CHECK(msg<int>(msg(list, "objectAtIndex:", uint64_t{0}), "intValue") == 1);
    CHECK(msg<double>(msg(list, "objectAtIndex:", uint64_t{1}), "doubleValue") == -2.5);
    CHECK(msg(list, "objectAtIndex:", uint64_t{2}) == constant("CoreFoundation", "_kCFBooleanTrue"));
    CHECK(msg(list, "objectAtIndex:", uint64_t{4}) == msg(cls("NSNull"), "null"));
    CHECK(msg<double>(msg(list, "objectAtIndex:", uint64_t{5}), "doubleValue") == 1000.0);
    CHECK(msg<int64_t>(msg(d, "objectForKey:", str("big")), "longLongValue") == 9007199254740993LL);
    CHECK_TEXT(write(d, 8), "{\"big\":9007199254740993,\"list\":[1,-2.5,true,false,null,1000],\"name\":\"Wraeclast \xC3\xA9\xF0\x9F\x98\x80\\n\",\"o\":{\"a\":{}}}");
    CHECK_TEXT(write(parse(R"({"u":"a/b","n":[0.1,2]})", 0, nullptr), 0), R"({"n":[0.1,2],"u":"a\/b"})");
    CHECK_TEXT(write(parse(R"({"u":[1,{}]})", 0, nullptr), 1), "{\n  \"u\" : [\n    1,\n    {}\n  ]\n}");
    for (const char* bad : {"", "{", "[1,]", "{\"a\" 1}", "{a:1}", "[01]", "[1.]", "[\"\\x\"]", "[\"\\ud800\"]", "[1] x", "[tru]", "5", "\"a\"", "[\"a\nb\"]"}) {
        error = nullptr;
        ++g_checks;
        if (parse(bad, 0, &error) || !error) {
            ++g_failed;
            std::printf("FAILED: taken as JSON: %s\n", bad);
        }
    }
    CHECK(msg<int64_t>(error, "code") == 3840);
    CHECK(msg<int>(parse("5", 4, nullptr), "intValue") == 5);
    CHECK_TEXT(write(str("x"), 0), "<error>");
    CHECK_TEXT(write(str("x"), 4), "\"x\"");
    void* changeable = parse("{\"a\":[1]}", 1, nullptr);
    msg<void>(changeable, "setObject:forKey:", str("v"), str("b"));
    msg<void>(msg(changeable, "objectForKey:", str("a")), "addObject:", str("w"));
    CHECK_TEXT(write(changeable, 0), "{\"a\":[1,\"w\"],\"b\":\"v\"}");
    CHECK(msg<bool>(cls("NSJSONSerialization"), "isValidJSONObject:", changeable));
    CHECK(!msg<bool>(cls("NSJSONSerialization"), "isValidJSONObject:", str("x")));
    std::string deep(600, '[');
    CHECK(!parse(deep + std::string(600, ']'), 0, &error));
}

static void test_sizes() {
    const auto file = [](int64_t n) { return text(msg(cls("NSByteCountFormatter"), "stringFromByteCount:countStyle:", n, int64_t{0})); };
    CHECK_TEXT(file(0), "Zero KB");
    CHECK_TEXT(file(1), "1 byte");
    CHECK_TEXT(file(512), "512 bytes");
    CHECK_TEXT(file(4321), "4 KB");
    CHECK_TEXT(file(5250000), "5.2 MB");
    CHECK_TEXT(file(5000000), "5 MB");
    CHECK_TEXT(file(31234567890), "31.23 GB");
    void* f = msg(msg(cls("NSByteCountFormatter"), "alloc"), "init");
    msg<void>(f, "setCountStyle:", int64_t{3});
    CHECK_TEXT(text(msg(f, "stringFromByteCount:", int64_t{3} << 30)), "3 GB");
    msg<void>(f, "setAllowedUnits:", uint64_t{4});  // MB only
    CHECK_TEXT(text(msg(f, "stringFromByteCount:", int64_t{3} << 30)), "3072 MB");
    msg<void>(f, "setIncludesUnit:", false);
    CHECK_TEXT(text(msg(f, "stringFromByteCount:", int64_t{1} << 19)), "0.5");
    msg<void>(f, "release");
}

static int g_ended = 0;
static void test_tasks_and_pasteboard() {
    void* t = msg(msg(cls("NSTask"), "alloc"), "init");
    msg<void>(t, "setLaunchPath:", str("/usr/bin/open"));
    void* args = msg(cls("NSArray"), "arrayWithObject:", str("-a"));
    msg<void>(t, "setArguments:", args);
    CHECK(msg(t, "arguments") == args);
    static Block ended{.invoke = reinterpret_cast<void*>(+[](Block*, void* task) { g_ended = msg<int>(task, "terminationStatus"); })};
    msg<void>(t, "setTerminationHandler:", static_cast<void*>(&ended));
    g_log.clear();
    msg<void>(t, "launch");
    CHECK(g_ended == 0);  // never inside the call
    CHECK(g_log.find("/usr/bin/open") != std::string::npos);
    darwin_dispatch_drain_main_queue();
    CHECK(g_ended == 127);
    CHECK(!msg<bool>(t, "isRunning"));
    void* error = nullptr;
    void* t2 = msg(msg(cls("NSTask"), "alloc"), "init");
    CHECK(!msg<bool>(t2, "launchAndReturnError:", &error) && msg<int64_t>(error, "code") == 4);
    msg<void>(t, "release");
    msg<void>(t2, "release");

    void* pb = msg(cls("NSPasteboard"), "generalPasteboard");
    void* kind = str("public.utf8-plain-text");
    CHECK(!msg(pb, "stringForType:", kind));
    const int64_t before = msg<int64_t>(pb, "changeCount");
    msg<int64_t>(pb, "clearContents");
    CHECK(msg<int64_t>(pb, "changeCount") == before + 1);
    CHECK(msg<bool>(pb, "setString:forType:", str("exalted"), kind));
    CHECK_TEXT(text(msg(pb, "stringForType:", kind)), "exalted");
    CHECK_TEXT(text(msg(pb, "stringForType:", str("NSStringPboardType"))), "exalted");
    CHECK(msg<uint64_t>(msg(pb, "types"), "count") == 1);
    CHECK(msg<size_t>(msg(pb, "dataForType:", kind), "length") == 7);
    void* classes = msg(cls("NSArray"), "arrayWithObject:", cls("NSString"));
    CHECK(msg<bool>(pb, "canReadObjectForClasses:options:", classes, static_cast<void*>(nullptr)));
    CHECK_TEXT(text(msg(msg(pb, "readObjectsForClasses:options:", classes, static_cast<void*>(nullptr)), "firstObject")), "exalted");

    void* panel = msg(cls("NSOpenPanel"), "openPanel");
    msg<void>(panel, "setCanChooseFiles:", true);
    CHECK(msg<int64_t>(panel, "runModal") == 0);
    CHECK(msg<uint64_t>(msg(panel, "URLs"), "count") == 0);
    CHECK(msg<uint64_t>(msg(msg(cls("NSFontManager"), "sharedFontManager"), "availableFonts"), "count") == 0);
}

static void test_core_functions() {
    const auto create = sym<void* (*)(void*)>("CoreGraphics", "_CGColorSpaceCreateWithName");
    const auto name = sym<void* (*)(void*)>("CoreGraphics", "_CGColorSpaceGetName");
    for (const char* n : {"_kCGColorSpaceITUR_2100_PQ", "_kCGColorSpaceITUR_2100_HLG", "_kCGColorSpaceDCIP3", "_kCGColorSpaceAdobeRGB1998",
                          "_kCGColorSpaceExtendedLinearDisplayP3", "_kCGColorSpaceExtendedLinearITUR_2020"}) {
        CHECK_TEXT(text(name(create(constant("CoreGraphics", n)))), n + 1);
    }
    CHECK(fw::cg_colorspace_transfer(create(constant("CoreGraphics", "_kCGColorSpaceITUR_2100_PQ"))) == fw::CgTransfer::Pq);
    CHECK(fw::cg_colorspace_transfer(create(constant("CoreGraphics", "_kCGColorSpaceExtendedLinearITUR_2020"))) == fw::CgTransfer::ExtendedLinear);
    void* dci = create(constant("CoreGraphics", "_kCGColorSpaceDCIP3"));
    CHECK(fw::cg_colorspace_transfer(dci) == fw::CgTransfer::Other);
    CHECK(create(constant("CoreGraphics", "_kCGColorSpaceDCIP3")) == dci && create(constant("CoreGraphics", "_kCGColorSpaceAdobeRGB1998")) != dci);
    CHECK(fw::cg_colorspace_transfer(reinterpret_cast<void*>(0x1234)) == fw::CgTransfer::Unknown);
    CHECK(name(reinterpret_cast<void*>(0x1234)) == nullptr);
    CHECK_TEXT(text(constant("QuartzCore", "_kCAGravityBottomRight")), "bottomRight");

    const double now = sym<double (*)()>("CoreFoundation", "_CFAbsoluteTimeGetCurrent")();
    CHECK(now > 8e8 && now < 4e9);
    void* source = msg(cls("NSMutableDictionary"), "dictionary");
    msg<void>(source, "setObject:forKey:", str("v"), str("k"));
    void* copy = sym<void* (*)(void*, long, void*)>("CoreFoundation", "_CFDictionaryCreateMutableCopy")(nullptr, 0, source);
    msg<void>(source, "removeAllObjects");
    CHECK_TEXT(text(msg(copy, "objectForKey:", str("k"))), "v");

    // CFArrayApplyFunction: the range goes by in two registers; the applier may empty the array it is called over.
    using Applier = void (*)(const void*, void*);
    const auto apply = sym<void (*)(void*, long, long, Applier, void*)>("CoreFoundation", "_CFArrayApplyFunction");
    void* list = msg(cls("NSMutableArray"), "array");
    for (const char* s : {"a", "b", "c"}) msg<void>(list, "addObject:", str(s));
    const auto walk = [&](void* array, long location, long length) {
        std::string got;
        apply(array, location, length, +[](const void* v, void* ctx) { *static_cast<std::string*>(ctx) += text(v); }, &got);
        return got;
    };
    CHECK_TEXT(walk(list, 0, 3), "abc");
    CHECK_TEXT(walk(list, 1, 1), "b");
    CHECK_TEXT(walk(list, 1, 100), "bc");
    CHECK_TEXT(walk(list, 1, INT64_MAX), "bc");
    CHECK_TEXT(walk(list, 3, 1) + walk(list, -1, 2) + walk(list, 0, 0) + walk(nullptr, 0, 1) + walk(str("text"), 0, 1), "");
    static int calls;
    calls = 0;
    apply(list, 0, 3, +[](const void*, void* array) { ++calls; msg<void>(array, "removeAllObjects"); }, list);
    CHECK(calls == 3 && msg<uint64_t>(list, "count") == 0);
    apply(list, 0, 3, nullptr, nullptr);
    const auto alert = sym<int32_t (*)(double, uint64_t, void*, void*, void*, void*, void*, void*, void*, void*, uint64_t*)>("CoreFoundation", "_CFUserNotificationDisplayAlert");
    uint64_t response = 9;
    g_log.clear();
    CHECK(alert(0.0, 0, nullptr, nullptr, nullptr, str("Header"), str("Broken"), str("OK"), nullptr, nullptr, &response) == 0);
    CHECK(response == 0 && g_log.find("'Header' | 'Broken'") != std::string::npos);

    // Two planes of a video frame.
    const auto number = [](int v) { return msg(cls("NSNumber"), "numberWithInt:", v); };
    const auto dict = [&](std::initializer_list<std::pair<const char*, void*>> kv) {
        void* d = msg(cls("NSMutableDictionary"), "dictionary");
        for (const auto& [k, v] : kv) msg<void>(d, "setObject:forKey:", v, constant("IOSurface", k));
        return d;
    };
    void* planes = msg(cls("NSMutableArray"), "array");
    msg<void>(planes, "addObject:", dict({{"_kIOSurfacePlaneWidth", number(1920)}, {"_kIOSurfacePlaneHeight", number(1080)}, {"_kIOSurfacePlaneBytesPerElement", number(1)}}));
    msg<void>(planes, "addObject:", dict({{"_kIOSurfacePlaneWidth", number(960)}, {"_kIOSurfacePlaneHeight", number(540)}, {"_kIOSurfacePlaneBytesPerElement", number(2)}}));
    const auto make = sym<void* (*)(void*)>("IOSurface", "_IOSurfaceCreate");
    void* s = make(dict({{"_kIOSurfaceWidth", number(1920)}, {"_kIOSurfaceHeight", number(1080)}, {"_kIOSurfacePlaneInfo", planes}}));
    using Get = size_t (*)(void*);
    using GetPlane = size_t (*)(void*, size_t);
    CHECK(s && sym<Get>("IOSurface", "_IOSurfaceGetWidth")(s) == 1920 && sym<Get>("IOSurface", "_IOSurfaceGetPlaneCount")(s) == 2);
    CHECK(sym<GetPlane>("IOSurface", "_IOSurfaceGetHeightOfPlane")(s, 1) == 540);
    CHECK(sym<GetPlane>("IOSurface", "_IOSurfaceGetBytesPerElementOfPlane")(s, 1) == 2);
    CHECK(sym<GetPlane>("IOSurface", "_IOSurfaceGetElementWidthOfPlane")(s, 1) == 1);
    CHECK(sym<Get>("IOSurface", "_IOSurfaceGetAllocSize")(s) == 1920 * 1080 + 1920 * 540);
    const auto base = sym<uint8_t* (*)(void*, size_t)>("IOSurface", "_IOSurfaceGetBaseAddressOfPlane");
    CHECK(base(s, 1) - base(s, 0) == 1920 * 1080);
    std::memset(base(s, 0), 7, 1920 * 1080 + 1920 * 540);
    void* plain = make(dict({{"_kIOSurfaceWidth", number(10)}, {"_kIOSurfaceHeight", number(3)}, {"_kIOSurfaceBytesPerElement", number(4)}}));
    CHECK(plain && sym<Get>("IOSurface", "_IOSurfaceGetPlaneCount")(plain) == 0 && sym<GetPlane>("IOSurface", "_IOSurfaceGetWidthOfPlane")(plain, 0) == 10);
    CHECK(make(dict({{"_kIOSurfaceWidth", number(0)}, {"_kIOSurfaceHeight", number(0)}})) == nullptr);
    msg<void>(s, "release");
    msg<void>(plain, "release");
    for (const char* n : {"_IOSurfaceGetBytesPerElement", "_IOSurfaceGetElementHeight", "_IOSurfaceGetElementHeightOfPlane", "_IOSurfaceGetElementWidth",
                          "_IOSurfaceGetHeight", "_kIOSurfaceIsGlobal", "_kIOSurfacePlaneElementHeight", "_kIOSurfacePlaneElementWidth"}) {
        CHECK(g_resolver.resolve("IOSurface", n, true) != nullptr);
    }
    CHECK_TEXT(text(constant("AppKit", "_NSWindowDidBecomeMainNotification")), "NSWindowDidBecomeMainNotification");
}

// --- A start-up from a storyboard, and the frames of the MTKView in it ----------------------------------------------
using LinkCallback = int32_t (*)(void*, const void*, const void*, uint64_t, uint64_t*, void*);
static LinkCallback g_link_callback = nullptr;
static void* g_link_context = nullptr;
static bool g_link_runs = false;
static int g_loaded = 0, g_frames = 0, g_launched = 0, g_drawables = 0, g_awake = 0, g_appeared = 0;
static std::string g_events;
static Size g_told{};
static void* g_view = nullptr;
static void* g_drawable = nullptr;
static void* g_delegate_of_view = nullptr;

static ObjcClass* game_class(const char* name, const char* super) {
    ObjcClass* c = objc::register_class(name, objc::lookup_class(super));
    c->from_game = true;
    return c;
}
static void make_game_classes() {
    ObjcClass* app = game_class("AppDelegate", "NSObject");
    objc::register_method(app, "applicationDidFinishLaunching:", reinterpret_cast<IMP>(+[](void*, SEL, void*) { ++g_launched; g_events += "launched "; }));
    game_class("GameWindow", "NSWindow");
    game_class("LoginPanel", "NSView");
    ObjcClass* vc = game_class("ClientViewController", "NSViewController");
    objc::register_method(vc, "viewDidLoad", reinterpret_cast<IMP>(+[](void* self, SEL) {
        ++g_loaded;
        g_events += "loaded ";
        g_view = msg(self, "view");
        msg<void>(g_view, "setDelegate:", self);
        g_delegate_of_view = self;
    }));
    objc::register_method(vc, "awakeFromNib", reinterpret_cast<IMP>(+[](void*, SEL) { ++g_awake; }));
    objc::register_method(vc, "viewDidAppear", reinterpret_cast<IMP>(+[](void*, SEL) { ++g_appeared; }));
    objc::register_method(vc, "drawInMTKView:", reinterpret_cast<IMP>(+[](void*, SEL, void* view) {
        ++g_frames;
        g_drawable = msg(view, "currentDrawable");
        if (msg(view, "currentDrawable") != g_drawable) g_events += "another-drawable ";
    }));
    objc::register_method(vc, "mtkView:drawableSizeWillChange:", reinterpret_cast<IMP>(+[](void*, SEL, void*, Size s) { g_told = s; g_events += "size "; }));
    // The layer of the Metal part, as far as the view uses it.
    ObjcClass* layer = objc::lookup_class("CAMetalLayer");
    objc::register_class_method(layer, "layer", reinterpret_cast<IMP>(+[](ObjcClass* c, SEL) -> void* { return objc::alloc_object(c, sizeof(ObjcObject)); }));
    objc::register_method(layer, "nextDrawable", reinterpret_cast<IMP>(+[](void*, SEL) -> void* {
        ++g_drawables;
        return objc::alloc_object(objc::lookup_class("NSObject"), sizeof(ObjcObject));
    }));
    const auto reg = [](const char* name, auto fn) { g_resolver.register_host_library_symbol("CoreVideo", name, reinterpret_cast<void*>(fn)); };
    reg("_CVDisplayLinkCreateWithActiveCGDisplays", +[](void** out) -> int32_t { *out = &g_link_runs; return 0; });
    reg("_CVDisplayLinkSetOutputCallback", +[](void*, LinkCallback cb, void* ctx) -> int32_t { g_link_callback = cb; g_link_context = ctx; return 0; });
    reg("_CVDisplayLinkStart", +[](void*) -> int32_t { g_link_runs = true; return 0; });
    reg("_CVDisplayLinkStop", +[](void*) -> int32_t { g_link_runs = false; return 0; });
}
static void tick(int n) {
    for (int i = 0; i < n; ++i) {
        uint64_t out = 0;
        if (g_link_runs) g_link_callback(nullptr, nullptr, nullptr, 0, &out, g_link_context);
    }
}
static void test_storyboard() {
    make_game_classes();
    fw::set_run_loop_max_ms(60);
    g_log.clear();
    const auto app_main = sym<int (*)(int, const char**)>("AppKit", "_NSApplicationMain");
    const char* argv[] = {"game"};
    app_main(1, argv);
    CHECK(g_launched == 1 && g_loaded == 1 && g_appeared == 1);
    CHECK(g_events.rfind("loaded launched", 0) == 0 || g_events.rfind("loaded size launched", 0) == 0);
    void* window = msg(msg(cls("NSApplication"), "sharedApplication"), "keyWindow");
    CHECK(window && std::string(objc::object_class(window)->name) == "GameWindow");
    CHECK(g_view && std::string(objc::object_class(g_view)->name) == "MTKView");
    CHECK(msg(window, "contentView") == g_view);
    CHECK(msg(g_view, "layer") && std::string(objc::object_class(msg(g_view, "layer"))->name) == "CAMetalLayer");
    CHECK(msg(g_view, "layer") == msg(g_view, "layer"));
    CHECK(g_told.w == 2560.0 && g_told.h == 1440.0);

    // By identifier, from the code.
    void* sb = msg(cls("NSStoryboard"), "storyboardWithName:bundle:", str("Main"), static_cast<void*>(nullptr));
    void* client = msg(sb, "instantiateControllerWithIdentifier:", str("Client"));
    CHECK(client && std::string(objc::object_class(client)->name) == "ClientViewController");
    void* login = msg(sb, "instantiateControllerWithIdentifier:", str("Login"));
    CHECK(login && std::string(objc::object_class(login)->name) == "NSViewController");
    CHECK(std::string(objc::object_class(msg(login, "view"))->name) == "LoginPanel");
    void* first = msg(sb, "instantiateInitialController");
    CHECK(first && std::string(objc::object_class(first)->name) == "NSWindowController");
    void* none = msg(cls("NSStoryboard"), "storyboardWithName:bundle:", str("Nothing"), static_cast<void*>(nullptr));
    CHECK(none && !msg(none, "instantiateInitialController"));
    CHECK(std::string(objc::object_class(msg(none, "instantiateControllerWithIdentifier:", str("ClientViewController")))->name) == "ClientViewController");
    darwin_dispatch_drain_main_queue();
}
// The mouse and the typed text of a game that takes them in its view controller (Path of Exile).
static std::string g_input;
static void test_input_of_a_controller(void* window, void* vc) {
    ObjcClass* c = objc::lookup_class("ClientViewController");
    for (const char* sel : {"mouseDown:", "mouseUp:", "mouseMoved:", "scrollWheel:"}) {
        objc::register_method(c, sel, reinterpret_cast<IMP>(+[](void*, SEL s, void*) { g_input += std::string(s) + " "; }));
    }
    objc::register_method(c, "keyDown:", reinterpret_cast<IMP>(+[](void* self, SEL, void* e) {
        msg<void>(self, "interpretKeyEvents:", msg(cls("NSArray"), "arrayWithObject:", e));
    }));
    objc::register_method(c, "insertText:", reinterpret_cast<IMP>(+[](void*, SEL, void* s) { g_input += "text=" + text(s) + " "; }));
    objc::register_method(c, "insertText:replacementRange:", reinterpret_cast<IMP>(+[](void*, SEL, void*, uint64_t, uint64_t) { g_input += "wrong "; }));
    void* app = msg(cls("NSApplication"), "sharedApplication");
    const auto pump = [&] {
        g_input.clear();
        while (void* e = msg(app, "nextEventMatchingMask:untilDate:inMode:dequeue:", ~uint64_t{0}, static_cast<void*>(nullptr),
                             static_cast<void*>(nullptr), true)) {
            msg<void>(app, "sendEvent:", e);
        }
        return g_input;
    };
    void* view = msg(vc, "view");
    CHECK(msg(view, "nextResponder") == vc && msg(vc, "nextResponder") == window);
    pump();
    fw::push_mouse_move_absolute(0.25f, 0.25f);
    CHECK_TEXT(pump(), "mouseMoved: ");
    fw::push_mouse_button(fw::kMouseLeft, true);
    fw::push_mouse_button(fw::kMouseLeft, false);
    CHECK_TEXT(pump(), "mouseDown: mouseUp: ");
    fw::push_mouse_scroll(0.0f, 1.0f);
    CHECK_TEXT(pump(), "scrollWheel: ");
    msg<bool>(window, "makeFirstResponder:", vc);
    fw::push_key(0, true);  // kVK_ANSI_A
    fw::push_key(0, false);
    CHECK_TEXT(pump(), "text=a ");
}
// Opened by the program, as Path of Exile does in -applicationDidFinishLaunching:.
static void test_code_storyboard() {
    const auto name_of = [](void* o) { return std::string(o ? objc::object_class(o)->name : "nil"); };
    g_loaded = g_awake = g_appeared = 0;
    g_log.clear();
    void* sb = msg(cls("NSStoryboard"), "storyboardWithName:bundle:", str("Client"), static_cast<void*>(nullptr));
    void* wc = msg(sb, "instantiateInitialController");
    CHECK_TEXT(name_of(wc), "NSWindowController");
    msg<void>(wc, "loadWindow");
    CHECK(msg<bool>(wc, "isWindowLoaded"));
    void* w = msg(wc, "window");
    CHECK_TEXT(name_of(w), "NSWindow");
    CHECK(msg(w, "windowController") == wc && msg(wc, "storyboard") == sb);
    void* vc = msg(w, "contentViewController");
    CHECK_TEXT(name_of(vc), "ClientViewController");
    CHECK(msg(wc, "contentViewController") == vc && msg(vc, "storyboard") == sb);
    CHECK_TEXT(name_of(msg(vc, "view")), "MTKView");
    CHECK(msg(w, "contentView") == msg(vc, "view"));
    CHECK(g_loaded == 1 && g_awake == 1);
    CHECK(g_appeared == 0 && !msg<bool>(w, "isVisible"));  // not on screen yet
    msg<void>(wc, "showWindow:", static_cast<void*>(nullptr));
    CHECK(g_appeared == 1 && msg<bool>(w, "isVisible"));
    msg<void>(w, "orderFront:", static_cast<void*>(nullptr));
    CHECK(g_appeared == 1);
    CHECK(g_log.find("ClientViewController.loginPanel = LoginPanel") != std::string::npos);
    CHECK(g_log.find("NSButton.login: = LoginPanel") != std::string::npos);
    CHECK(g_log.find("Unimplemented") == std::string::npos);
    darwin_dispatch_drain_main_queue();
    test_input_of_a_controller(w, vc);
}
static void test_view_frames() {
    // The view of the start-up draws through its delegate at every tick of the display link, on the main queue.
    CHECK(g_link_runs && g_link_callback);
    g_frames = g_drawables = 0;
    tick(1);
    CHECK(g_frames == 0);  // not on the link's thread
    darwin_dispatch_drain_main_queue();
    CHECK(g_frames == 1 && g_drawables == 1);
    tick(3);  // the main thread was busy: one frame, not three
    darwin_dispatch_drain_main_queue();
    CHECK(g_frames == 2 && g_drawables == 2);
    CHECK(g_events.find("another-drawable") == std::string::npos);

    void* v = msg(msg(cls("MTKView"), "alloc"), "initWithFrame:device:", 0.0, 0.0, 10.0, 10.0, static_cast<void*>(nullptr));
    CHECK(v && msg<int64_t>(v, "preferredFramesPerSecond") == 60 && msg<uint64_t>(v, "colorPixelFormat") == 80 && !msg<bool>(v, "isPaused"));
    msg<void>(v, "setDrawableSize:", Size{640.0, 360.0});
    CHECK(msg<Size>(v, "drawableSize").w == 640.0);
    g_link_runs = false;
    darwin_dispatch_drain_main_queue();
    CHECK(!g_link_runs);  // nothing draws into it: no display link
    msg<void>(v, "setDelegate:", g_delegate_of_view);
    g_told = {};
    darwin_dispatch_drain_main_queue();
    CHECK(g_told.w == 640.0 && g_link_runs);
    CHECK(msg(v, "delegate") == g_delegate_of_view);
    g_frames = 0;
    msg<void>(v, "setPreferredFramesPerSecond:", int64_t{30});
    darwin_dispatch_drain_main_queue();
    for (int i = 0; i < 6; ++i) {
        tick(1);
        darwin_dispatch_drain_main_queue();
    }
    CHECK(g_frames == 3);
    msg<void>(v, "setPaused:", true);
    darwin_dispatch_drain_main_queue();
    CHECK(!g_link_runs);
    msg<void>(v, "draw");
    CHECK(g_frames == 4);
    msg<void>(v, "setPaused:", false);
    darwin_dispatch_drain_main_queue();
    CHECK(g_link_runs);
    tick(2);
    msg<void>(v, "release");  // with a frame on its way
    CHECK(!g_link_runs);
    darwin_dispatch_drain_main_queue();
    CHECK(g_frames == 4);
}

// --- A window of controls made in code, drawn by the launcher as a form (frameworks_controls.inl) --------------------
struct Rect {
    double x, y, w, h;
};
static std::string g_form, g_clicked;
static int g_forms = 0;
// The id of the item whose text is `t` in the form's JSON.
static int form_id(const std::string& t) {
    const size_t at = g_form.find("\"t\":\"" + t + "\"");
    const size_t id = at == std::string::npos ? at : g_form.rfind("{\"id\":", at);
    return id == std::string::npos ? -1 : std::atoi(g_form.c_str() + id + 6);
}
static int form_id_of_kind(const char* kind) {
    const size_t at = g_form.find(std::string("\"k\":\"") + kind + "\"");
    const size_t id = at == std::string::npos ? at : g_form.rfind("{\"id\":", at);
    return id == std::string::npos ? -1 : std::atoi(g_form.c_str() + id + 6);
}
static void test_forms() {
    fw::set_ui_form_sink(+[](const char* json) {
        g_form = json;
        ++g_forms;
    });
    darwin_dispatch_drain_main_queue();
    g_forms = 0;
    ObjcClass* opts = game_class("OptionsController", "NSObject");
    objc::register_method(opts, "playClicked:", reinterpret_cast<IMP>(+[](void*, SEL, void*) { g_clicked += "play "; }));
    objc::register_method(opts, "qualityChanged:", reinterpret_cast<IMP>(+[](void*, SEL, void* sender) {
        g_clicked += "quality=" + std::to_string(msg<int64_t>(sender, "indexOfSelectedItem")) + " ";
    }));
    void* target = msg(msg(cls("OptionsController"), "alloc"), "init");
    void* w = msg(msg(cls("NSWindow"), "alloc"), "initWithContentRect:styleMask:backing:defer:", Rect{0.0, 0.0, 480.0, 300.0},
                  uint64_t{3}, uint64_t{2}, false);
    msg<void>(w, "setTitle:", str("Options"));
    void* content = msg(w, "contentView");
    CHECK(content != nullptr);
    void* label = msg(cls("NSTextField"), "labelWithString:", str("Quality"));
    msg<void>(label, "setFrame:", Rect{20.0, 250.0, 100.0, 20.0});
    msg<void>(content, "addSubview:", label);
    void* pop = msg(msg(cls("NSPopUpButton"), "alloc"), "initWithFrame:pullsDown:", Rect{130.0, 248.0, 200.0, 24.0}, false);
    void* names = msg(cls("NSMutableArray"), "array");
    msg<void>(names, "addObject:", str("Low"));
    msg<void>(names, "addObject:", str("High"));
    msg<void>(pop, "addItemsWithTitles:", names);
    msg<void>(pop, "selectItemAtIndex:", int64_t{1});
    msg<void>(pop, "setTarget:", target);
    msg<void>(pop, "setAction:", objc::register_selector("qualityChanged:"));
    msg<void>(content, "addSubview:", pop);
    void* pass = msg(msg(cls("NSSecureTextField"), "alloc"), "initWithFrame:", Rect{20.0, 200.0, 200.0, 22.0});
    msg<void>(pass, "setStringValue:", str("hunter2"));
    msg<void>(content, "addSubview:", pass);
    void* play = msg(cls("NSButton"), "buttonWithTitle:target:action:", str("Play"), target, objc::register_selector("playClicked:"));
    msg<void>(play, "setKeyEquivalent:", str("\r"));
    msg<void>(play, "setFrame:", Rect{380.0, 20.0, 80.0, 30.0});
    msg<void>(content, "addSubview:", play);
    darwin_dispatch_drain_main_queue();
    CHECK(g_forms == 0);  // not on screen yet
    msg<void>(w, "makeKeyAndOrderFront:", static_cast<void*>(nullptr));
    darwin_dispatch_drain_main_queue();
    CHECK(g_forms == 1);
    CHECK(g_form.find("\"title\":\"Options\"") != std::string::npos);
    CHECK(g_form.find("\"w\":480.000,\"h\":300.000") != std::string::npos);
    CHECK(g_form.find("\"items\":[\"Low\",\"High\"],\"sel\":1") != std::string::npos);
    CHECK(g_form.find("\"k\":\"secure\"") != std::string::npos);
    CHECK(g_form.find("hunter2") == std::string::npos);  // a password never leaves the game
    CHECK(g_form.find("\"def\":1") != std::string::npos);
    const int label_id = form_id("Quality");
    CHECK(label_id > 0 && g_form.find("{\"id\":" + std::to_string(label_id) + ",\"k\":\"label\",\"x\":20.000,\"y\":30.000") != std::string::npos);
    g_clicked.clear();
    fw::ui_form_event(form_id("Play"), 1, "", 0.0);
    darwin_dispatch_drain_main_queue();
    CHECK_TEXT(g_clicked, "play ");
    fw::ui_form_event(form_id_of_kind("popup"), 4, "", 0.0);
    darwin_dispatch_drain_main_queue();
    CHECK_TEXT(g_clicked, "play quality=0 ");
    CHECK(g_form.find("\"sel\":0") != std::string::npos);
    const int forms = g_forms;
    fw::ui_form_event(form_id_of_kind("secure"), 2, "s3cret", 0.0);
    darwin_dispatch_drain_main_queue();
    CHECK_TEXT(text(msg(pass, "stringValue")), "s3cret");
    CHECK(g_forms == forms && g_form.find("s3cret") == std::string::npos);
    // The game's own picture takes the window: no form any more.
    ObjcClass* mv = game_class("GameMetalView", "NSView");
    objc::register_method(mv, "makeBackingLayer", reinterpret_cast<IMP>(+[](void*, SEL) -> void* { return nullptr; }));
    void* metal = msg(msg(cls("GameMetalView"), "alloc"), "initWithFrame:", Rect{0.0, 0.0, 480.0, 300.0});
    msg<void>(w, "setContentView:", metal);
    darwin_dispatch_drain_main_queue();
    CHECK(g_form.empty() && g_forms == forms + 1);
    msg<void>(w, "close");
    darwin_dispatch_drain_main_queue();
    CHECK(g_log.find("Unimplemented") == std::string::npos);
    fw::set_ui_form_sink(nullptr);
}

// Where it crashed, for llvm-addr2line: a call into what was left unlinked ends at address 0, its caller is on the stack.
static void on_crash(int, siginfo_t* info, void* raw) {
    const auto& regs = static_cast<ucontext_t*>(raw)->uc_mcontext.gregs;
    const auto* sp = reinterpret_cast<const uint64_t*>(regs[REG_RSP]);
    std::printf("CRASH: address %p, pc 0x%llx, stack: 0x%llx 0x%llx 0x%llx 0x%llx\n", info->si_addr, static_cast<unsigned long long>(regs[REG_RIP]),
                static_cast<unsigned long long>(sp[0]), static_cast<unsigned long long>(sp[1]), static_cast<unsigned long long>(sp[2]),
                static_cast<unsigned long long>(sp[3]));
    _exit(3);
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    struct sigaction sa{};
    sa.sa_sigaction = &on_crash;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, nullptr);
    fw::set_display_config({2560, 1440, 60.0f, 1.0f});
    fw::set_app_paths(argv[1], "/tmp");
    fw::set_app_identity("test.game", "game");
    objc::register_objc_runtime(g_resolver);
    fw::register_framework_shims(g_resolver);
    fw::register_extended_framework_shims(g_resolver);
    fw::register_foundation_extras(g_resolver);
    objc::AutoreleasePoolScope pool;
    test_literals();
    test_json();
    test_sizes();
    test_tasks_and_pasteboard();
    test_core_functions();
    test_storyboard();
    test_code_storyboard();
    test_view_frames();
    g_log.clear();
    test_forms();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    std::fflush(stdout);
    _Exit(g_failed ? 1 : 0);
}
