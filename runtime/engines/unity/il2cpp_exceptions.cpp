// IL2CPP games (Unity, GameAssembly.dylib): their managed exceptions, described in the log. A managed exception travels
// as a C++ throw of Il2CppExceptionWrapper, whose only member is the Il2CppException*. The type alone says nothing
// (Disco Elysium, 0.1.92 log 001730: two throws before the crash, no type or message). The game's own IL2CPP exports
// format it: type, message and the managed stack. The first 32 throws are described. Found by the names of IL2CPP's
// public interface, so it holds for any IL2CPP game. (In darwin/libcxx_bridge.cpp up to 0.4.13; the core now only
// passes its throws on: darwin::set_throw_observer.)

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "../../core/logger.hpp"
#include "../../darwin/darwin_abi.hpp"
#include "../../game/engine_module.hpp"
#include "../../loader/dyld_compat.hpp"

extern "C" char** darwin_backtrace_symbols(void* const* addrs, int n);  // darwin_sysctl_env.cpp (C linkage)

namespace machlator::engines::unity {
namespace {

constexpr const char* kTag = "MLR_CXX";

using FormatFn = void (*)(const void* ex, char* out, int size);
struct FrameInfo {
    const void* method;
    uintptr_t raw_ip;
};
using WalkFn = void (*)(void (*)(const FrameInfo*, void*), void*);
using MethodNameFn = const char* (*)(const void*);
using MethodClassFn = const void* (*)(const void*);
using ClassNameFn = const char* (*)(const void*);

// GameAssembly.dylib's exports, written once before the observer is set.
FormatFn g_format = nullptr;
FormatFn g_trace = nullptr;
WalkFn g_walk = nullptr;
MethodNameFn g_mname = nullptr;
MethodClassFn g_mclass = nullptr;
ClassNameFn g_cname = nullptr;
ClassNameFn g_cns = nullptr;

void describe(void* thrown, const char* type_name) {
    if (!thrown || !type_name || std::strcmp(type_name, "22Il2CppExceptionWrapper") != 0) return;
    static std::atomic<uint32_t> s_described{0};
    const uint32_t idx = s_described.fetch_add(1, std::memory_order_relaxed);
    if (idx >= 32) return;
    const void* ex = *static_cast<void* const*>(thrown);
    if (!ex || !g_format) {
        MLR_LOGW(kTag, "IL2CPP exception #%u: ex=%p, il2cpp_format_exception %s", idx + 1, ex,
                 g_format ? "present" : "not exported");
        return;
    }
    char msg[1024] = {};
    g_format(ex, msg, static_cast<int>(sizeof(msg)));
    msg[sizeof(msg) - 1] = '\0';
    MLR_LOGW(kTag, "IL2CPP exception #%u: %s", idx + 1, msg);
    if (g_trace) {
        char trace[2048] = {};
        g_trace(ex, trace, static_cast<int>(sizeof(trace)));
        trace[sizeof(trace) - 1] = '\0';
        if (trace[0]) MLR_LOGW(kTag, "IL2CPP exception #%u managed stack: %s", idx + 1, trace);
    }
    // The stack trace inside the exception is filled only once it is caught, so it is empty at the throw (Saleblazers,
    // 0.2.22 log 090633: ten "Unrecognized Guid format." with nothing saying who parsed what). At the first throw of
    // each message, the thrower's managed frames come from IL2CPP's own walker (it maps native return addresses to
    // methods) and the native return addresses from the frame-pointer chain, as image+offset.
    static std::mutex s_seen_mtx;
    static std::vector<std::string> s_seen;
    {
        std::lock_guard<std::mutex> lk(s_seen_mtx);
        if (s_seen.size() >= 16) return;
        for (const auto& s : s_seen) {
            if (s == msg) return;
        }
        s_seen.emplace_back(msg);
    }
    if (g_walk && g_mname && g_mclass && g_cname) {
        struct Acc {
            std::string text;
            int n = 0;
        };
        Acc acc;
        g_walk(+[](const FrameInfo* fi, void* user) {
            auto* a = static_cast<Acc*>(user);
            if (!fi || !fi->method || a->n >= 14) return;
            const void* k = g_mclass(fi->method);
            const char* ns = (k && g_cns) ? g_cns(k) : nullptr;
            const char* cn = k ? g_cname(k) : nullptr;
            const char* mn = g_mname(fi->method);
            if (!a->text.empty()) a->text += " < ";
            if (ns && ns[0]) {
                a->text += ns;
                a->text += '.';
            }
            a->text += cn ? cn : "?";
            a->text += "::";
            a->text += mn ? mn : "?";
            ++a->n;
        }, &acc);
        MLR_LOGW(kTag, "IL2CPP exception #%u thrown from (managed, innermost first): %s", idx + 1,
                 acc.text.empty() ? "(IL2CPP's walker gave no frames)" : acc.text.c_str());
    } else {
        MLR_LOGW(kTag, "IL2CPP exception #%u: il2cpp_current_thread_walk_frame_stack or the method/class name exports are "
                 "missing; native frames only", idx + 1);
    }
    void* frames[16];
    int n = 0;
    auto fp = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
    const uintptr_t lo = fp;
    while (n < 16 && fp >= lo && fp < lo + 1024 * 1024 && (fp & 0x7) == 0) {
        const auto* rec = reinterpret_cast<const uintptr_t*>(fp);
        const uintptr_t ret = rec[1] & 0x0000FFFFFFFFFFFFULL;
        if (ret == 0) break;
        frames[n++] = reinterpret_cast<void*>(ret);
        if (rec[0] <= fp) break;
        fp = rec[0];
    }
    if (char** sym = darwin_backtrace_symbols(frames, n)) {
        std::string line;
        for (int i = 0; i < n; ++i) {
            const char* s = std::strchr(sym[i], ' ');
            while (s && *s == ' ') ++s;
            // "<image> 0x<addr> <image> + <off>" -> "<image>+<off>"
            char img[64] = {};
            unsigned long off = 0;
            char addr[32] = {};
            if (s && std::sscanf(s, "%63s %31s %*s + %lu", img, addr, &off) == 3) {
                char part[96];
                std::snprintf(part, sizeof(part), "%s+0x%lx", img, off);
                if (!line.empty()) line += " < ";
                line += part;
            }
        }
        std::free(sym);
        MLR_LOGW(kTag, "IL2CPP exception #%u native frames: %s", idx + 1, line.c_str());
    }
}

void on_game_assembly_mapped(loader::LoadedImage& img, const game::RunnerConfig&) {
    const std::string& path = img.parsed.path;
    const size_t slash = path.rfind('/');
    if (path.compare(slash == std::string::npos ? 0 : slash + 1, std::string::npos, "GameAssembly.dylib") != 0) return;
    if (g_format) return;
    auto get = [&img](const char* name, auto& fn) {
        uint64_t off = 0;
        bool weak = false;
        if (img.parsed.find_export(name, off, weak)) fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(img.base + off);
    };
    get("_il2cpp_format_exception", g_format);
    get("_il2cpp_format_stack_trace", g_trace);
    get("_il2cpp_current_thread_walk_frame_stack", g_walk);
    get("_il2cpp_method_get_name", g_mname);
    get("_il2cpp_method_get_class", g_mclass);
    get("_il2cpp_class_get_name", g_cname);
    get("_il2cpp_class_get_namespace", g_cns);
    darwin::set_throw_observer(&describe);
}

game::ImageHookRegistration g_registration(&on_game_assembly_mapped);

}  // namespace
}  // namespace machlator::engines::unity
