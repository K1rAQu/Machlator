// 32-bit (i386) programs: what the 32-bit half of the translator (third_party/aarchx/src/m32_*.c) asks of the runtime.
//
// The program lives in a window of 4 GB of its own and has its own loader there; the runtime sees none of its images. Each
// function it imports needs its signature twice: as an i386 caller lays the arguments out and as our arm64 function takes
// them. The second one is noted down where the function is registered (guest.hpp, host_fn), so only the first has to be
// found, and most of the time it follows from the second: a pointer, an int or a float are what they are, `long` and
// everything named after it (size_t, CFIndex, NSInteger) has four bytes instead of eight, and CGFloat is a float.
//
// What does not follow is that a value of eight bytes is one there as well (off_t, long long, uint64_t are the same type as
// long here), that a double is one (CFTimeInterval next to CGFloat), that a string comes back which has to be readable for
// the program, or that a pointer leads to something with another layout. kGuest below says it by name.
#include "guest32.hpp"

#if defined(__aarch64__)

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>
#include <unistd.h>

#include "../core/logger.hpp"
#include "../core/own_memory.hpp"
#include "../darwin/no_stop.hpp"
#include "../loader/symbol_resolver.hpp"
#include "../objc/objc_runtime.hpp"
#include "../third_party/aarchx/include/ocerz/m32_port.h"
#include "../third_party/aarchx/include/ocerz/mlr.h"

namespace machlator::x86 {
namespace {

constexpr const char* kTag = "MLR_X86";
loader::SymbolResolver* g_resolver = nullptr;
Library32 g_lib32;

struct ByName {
    const char* name;
    const char* guest;           // the i386 caller's signature (ocerz/m32_sig.h has the letters)
    const char* host = nullptr;  // ours, where the registered one says too little
};
// From the functions' public declarations: which arguments are long long, off_t or uint64_t, what is an out pointer to a
// long (W, V) or to a pointer (P), and which results are strings (s).
const ByName kGuest[] = {
    // 64-bit values
    {"_lseek", "l(ili)"},
    {"_ftruncate", "i(il)"},
    {"_getrlimit", "i(ip)"},
    {"_setrlimit", "i(ip)"},
    {"_truncate", "i(sl)"},
    {"_pread", "i(ipul)"},
    {"_pwrite", "i(ipul)"},
    {"_fseeko", "i(pli)"},
    {"_ftello", "l(p)"},
    {"_atoll", "l(s)"},
    {"_llabs", "l(l)"},
    {"_strtoll", "l(sPi)"},
    {"_strtoull", "L(sPi)"},
    {"_strtoq", "l(sPi)"},
    {"_strtouq", "L(sPi)"},
    {"_llrint", "l(d)"},
    {"_llrintf", "l(f)"},
    {"_llround", "l(d)"},
    {"_llroundf", "l(f)"},
    {"_dispatch_time", "L(Ll)"},
    {"_dispatch_after_f", "v(Lppc{v(p)})", "v(Lppc{v(p)})"},
    {"_dispatch_semaphore_wait", "i(pL)"},
    {"_dispatch_group_wait", "i(pL)"},
    {"_mach_wait_until", "i(L)"},
    {"_mach_continuous_time", "L()"},
    {"_mach_approximate_time", "L()"},
    {"_dispatch_walltime", "L(r{ii}l)", "L(r{ll}l)"},
    {"_dispatch_source_set_timer", "v(pLLL)"},
    {"_lldiv", "{ll}(ll)"},
    {"_OSAtomicIncrement64", "l(p)"},
    {"_OSAtomicIncrement64Barrier", "l(p)"},
    {"_OSAtomicDecrement64", "l(p)"},
    {"_OSAtomicDecrement64Barrier", "l(p)"},
    {"_proc_pidinfo", "i(iiLpi)"},
    {"_sendfile", "i(iilppi)"},
    {"_AudioGetCurrentHostTime", "L()"},
    {"_AudioConvertHostTimeToNanos", "L(L)"},
    {"_AudioConvertNanosToHostTime", "L(L)"},
    {"_CVGetCurrentHostTime", "L()"},
    {"_CMTimeMake", "{liul}(li)"},
    {"_CMTimeMakeWithEpoch", "{liul}(lil)"},
    {"_IOHIDValueGetTimeStamp", "L(p)"},
    {"_IOHIDValueCreateWithIntegerValue", "p(ppLi)"},
    {"_IOHIDValueCreateWithBytes", "p(ppLpi)"},
    {"_IORegistryEntryIDMatching", "p(L)"},
    {"_CGEventSourceFlagsState", "L(i)"},
    {"_CVPixelBufferLockBaseAddress", "i(pL)"},
    {"_CVPixelBufferUnlockBaseAddress", "i(pL)"},
    // LongDateTime: the date of a file, for which DiRT 3 was handed the word behind it as the place for the answer
    {"_UCConvertLongDateTimeToCFAbsoluteTime", "i(lp)"},
    {"_UCConvertCFAbsoluteTimeToLongDateTime", "i(dp)", "i(dp)"},
    // the two CVTimeStamps have the same layout on both sides, 80 bytes; the flags between the pointers have eight
    {"_CVDisplayLinkSetOutputCallback", "i(pc{i(pr{LLLLLLLLLL}r{LLLLLLLLLL}LR{L}p)}p)", "i(pc{i(pr{LLLLLLLLLL}r{LLLLLLLLLL}LR{L}p)}p)"},
    // nothing in and nothing out, which host_fn takes for a function of unknown type
    {"_CFRunLoopRun", "v()", "v()"},
    {"_CGDisplayRestoreColorSyncSettings", "v()", "v()"},
    {"_setutxent", "v()", "v()"},
    {"_srandomdev", "v()", "v()"},
    {"_sranddev", "v()", "v()"},
    {"_sync", "v()", "v()"},
    {"_tzset", "v()", "v()"},
    // a thread is a handle here, as pthread_self gave it
    {"_pthread_equal", "i(pp)", "i(pp)"},
    {"_pthread_detach", "i(p)", "i(p)"},
    {"_pthread_cancel", "i(p)", "i(p)"},
    {"_pthread_kill", "i(pi)", "i(pi)"},
    {"_pthread_mach_thread_np", "u(p)", "u(p)"},
    {"_pthread_from_mach_thread_np", "p(u)", "p(u)"},
    {"_pthread_getname_np", "i(ppu)", "i(ppL)"},
    {"_pthread_threadid_np", "i(pp)", "i(pp)"},
    {"_pthread_getschedparam", "i(ppp)", "i(ppp)"},
    {"_pthread_get_qos_class_np", "i(ppp)", "i(ppp)"},
    {"_clock_gettime_nsec_np", "L(i)"},
    // out pointers
    {"_strtol", "i(sPi)"},
    {"_strtoul", "u(sPi)"},
    {"_strtod", "d(sP)"},
    {"_strtof", "f(sP)"},
    {"_strsep", "p(Ps)"},
    {"_strtok_r", "p(psP)"},
    {"_time", "i(W)"},
    {"_sysctl", "i(puVVpu)", "i(pupppL)"},
    {"_sysctlbyname", "i(spVpu)"},
    {"_iconv", "u(pPVPV)"},
    {"_getline", "i(PVp)"},
    {"_strtoll_l", "l(sPip)"},
    {"_strtoull_l", "L(sPip)"},
    {"_strtoimax", "l(sPi)"},
    {"_strtoumax", "L(sPi)"},
    {"_wcstoll", "l(pPi)"},
    {"_wcstoull", "L(pPi)"},
    {"_CFPropertyListCreateWithData", "p(ppuVP)"},
    {"_CFPropertyListCreateWithStream", "p(ppiuVP)"},
    {"_CFPropertyListWrite", "i(ppuuP)"},
    {"_FSOpenFork", "i(pupbp)"},
    {"_FSCloseFork", "i(h)"},
    {"_FSFlushFork", "i(h)"},
    {"_FSAllocateFork", "i(hHHlLp)"},
    {"_FSOpenIterator", "i(puP)"},
    {"_DurationToNanoseconds", "L(i)"},
    {"_NanosecondsToAbsolute", "L(L)"},
    {"_AddAbsoluteToAbsolute", "L(LL)"},
    {"_SubAbsoluteFromAbsolute", "L(LL)"},
    {"_MPCreateTask", "i(c{p(p)}pupppuP)", "i(c{p(p)}pLpppuP)"},
    {"_FSGetForkSize", "i(hp)"},
    {"_FSGetForkPosition", "i(hp)"},
    {"_FSSetForkSize", "i(hHl)"},
    {"_FSSetForkPosition", "i(hHl)"},
    {"_FSReadFork", "i(hHlupV)"},
    {"_FSWriteFork", "i(hHlupV)"},
    {"_SteamAPI_RegisterCallResult", "v(pL)"},
    {"_SteamAPI_UnregisterCallResult", "v(pL)"},
    {"_CFUUIDGetUUIDBytes", "{LL}(p)"},
    {"_CVDisplayLinkGetNominalOutputVideoRefreshPeriod", "{lii}(p)"},
    // they take nothing and answer nothing, which is how a function of which only the address counts is declared
    {"_abort", "v()", "v()"},
    {"_closelog", "v()", "v()"},
    {"_endutxent", "v()", "v()"},
    {"_ExitToShell", "v()", "v()"},
    {"_MPYield", "v()", "v()"},
    {"_OSMemoryBarrier", "v()", "v()"},
    {"_NSBeep", "v()", "v()"},
    {"_NSDisableScreenUpdates", "v()", "v()"},
    {"_NSEnableScreenUpdates", "v()", "v()"},
    {"_CGRestorePermanentDisplayConfiguration", "v()", "v()"},
    {"_curl_global_cleanup", "v()", "v()"},
    {"_SteamAPI_ManualDispatch_Init", "v()", "v()"},
    {"_SteamAPI_ReleaseCurrentThreadMemory", "v()", "v()"},
    {"_SteamAPI_RunCallbacks", "v()", "v()"},
    {"_SteamAPI_Shutdown", "v()", "v()"},
    {"_SteamGameServer_RunCallbacks", "v()", "v()"},
    {"_SteamGameServer_Shutdown", "v()", "v()"},
    {"_RunApplicationEventLoop", "v()", "v()"},
    {"_QuitApplicationEventLoop", "v()", "v()"},
    {"_pthread_testcancel", "v()", "v()"},
    // Carbon's views count in CGFloat as well, which their names do not say (floats_are_cgfloat)
    {"_HIViewGetFrame", "i(pR{ffff})", "i(pR{dddd})"},
    {"_HIViewGetBounds", "i(pR{ffff})", "i(pR{dddd})"},
    {"_HIViewSetFrame", "i(pr{ffff})", "i(pr{dddd})"},
    {"_HIViewSetBoundsOrigin", "i(pff)", "i(pdd)"},
    {"_HITextViewCreate", "i(r{ffff}uuP)", "i(r{dddd}uuP)"},
    {"_HIWindowCreate", "i(uppur{ffff}P)", "i(uppur{dddd}P)"},
    {"_HIWindowGetGreatestAreaDisplay", "i(pHupR{ffff})", "i(pHupR{dddd})"},
    {"_HIGetMousePosition", "i(upR{ff})", "i(upR{dd})"},
    // strings of ours
    {"_getenv", "s(s)"},
    {"_strerror", "s(i)"},
    {"_strsignal", "s(i)"},
    {"_setlocale", "s(is)"},
    {"_nl_langinfo", "s(i)"},
    {"_gai_strerror", "s(i)"},
    {"_getlogin", "s()"},
    {"_ttyname", "s(i)"},
    {"_basename", "s(p)"},
    {"_dirname", "s(p)"},
    // zlib: Android's own library, registered by address alone; its uLong is unsigned long, z_off_t a long. The functions
    // of a stream are in third_party/aarchx/src/m32_zlib.c.
    {"_zlibVersion", "s()", "p()"},
    {"_zError", "s(i)", "p(i)"},
    {"_zlibCompileFlags", "u()", "L()"},
    {"_get_crc_table", "p()", "p()"},
    {"_crc32", "u(upu)", "L(Lpu)"},
    {"_adler32", "u(upu)", "L(Lpu)"},
    {"_crc32_combine", "u(uui)", "L(LLl)"},
    {"_adler32_combine", "u(uui)", "L(LLl)"},
    {"_compress", "i(pVpu)", "i(pppL)"},
    {"_compress2", "i(pVpui)", "i(pppLi)"},
    {"_compressBound", "u(u)", "L(L)"},
    {"_uncompress", "i(pVpu)", "i(pppL)"},
    // OpenGL
    {"_glGetString", "s(u)"},
    {"_glGetStringi", "s(uu)"},
    {"_glClientWaitSync", "u(puL)"},
    {"_glWaitSync", "v(puL)"},
    {"_glGetVertexAttribPointerv", "v(uuP)"},
    {"_glGetPointerv", "v(uP)"},
    {"_CGLChoosePixelFormat", "i(pPp)"},
    {"_CGLCreateContext", "i(ppP)"},
    {"_CGLQueryRendererInfo", "i(uPp)"},
    {"_CGLErrorString", "s(i)"},
    {"_gluErrorString", "s(u)"},
    {"_gluGetString", "s(u)"},
    {"_aglErrorString", "s(u)"},
    {"_AudioComponentInstanceNew", "i(pP)"},
    {"_NewAUGraph", "i(P)"},
    {"_AUGraphNodeInfo", "i(pipP)"},
    {"_alGetString", "s(i)"},
    {"_alcGetString", "s(pi)"},
    // blocks, which a pointer alone does not say: a program's own has four-byte fields, and a function of ours that got one as it
    // is took its size for an address (DiRT 3, dispatch_group_async)
    {"_dispatch_async", "v(pk{v()})", "v(pk{v()})"},
    {"_dispatch_sync", "v(pk{v()})", "v(pk{v()})"},
    {"_dispatch_barrier_async", "v(pk{v()})", "v(pk{v()})"},
    {"_dispatch_barrier_sync", "v(pk{v()})", "v(pk{v()})"},
    {"_dispatch_group_async", "v(ppk{v()})", "v(ppk{v()})"},
    {"_dispatch_group_notify", "v(ppk{v()})", "v(ppk{v()})"},
    {"_dispatch_after", "v(Lpk{v()})", "v(Lpk{v()})"},
    {"_dispatch_apply", "v(upk{v(u)})", "v(Lpk{v(L)})"},
    {"_dispatch_source_set_event_handler", "v(pk{v()})", "v(pk{v()})"},
    {"_dispatch_source_set_cancel_handler", "v(pk{v()})", "v(pk{v()})"},
    {"_dispatch_block_create", "k(uk{v()})", "k(Lk{v()})"},
    {"_dispatch_block_create_with_qos_class", "k(uuik{v()})", "k(Luik{v()})"},
    {"_dispatch_block_wait", "i(kL)", "l(kL)"},
    {"_dispatch_block_notify", "v(kpk{v()})", "v(kpk{v()})"},
    {"_dispatch_block_cancel", "v(k)", "v(k)"},
    {"_dispatch_block_testcancel", "i(k)", "l(k)"},
    {"_dispatch_data_create", "p(pupk{v()})", "p(pLpk{v()})"},
    {"_dispatch_data_apply", "B(pk{B(pupu)})", "B(pk{B(pLpL)})"},
    {"_qsort_b", "v(puuk{i(pp)})", "v(pLLk{i(pp)})"},
    {"_bsearch_b", "p(ppuuk{i(pp)})", "p(ppLLk{i(pp)})"},
    {"_CFRunLoopPerformBlock", "v(ppk{v()})", "v(ppk{v()})"},
    {"_CFRunLoopTimerCreateWithHandler", "p(pdduik{v(p)})", "p(pddLlk{v(p)})"},
    {"_CFRunLoopObserverCreateWithHandler", "p(pubik{v(pu)})", "p(pLBlk{v(pL)})"},
};

// Data whose address alone is of use to the program, and data that is copied into its window.
struct Data {
    const char* name;
    const char* kind;
    int guest, host;
};
const Data kData[] = {
    {"_mach_task_self_", "int", 4, 4},
    {"_bootstrap_port", "int", 4, 4},
    {"_vm_page_size", "int", 4, 8},
    {"_optarg", "ptr", 4, 8},
    {"_optind", "int", 4, 4},
    {"_opterr", "int", 4, 4},
    {"_optopt", "int", 4, 4},
    {"_NSAppKitVersionNumber", "blob", 8, 8},
    {"_NSFoundationVersionNumber", "blob", 8, 8},
    {"_kCFCoreFoundationVersionNumber", "blob", 8, 8},
    {"_NSApp", "obj", 4, 8},
    {"_kHIViewWindowContentID", "blob", 8, 8},
};

// CoreGraphics and AppKit say CGFloat, a float of 32-bit programs; CoreFoundation's doubles are times.
bool floats_are_cgfloat(std::string_view name)
{
    for (std::string_view time : {"_CGEventSourceSecondsSinceLastEventType", "_CGDisplayModeGetRefreshRate", "_CGEventGetDoubleValueField",
                                  "_CGEventSetDoubleValueField", "_CGEventSourceSetLocalEventsSuppressionInterval",
                                  "_CGEventSourceGetLocalEventsSuppressionInterval", "_CGDisplayStreamUpdateGetDropCount"}) {
        if (name == time) return false;
    }
    return name.starts_with("_CG") || name.starts_with("_NS") || name.starts_with("_CT");
}

// CMTime: an int64_t, two words, an int64_t, in every program.
constexpr std::string_view kMediaTime = "{liul}";

// The i386 caller's signature from ours; nullptr, or what stands in the way. `pointers`: what each pointer leads to.
const char* derive(std::string_view host, std::uint64_t pointers, bool cgfloat, std::string& guest, std::string& ours)
{
    guest.clear();
    ours.clear();
    if (host.starts_with("a(")) return "nobody described the function's arguments";
    const size_t open = host.find('(', host[0] == '{' ? host.find('}') : 0);
    unsigned argument = 0;
    int inside = 0;  // a structure or a callback's signature
    for (size_t i = 0; i < host.size(); ++i) {
        if (host.substr(i).starts_with(kMediaTime)) {
            guest += kMediaTime;
            ours += kMediaTime;
            i += kMediaTime.size() - 1;
            if (open != std::string_view::npos && i > open && inside == 0) ++argument;
            continue;
        }
        const char c = host[i];
        ours += c;
        switch (c) {
            case 'l': guest += 'i'; break;
            case 'L': guest += 'u'; break;
            case 'd': guest += cgfloat ? 'f' : 'd'; break;
            case '?': return "an argument of a type without a description";
            case 'm': return "it makes a C++ object at an address the caller gives";
            case 'D': return "a long double";
            default: guest += c;
        }
        if (open == std::string_view::npos || i <= open) continue;
        if (c == '{') ++inside;
        if (c == '}') --inside;
        if (c == 'c' || inside != 0) continue;  // a callback's letter is followed by its signature
        const std::uint64_t kind = c == 'p' && argument < 16 ? pointers >> (4 * argument) & 15 : 0;
        ++argument;
        const auto structure = [&](const char* theirs, const char* mine) {
            guest.replace(guest.size() - 1, 1, theirs);
            ours.replace(ours.size() - 1, 1, mine);
        };
        // points, sizes and rectangles with a number after them are as many as it says (g_float_arrays, m32_cross.c)
        const bool several = i + 1 < host.size() && std::string_view("iulL").find(host[i + 1]) != std::string_view::npos;
        switch (kind) {
            case detail::kPointerOut: guest.back() = 'P'; break;
            case detail::kLongOut: guest.back() = 'W'; break;
            case detail::kUnsignedLongOut: guest.back() = 'V'; break;
            case detail::kPointersIn:
            case detail::kLongsIn: guest.back() = 'Q'; break;  // passed as it is, and said in the log
            case detail::kDoublesIn:
                if (cgfloat) guest.back() = 'Q';
                break;
            case detail::kDoubleOut:
                if (!cgfloat) break;
                structure("R{f}", "R{d}");
                break;
            case detail::kTwoLongsOut: structure("R{ii}", "R{ll}"); break;
            case detail::kTwoUnsignedLongsOut: structure("R{uu}", "R{LL}"); break;
            case detail::kTwoDoublesOut:
            case detail::kFourDoublesOut:
                if (!cgfloat) break;
                if (several) guest.back() = 'Q';
                else if (kind == detail::kTwoDoublesOut) structure("R{ff}", "R{dd}");
                else structure("R{ffff}", "R{dddd}");
                break;
            case detail::kSixDoublesOut:
                if (cgfloat) structure("R{ffffff}", "R{dddddd}");
                break;
            case detail::kSixDoublesIn:
                if (cgfloat) structure("r{ffffff}", "r{dddddd}");
                break;
            default: break;
        }
    }
    return nullptr;
}

struct Known {
    int kind = 0;
    std::string guest, host, reason;
    const Data* data = nullptr;
};

int object_kind(const void* p)
{
    const auto at = reinterpret_cast<uintptr_t>(p);
    // the highest byte is the allocator's tag; what lies above the 48 bits below it is not an address
    if (at < 0x10000 || (at & 7) != 0 || (at >> 48 & 0xff) != 0) return 0;
    if (objc::is_host_class(p)) return 2;
    const objc::ObjcClass* const cls = objc::object_class(p);
    return cls && objc::is_host_class(cls) ? 1 : 0;
}

// A variable of the runtime: what the program reads there.
int describe_data(const std::string& symbol, const void* at, OcerzM32Symbol* out)
{
    out->kind = 2;
    out->host_size = 8;
    out->guest_size = 4;
    for (const Data& d : kData) {
        if (symbol != d.name) continue;
        out->data_kind = d.kind;
        out->guest_size = d.guest;
        out->host_size = d.host;
        return 1;
    }
    // Constants of the frameworks hold an object: kCFRunLoopDefaultMode, NSDefaultRunLoopMode, kTISPropertyUnicodeKeyLayoutData.
    // The tables of callbacks and everything else nobody described are named by their address only.
    const std::string_view name = symbol;
    const bool constant = name.starts_with("_k") || name.starts_with("_NS") || name.starts_with("_GC") || name.starts_with("_AV");
    // One that holds a number (NSURLSessionTaskPriorityLow) may look like an address.
    const void* const held = *static_cast<const void* const*>(at);
    void* isa = nullptr;
    out->data_kind = constant && name.find("CallBacks") == std::string_view::npos && !name.ends_with("Zero") &&
                             core::read_own_memory(&isa, held, sizeof(isa)) == sizeof(isa) &&
                             object_kind(held) != 0
                         ? "obj"
                         : "opaque";
    return 1;
}

int describe(const char* symbol, OcerzM32Symbol* out)
{
    static std::mutex s_mtx;
    static std::map<std::string, Known> s_known;  // the strings handed out stay where they are
    const void* const fn = g_resolver->find_any(symbol);
    if (!fn) return 0;
    const OcerzHostFn* const at = g_lib32.host_find(reinterpret_cast<uint64_t>(fn));
    if (!at && !g_lib32.host_code(reinterpret_cast<uint64_t>(fn))) return describe_data(symbol, fn, out);

    const darwin::NoStop whole;  // a thread stopped with the lock would hold up the one that stopped it
    std::lock_guard lock(s_mtx);
    const auto [it, fresh] = s_known.try_emplace(symbol);
    Known& k = it->second;
    if (fresh) {
        k.kind = 1;
        k.host = at && at->notation ? at->notation : kAnyNotation;
        const ByName* named = nullptr;
        for (const ByName& n : kGuest) {
            if (std::strcmp(n.name, symbol) == 0) named = &n;
        }
        if (named) {
            k.guest = named->guest;
            if (named->host) k.host = named->host;
        } else if (at && at->va != 0) {
            k.reason = "it takes any number of arguments";
        } else if (std::string ours; const char* const why = derive(k.host, detail::pointers_of(fn), floats_are_cgfloat(symbol), k.guest, ours)) {
            k.reason = why;
        } else {
            k.host = ours;
        }
        if (!k.reason.empty()) k.kind = 3;
    }
    out->kind = k.kind;
    out->guest = k.guest.c_str();
    out->host = k.host.c_str();
    out->reason = k.reason.c_str();
    return 1;
}

// --- Objective-C methods ---------------------------------------------------------------------------------------------------
//
// A method has no symbol; its implementation's address leads to the signature. Its selector says the rest: in the selectors
// of the frameworks each argument has a name.

std::string lower(std::string_view s)
{
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
bool has(std::string_view s, std::string_view part) { return s.find(part) != std::string_view::npos; }

// The length of the type a notation begins with.
size_t type_length(std::string_view s)
{
    if (s.empty() || s[0] != '{') return s.empty() ? 0 : 1;
    size_t at = 0;
    for (int depth = 0; at < s.size();) {
        depth += s[at] == '{' ? 1 : s[at] == '}' ? -1 : 0;
        ++at;
        if (depth == 0) break;
    }
    return at;
}

// A time or a number of the program's own instead of a length on the screen.
bool is_double(std::string_view name)
{
    for (std::string_view word : {"double", "time", "interval", "delay", "duration", "minvalue", "maxvalue", "increment", "date",
                                  "since", "rate"}) {
        if (has(name, word)) return true;
    }
    return false;
}
bool is_long_long(std::string_view name)
{
    for (std::string_view word : {"longlong", "fileoffset", "offsetinfile", "seektoendoffile", "filesize", "contentlength",
                                  "unitcount", "monitorforeventsmatchingmask"}) {
        if (has(name, word)) return true;
    }
    return false;
}

// One value's type for both sides: `name` is its part of the selector in small letters, for a result the whole selector.
void value(std::string_view host, std::string_view name, bool result, bool with_count, std::string& g, std::string& h)
{
    const auto put = [&](std::string_view guest, std::string_view ours) {
        g += guest;
        h += ours;
    };
    if (host[0] == '{') {
        for (size_t i = 0; i < host.size(); ++i) {
            if (host.substr(i).starts_with(kMediaTime)) {
                g += kMediaTime;
                i += kMediaTime.size() - 1;
                continue;
            }
            const char c = host[i];
            g += c == 'd' ? 'f' : c == 'l' ? 'i' : c == 'L' ? 'u' : c;
        }
        h += host;
        return;
    }
    switch (host[0]) {
        case 'l': return put(is_long_long(name) ? "l" : "i", "l");
        case 'L': return put(is_long_long(name) ? "L" : "u", "L");
        case 'd': return put(is_double(name) ? "d" : "f", "d");
        case 'p': break;
        default: return put(host, host);
    }
    if (result) {
        for (std::string_view text : {"utf8string", "cstring", "lossycstring", "cstringusingencoding:", "filesystemrepresentation",
                                      "filesystemrepresentationwithpath:", "objctype", "methodreturntype", "getargumenttypeatindex:"}) {
            if (name == text) return put("s", "p");
        }
        if (name == "action" || name == "doubleaction" || name == "selector") return put(":", ":");
        // some of ours give a number back as a pointer
        if (name == "count" || name == "length" || name == "hash" || name == "retaincount") return put("u", "L");
        return put("@", "@");
    }
    if (name.ends_with("selector") || name.ends_with("performselectoronmainthread") || name == "trytoperform" ||
        (name.ends_with("action") && !name.ends_with("transaction") && !name.ends_with("interaction"))) {
        return put(":", ":");
    }
    if (name.ends_with("error")) return put("E", "p");
    if (name.ends_with("effectiverange")) return put("R{uu}", "R{LL}");
    if (name.ends_with("usedencoding") || name == "getlinestart" || name == "contentsend") return put("V", "p");
    if (name == "getred" || name == "green" || name == "blue" || name == "alpha" || name == "getwhite") return put("R{f}", "R{d}");
    if (with_count && (name.ends_with("objects") || name.ends_with("keys"))) return put("p", "p");  // objects_send, m32_objc.c
    // memory, not an object
    for (std::string_view raw : {"bytes", "cstring", "utf8string", "context", "contextinfo", "userdata", "length", "pointer", "buffer",
                                 "characters", "isdirectory", "planes", "function"}) {
        if (name.ends_with(raw)) return put("p", "p");
    }
    put("@", "@");
}

// Some of our methods take a structure as its numbers, which is the same on arm64: how many of the arguments from `at` on are
// one part of the selector. `extra`: how many more arguments than parts there are.
size_t numbers_of_part(std::string_view host, size_t at, std::string_view name, size_t extra)
{
    const auto has_any = [&](std::initializer_list<std::string_view> words) {
        for (std::string_view w : words) {
            if (has(name, w)) return true;
        }
        return false;
    };
    size_t n = 1;
    if (host[at] == 'd') n = has_any({"rect", "frame", "bounds"}) ? 4 : has_any({"point", "size", "location", "origin", "spot", "offset", "position"}) ? 2 : 1;
    else if (host[at] == 'L' || host[at] == 'l') n = has(name, "range") ? 2 : 1;
    if (n == 1 || extra < n - 1 || at + n > host.size()) return 1;
    for (size_t i = 1; i < n; ++i) {
        if (host[at + i] != host[at]) return 1;
    }
    return n;
}

struct KnownMethod {
    std::string guest, host;
    int variadic = 0;
};

int describe_method(const void* imp, const char* selector, OcerzM32Method* out)
{
    static std::mutex s_mtx;
    static std::map<std::pair<const void*, std::string>, KnownMethod> s_known;  // the strings handed out stay where they are
    const OcerzHostFn* const at = g_lib32.host_find(reinterpret_cast<uint64_t>(imp));
    if (!at || !at->notation || !selector) return 0;
    const std::string_view host = at->notation;
    const size_t open = type_length(host);
    if (open >= host.size() || host[open] != '(' || has(host, "?") || has(host, "m") || has(host, "D") || host[0] == 'a') return 0;

    const darwin::NoStop whole;  // as in describe
    std::lock_guard lock(s_mtx);
    const auto [it, fresh] = s_known.try_emplace({imp, selector});
    KnownMethod& k = it->second;
    if (fresh) {
        const std::string name = lower(selector);
        const bool with_count = has(name, "count:");
        value(host.substr(0, open), name, true, with_count, k.guest, k.host);
        k.guest += "(@:";
        k.host += "(@:";
        size_t pos = open + 1;
        // self and _cmd; a function that looks at neither may have been written without them
        for (int i = 0; i < 2 && pos < host.size() && host[pos] != ')'; ++i) pos += type_length(host.substr(pos));
        size_t arguments = 0, part = 0;
        for (size_t i = pos; i < host.size() && host[i] != ')'; i += type_length(host.substr(i))) ++arguments;
        const auto parts = static_cast<size_t>(std::count(name.begin(), name.end(), ':'));
        size_t extra = arguments > parts ? arguments - parts : 0;
        while (pos < host.size() && host[pos] != ')') {
            const size_t n = type_length(host.substr(pos));
            const size_t colon = name.find(':', part);
            const std::string_view word =
                colon == std::string::npos ? std::string_view() : std::string_view(name).substr(part, colon - part);
            if (const size_t numbers = numbers_of_part(host, pos, word, extra); numbers > 1) {
                for (size_t i = 0; i < numbers; ++i) value(host.substr(pos + i, 1), {}, false, false, k.guest, k.host);
                extra -= numbers - 1;
                pos += numbers - n;
            } else if (host[pos] == 'p' && word == "format" && name.starts_with("propertylistwithdata:")) {
                k.guest += 'V';  // the list's form comes back through it; elsewhere a "format" is an object
                k.host += 'p';
            } else {
                value(host.substr(pos, n), word, false, with_count, k.guest, k.host);
            }
            part = colon == std::string::npos ? name.size() : colon + 1;
            pos += n;
        }
        k.guest += ')';
        k.host += ')';
        k.variadic = at->va;
    }
    out->guest = k.guest.c_str();
    out->host = k.host.c_str();
    out->variadic = k.variadic;
    return 1;
}

}  // namespace

namespace {
std::vector<void (*)()>& when_loaded()
{
    static std::vector<void (*)()> v;  // engine modules ask while the library is loaded
    return v;
}
}  // namespace
void prepare_guest32(const Library32& library) { g_lib32 = library; }
void when_loaded32(void (*ready)()) { when_loaded().push_back(ready); }
void* program_symbol32(const char* name) { return g_lib32.program_symbol ? g_lib32.program_symbol(name) : nullptr; }
int blank_text32(const char* text) { return g_lib32.blank_text ? g_lib32.blank_text(text) : 0; }
int keep_order32(const char* prefix) { return g_lib32.keep_order ? g_lib32.keep_order(prefix) : 0; }
std::uint32_t address32(const void* host) { return g_lib32.address ? g_lib32.address(const_cast<void*>(host)) : 0; }
void* address64(std::uint32_t guest) { return g_lib32.object ? g_lib32.object(guest) : nullptr; }

int run_program32(loader::SymbolResolver& resolver, const std::string& path, int argc, char** argv, char** envp)
{
    if (!g_lib32.main) return 70;
    g_resolver = &resolver;
    *g_lib32.symbol = +[](const char* symbol) -> void* { return g_resolver->find_any(symbol); };
    *g_lib32.describe = describe;
    *g_lib32.method = describe_method;
    *g_lib32.object_kind = object_kind;
    *g_lib32.loaded = +[] {
        for (void (*const ready)() : when_loaded()) ready();
    };
    // Such a program counts its references itself, and its classes are all made at run time (m32_objc.c).
    objc::set_arc_program(true);
    objc::set_made_dealloc(true);
    const char* const cxx = std::getenv("OCERZ_GUEST32_ROOT");
    MLR_LOGI(kTag, "a 32-bit Intel program (experimental): %s; the system's C++ libraries for it: %s",
             path.substr(path.rfind('/') + 1).c_str(), cxx && *cxx ? cxx : "not in this build");
    const int ret = g_lib32.main(path.c_str(), argc, argv, envp);
    static_assert(kNotStarted32 == OCERZ_M32_NOT_STARTED);
    if (ret == kNotStarted32) MLR_LOGE(kTag, "'%s' could not be started: the lines above say what it misses", path.c_str());
    else MLR_LOGI(kTag, "the 32-bit program has ended with %d", ret);
    return ret;
}

}  // namespace machlator::x86

#endif
