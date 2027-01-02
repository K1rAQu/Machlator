// The bench of run_runtime_test.py: a static arm64 Android program for qemu-aarch64 that holds the runtime without its
// graphics and the x86-64 translator, and runs one Mac program built for Intel processors as the launcher would.
#include <dirent.h>
#include <malloc.h>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "audio/audio_shim.hpp"
#include "core/logger.hpp"
#include "darwin/darwin_abi.hpp"
#include "darwin/darwin_crt.hpp"
#include "darwin/darwin_libsystem_ext.hpp"
#include "engines/java/java_native_foundation.hpp"
#include "darwin/libcxx_bridge.hpp"
#include "frameworks/darwin_compat_shims.hpp"
#include "frameworks/frameworks_core.hpp"
#include "frameworks/frameworks_ext.hpp"
#include "frameworks/host_net.hpp"
#include "game/engine_module.hpp"
#include "game/game_profile.hpp"
#include "game/game_runner.hpp"
#include "graphics/gl/gl_api.hpp"
#include "graphics/gl/gl_frame_shot.hpp"
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include "graphics/mvk/mvk_guest.hpp"
#include "graphics/mvk/mvk_names.hpp"
#include "loader/dyld_compat.hpp"
#include "loader/name_constants.hpp"
#include "objc/objc_runtime.hpp"
#include "darwin/thread_placement.hpp"
#include "x86/guest.hpp"
#include "x86/speed_test.hpp"

void register_bench_steam(machlator::loader::SymbolResolver&, machlator::loader::DyldRuntime&);  // bench_steam.cpp
int bench_gl_same(unsigned buffer, const void* model, unsigned at, unsigned n);                   // bench_gl.cpp
using namespace machlator;

double bench_heard(long index);  // bench_media.cpp

namespace machlator::darwin {
void init_darwin_sys_context(loader::DyldRuntime* dyld, const std::string& exe_path);
}
extern "C" void darwin_set_program_args(int argc, char** argv);  // darwin_sysctl_env.cpp

// functions with a structure by value, a result through memory and the like, for the programs in programs/ to call
extern "C" {
struct BenchBig { long a, b, c; };
struct BenchMixed { float x; int n; double y; };
struct BenchFour { float a, b, c, d; };
BenchBig bench_big(long a, BenchBig in) { return {in.a + a, in.b * 2, in.c - a}; }
BenchMixed bench_mixed(BenchMixed in, double k) { return {in.x * 2, in.n + 1, in.y * k}; }
BenchFour bench_four(BenchFour in, float k) { return {in.a * k, in.b * k, in.c * k, in.d * k}; }
double bench_many(int a, double b, long c, float d, short e, double f, long g, long h, double i, char j, unsigned short k,
                  double l, double m, double n, double o, double p, float q, long r)
{
    return a + b + c + d + e + f + g + h + i + j + k + l + m + n + o + p + q + r;
}
// As libc++ moves a stream: its position, 136 bytes, goes by value to a function of the program and comes back the same way.
struct BenchPosition {
    static constexpr const char* kNotation = "{LLLLLLLLLLLLLLLLL}";
    unsigned char state[128];
    long off;
};
long bench_position(BenchPosition at, void* fn, void* self)
{
    using Move = BenchPosition (*)(void*, BenchPosition, unsigned);
    BenchPosition r = x86::callable(reinterpret_cast<Move>(fn))(self, at, 8);
    return r.off + r.state[0] + r.state[127];
}

// Vulkan functions for programs/vulkan.c, called as a driver's are.
VkResult vk_create_buffer(VkDevice d, const VkBufferCreateInfo* ci, const VkAllocationCallbacks* callbacks, VkBuffer* out)
{
    if (callbacks) return VK_ERROR_UNKNOWN;
    *out = reinterpret_cast<VkBuffer>(reinterpret_cast<uint64_t>(d) + ci->size);
    return VK_SUCCESS;
}
void vk_depth_bias(float* to, float a, float b, float c) { to[0] = a, to[1] = b, to[2] = c; }
void vk_barrier(uint64_t* to, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint64_t e, uint32_t f, uint64_t g, uint32_t h, uint64_t i)
{
    const uint64_t all[] = {a, b, c, d, e, f, g, h, i};
    memcpy(to, all, sizeof all);
}
void vk_draw_indexed(int64_t* to, uint32_t a, uint32_t b, uint32_t c, int32_t d, uint32_t e) { to[0] = a, to[1] = b, to[2] = c, to[3] = d, to[4] = e; }
void vk_new_thing(double* to, uint32_t a, float b, const void* c) { to[0] = a, to[1] = b, to[2] = c == to; }
PFN_vkVoidFunction bench_vulkan(const char* name)
{
    const std::string n = name;
    void* const fn = n.starts_with("vkCreate") ? reinterpret_cast<void*>(&vk_create_buffer) : n == "vkCmdSetDepthBias" ? reinterpret_cast<void*>(&vk_depth_bias)
        : n == "vkCmdPipelineBarrier" ? reinterpret_cast<void*>(&vk_barrier) : n == "vkCmdDrawIndexed" ? reinterpret_cast<void*>(&vk_draw_indexed)
        : reinterpret_cast<void*>(&vk_new_thing);
    return gfx::mvk::guest::given(name, reinterpret_cast<PFN_vkVoidFunction>(fn), false);
}
int vk_missing(const char* name) { return strcmp(name, "vkNotHere") ? 1 : -7; }
int write_code(void* at, const void* code, size_t n)
{
    void* const page = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(at) & ~uintptr_t{4095});
    if (mprotect(page, 8192, PROT_READ | PROT_WRITE)) return 0;
    memcpy(at, code, n);
    __builtin___clear_cache(static_cast<char*>(at), static_cast<char*>(at) + n);
    return mprotect(page, 8192, x86::active() ? PROT_READ : PROT_READ | PROT_EXEC) == 0;
}
int bench_lead(void* at, const char* name)
{
    using namespace gfx::mvk;
    const auto target = reinterpret_cast<uint64_t>(bench_vulkan(name));
    uint8_t x86_code[kX86JumpBytes];
    uint32_t code[kJumpBytes / 4];
    encode_x86_jump(x86_code, target);
    encode_jump(code, target);
    return x86::active() ? write_code(at, x86_code, sizeof x86_code) : write_code(at, code, sizeof code);
}
int bench_lead_missing(void* at, const char* name)
{
    using namespace gfx::mvk;
    const auto text = reinterpret_cast<uint64_t>(name), target = reinterpret_cast<uint64_t>(x86::host_fn(&vk_missing));
    uint8_t x86_code[kX86NamedStubBytes];
    uint32_t code[kNamedStubBytes / 4];
    encode_x86_named_stub(x86_code, text, target);
    encode_named_stub(code, text, target);
    return x86::active() ? write_code(at, x86_code, sizeof x86_code) : write_code(at, code, sizeof code);
}

long bench_call_back(long (*fn)(long, void*), long n, void* arg)
{
    long sum = 0;
    for (long i = 0; i < n; i++) sum += fn(i, arg);
    return sum;
}
long bench_call_back_held(long (*fn)(long, void*), long n, void* arg, int* left)
{
    struct Held {
        int* left;
        ~Held() { ++*left; }
    } held{left};
    return bench_call_back(fn, n, arg);
}
}

namespace {
loader::SymbolResolver* g_resolver = nullptr;
loader::DyldRuntime* g_dyld = nullptr;

// The nearest symbol below an address of a loaded image, for a readable stack.
std::string name_of(uintptr_t pc) {
    uintptr_t base = 0;
    const char* image = nullptr;
    char text[400];
    if (!g_dyld || !g_dyld->find_image_for_address(pc, base, image)) {
        std::snprintf(text, sizeof(text), "%#lx", static_cast<unsigned long>(pc));
        return text;
    }
    loader::LoadedImage* img = g_dyld->find_loaded(image);
    std::string best = "?";
    uint64_t at = 0;
    if (!img || !img->parsed.has_symtab) return best;
    const uint8_t* slice = img->parsed.slice_data();
    const auto* syms = reinterpret_cast<const macho::Nlist64*>(slice + img->parsed.symtab.symoff);
    const char* strs = reinterpret_cast<const char*>(slice + img->parsed.symtab.stroff);
    const uint64_t vm = static_cast<uint64_t>(static_cast<intptr_t>(pc) - img->slide);
    for (uint32_t i = 0; i < img->parsed.symtab.nsyms; ++i) {
        if ((syms[i].n_type & 0xe) == 0xe && !(syms[i].n_type & 0xe0) && syms[i].n_value <= vm && syms[i].n_value > at) {
            at = syms[i].n_value;
            best = strs + syms[i].n_strx;
        }
    }
    std::snprintf(text, sizeof(text), "%s + %llu  (%s vm 0x%llx)", best.substr(0, 250).c_str(),
                  static_cast<unsigned long long>(vm - at), loader::dylib_basename(image).c_str(),
                  static_cast<unsigned long long>(vm));
    return text;
}

void on_crash(int sig, siginfo_t* si, void* raw) {
    if (x86::fault(sig, si, raw)) return;
    const auto* uc = static_cast<const ucontext_t*>(raw);
    std::fprintf(stderr, "CRASH: signal %d at address %p, pc %#llx lr %#llx\n", sig, si->si_addr,
                 static_cast<unsigned long long>(uc->uc_mcontext.pc), static_cast<unsigned long long>(uc->uc_mcontext.regs[30]));
    for (int i = 0; i < 31; ++i) {
        std::fprintf(stderr, "%sx%-2d %016llx", i % 4 ? "  " : i ? "\n  " : "  ", i, static_cast<unsigned long long>(uc->uc_mcontext.regs[i]));
    }
    std::fputc('\n', stderr);
    uint64_t fp = uc->uc_mcontext.regs[29];
    for (int i = 0; i < 12 && fp > 0x10000 && !(fp & 7); ++i) {
        const auto* f = reinterpret_cast<const uint64_t*>(fp);
        std::fprintf(stderr, "  host %#llx\n", static_cast<unsigned long long>(f[1]));
        if (f[0] <= fp) break;
        fp = f[0];
    }
    uint32_t small[8] = {}, eip[24] = {};
    for (int i = 0, n = x86::program_calls32(raw, small, eip, 24); i < n; ++i) {
        char where[256];
        x86::program_name32(eip[i], where, sizeof(where));
        std::fprintf(stderr, "  %s %s\n", i ? "by" : "32-bit program at", where);
    }
    uint64_t rip = 0, gpr[16] = {};
    if (x86::program_state(raw, &rip, gpr)) {
        static const char* const names[16] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
                                              "r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15"};
        std::fprintf(stderr, "  program at %s\n", name_of(rip).c_str());
        for (int i = 0; i < 16; ++i) {
            std::fprintf(stderr, "%s%-3s %016llx", i % 4 ? "  " : i ? "\n  " : "  ", names[i], static_cast<unsigned long long>(gpr[i]));
        }
        std::fputc('\n', stderr);
        uint64_t bp = gpr[5];
        for (int i = 0; i < 24 && bp > 0x10000 && !(bp & 7); ++i) {
            const auto* f = reinterpret_cast<const uint64_t*>(bp);
            if (f[1] < 0x1000) break;
            std::fprintf(stderr, "  by %s\n", name_of(f[1]).c_str());
            if (f[0] <= bp) break;
            bp = f[0];
        }
    }
    _exit(3);
}

// BENCH_STACKS=<seconds>: from then on, every five seconds, where each of the program's threads is.
void on_stack_signal(int, siginfo_t*, void* raw) {
    uint64_t rip = 0, gpr[16] = {};
    if (!x86::program_state(raw, &rip, gpr)) return;
    std::string text = "THREAD " + std::to_string(gettid()) + " at " + name_of(rip) + "\n";
    uint64_t bp = gpr[5];
    for (int i = 0; i < 24 && bp > 0x10000 && !(bp & 7) && msync(reinterpret_cast<void*>(bp & ~4095ull), 8192, MS_ASYNC) == 0; ++i) {
        const auto* f = reinterpret_cast<const uint64_t*>(bp);
        if (f[1] < 0x1000) break;
        text += "  by " + name_of(f[1]) + "\n";
        if (f[0] <= bp) break;
        bp = f[0];
    }
    std::fputs(text.c_str(), stderr);
}
// BENCH_PAD=<seconds>: from then on a player with a gamepad: A, the directions, the left stick.
void* use_pad(void*) {
    sleep(static_cast<unsigned>(std::atoi(std::getenv("BENCH_PAD"))));
    for (int n = 0;; ++n) {
        for (const bool down : {true, false}) {
            frameworks::VirtualGamepadState st;
            if (down && n % 3 != 2) st.buttons = 1u << (n % 3 ? 0 : 9 + n / 3 % 4);
            if (down && n % 3 == 2) st.lx = n % 2 ? 1.0f : -1.0f;
            frameworks::set_virtual_gamepad_state(st);
            frameworks::hid_gamepad_feed(st);
            usleep(300000);
        }
        std::fprintf(stderr, "---- pad %d\n", n);
    }
}
// BENCH_KEYS=<seconds>: from then on a player who presses Escape, the space bar, Return and the mouse button in turn.
void* press_keys(void*) {
    sleep(static_cast<unsigned>(std::atoi(std::getenv("BENCH_KEYS"))));
    for (int n = 0;; ++n) {
        static constexpr uint16_t kKeys[] = {53, 49, 36};
        if (n % 4 == 3) frameworks::push_mouse_move_absolute(0.5f, 0.4f + 0.05f * static_cast<float>(n / 4 % 8));
        for (const bool down : {true, false}) {
            if (n % 4 == 3) frameworks::push_mouse_button(0, down);
            else frameworks::push_key(kKeys[n % 4], down);
            usleep(300000);
        }
        std::fprintf(stderr, "---- key %d\n", n);
        sleep(2);
    }
    return nullptr;
}
// BENCH_PRESS=<title>: a player who presses the button of that name in each form shown; BENCH_FORM=1: what the forms are.
void answer_form(const char* json) {
    const std::string form = json ? json : "";
    if (std::getenv("BENCH_FORM")) std::fprintf(stderr, "---- form %s\n", form.c_str());
    const char* const title = std::getenv("BENCH_PRESS");
    const size_t at = title ? form.find("\"t\":\"" + std::string(title) + "\"") : std::string::npos;
    const size_t id = at == std::string::npos ? at : form.rfind("{\"id\":", at);
    if (id == std::string::npos) return;
    std::thread([button = std::atoi(form.c_str() + id + 6)] {
        usleep(500000);
        std::fprintf(stderr, "---- press %d\n", button);
        frameworks::ui_form_event(button, 1, "", 0);
    }).detach();
}
void* tell_stacks(void*) {
    sleep(static_cast<unsigned>(std::atoi(std::getenv("BENCH_STACKS"))));
    for (int n = 0; n < 3; ++n, sleep(5)) {
        std::fprintf(stderr, "---- stacks %d\n", n);
        DIR* const all = opendir("/proc/self/task");
        while (const dirent* e = all ? readdir(all) : nullptr) {
            const int tid = std::atoi(e->d_name);
            if (tid > 0 && tid != gettid()) tgkill(getpid(), tid, SIGXCPU), usleep(100000);
        }
        if (all) closedir(all);
    }
    return nullptr;
}

// A constant nobody provides, as game_runner.cpp does it
void* name_constant_slot(const std::string& sym) {
    const std::string text = loader::name_constant_text(sym);
    if (text.empty()) return nullptr;
    static std::unordered_map<std::string, void**> s_made;
    void**& slot = s_made[sym];
    if (!slot) slot = new void*(frameworks::framework_string_constant(text.c_str()));
    return slot;
}

// An import nobody provides: a stub that says its name when it is called and answers 0, as on a phone.
void* unresolved(const std::string& lib, const std::string& sym, loader::ImportUse use) {
    static std::unordered_map<std::string, void*> s_made;
    if (auto it = s_made.find(sym); it != s_made.end()) return it->second;
    std::fprintf(stderr, "UNRESOLVED %s (%s, %s)\n", sym.c_str(), loader::dylib_basename(lib).c_str(),
                 use == loader::ImportUse::kCall ? "called" : use == loader::ImportUse::kAddress ? "address" : "by name");
    if (sym.rfind("_OBJC_CLASS_$_", 0) == 0 || sym.rfind("_OBJC_METACLASS_$_", 0) == 0) {  // as game_runner.cpp does it
        const bool is_class = sym.rfind("_OBJC_CLASS_$_", 0) == 0;
        objc::ObjcClass* const cls = objc::register_placeholder_class(sym.c_str() + (is_class ? 14 : 18));
        return is_class ? static_cast<void*>(cls) : static_cast<void*>(cls->isa);
    }
    if (use == loader::ImportUse::kAddress) return s_made.emplace(sym, std::calloc(1, 256)).first->second;
    static uint8_t* page = nullptr;
    static size_t used = 4096;
    if (used + 64 > 4096) {
        page = static_cast<uint8_t*>(mmap(nullptr, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
        used = 0;
    }
    uint8_t* code = page + used;
    used += 64;
    const uint32_t words[4] = {0x58000080, 0x580000B0, 0xD61F0200, 0xD503201F};  // ldr x0, name; ldr x16, handler; br x16
    const char* name = strdup(sym.c_str());
    void* (*handler)(const char*) = +[](const char* n) -> void* {
        std::fprintf(stderr, "CALLED WITHOUT AN IMPLEMENTATION: %s\n", n);
        return nullptr;
    };
    std::memcpy(code, words, 16);
    std::memcpy(code + 16, &name, 8);
    std::memcpy(code + 24, &handler, 8);
    __builtin___clear_cache(reinterpret_cast<char*>(code), reinterpret_cast<char*>(code) + 32);
    s_made.emplace(sym, code);
    return code;
}

struct Run {
    std::string path;
    int argc;
    char** argv;
    int ret;
};

void* run_program(void* p) {
    auto* const run = static_cast<Run*>(p);
    std::string err;
    loader::LoadedImage* const img = g_dyld->load_image(run->path, err, false);
    if (!img) {
        std::fprintf(stderr, "%s: %s\n", run->path.c_str(), err.c_str());
        run->ret = 5;
        return nullptr;
    }
    for (const auto& s : img->parsed.segments) {
        if (s.segname == "__PAGEZERO" && x86::active()) darwin::allow_low_memory(s.vmsize);
    }
    game::run_image_hooks(*img, game::RunnerConfig{});  // what an engine changes in its program (engines/feral)
    objc::register_macho_objc_metadata(*img);
    darwin_set_program_args(run->argc, run->argv);
    g_dyld->run_all_initializers();
    static char* apple_list[2] = {run->argv[0], nullptr};
    if (x86::active()) {
        run->ret = x86::run_main(reinterpret_cast<uintptr_t>(img->entry_point()), img->parsed.start_vmaddr != 0, run->argc, run->argv, environ,
                                 apple_list);
    } else {
        run->ret = reinterpret_cast<int (*)(int, char**, char**, char**)>(img->entry_point())(run->argc, run->argv, environ, apple_list);
    }
    reinterpret_cast<void (*)(int)>(g_resolver->find("", "_exit"))(run->ret);
    return nullptr;
}
bool is_intel(const char* path)
{
    unsigned head[12] = {};
    if (std::FILE* f = std::fopen(path, "rb")) {
        if (std::fread(head, sizeof head, 1, f) != 1) head[0] = head[1] = 0;
        std::fclose(f);
    }
    // CPU_TYPE_X86_64; in a file for several processors the first or the second
    if (head[0] == 0xBEBAFECA) return head[2] == 0x07000001 || head[7] == 0x07000001;
    return head[1] == 0x01000007;
}

// starts_another.c: the program that takes the first one's place. The runner would start it; here it looks at what it got.
struct TheGame {
    std::string path;
    std::vector<std::string> argv, env;
} g_the_game;
void take_the_game() {
    darwin::set_spawn_handler(+[](const std::string&, const std::vector<std::string>&) { return 8; });
    darwin::set_exec_handler(
        +[](const std::string& path, std::vector<std::string> args, std::vector<std::string> env, bool) {
            g_the_game = {path, std::move(args), std::move(env)};
            return 0;
        },
        +[] {
            char cwd[4096];
            const bool ok = g_the_game.path.ends_with("the_game") && g_the_game.argv == std::vector<std::string>{"the_game", "-jar", "desktop.jar"} &&
                            g_the_game.env == std::vector<std::string>{"HELPER=yes", "PATH=/usr/bin"} && getcwd(cwd, sizeof(cwd)) &&
                            std::strcmp(cwd, "/tmp") == 0;
            std::printf("%s the game: its arguments, its environment and the folder it was started in\n%s\n", ok ? "ok  " : "FAIL",
                        ok ? "all passed" : "failed");
            ::_exit(ok ? 0 : 1);
        },
        +[](const std::string& path) { return path.ends_with("the_game"); });
}

int bench(int argc, char** argv) {
    mallopt(-204, 0);                     // M_BIONIC_SET_HEAP_TAGGING_LEVEL: none, as game_runner.cpp has it
    setvbuf(stdout, nullptr, _IONBF, 0);  // what was checked before a crash is told
    if (argc < 2) {
        std::fprintf(stderr, "usage: runtime_bench <x86-64 Mach-O program> [arguments]\n");
        return 2;
    }
    if (argc > 2 && std::strcmp(argv[1], "--speed") == 0) {  // the launcher speed test, with a memory order
        std::fputs(x86::speed_test(argv[2], argc > 3 ? std::atoi(argv[3]) : 0).c_str(), stdout);
        return 0;
    }
    struct sigaction sa {};
    sa.sa_sigaction = &on_crash;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    for (int s : {SIGSEGV, SIGBUS, SIGILL, SIGTRAP, SIGFPE, SIGABRT}) sigaction(s, &sa, nullptr);
    darwin::placement::note_main_thread();

    if (std::getenv("BENCH_STACKS")) {
        sa.sa_sigaction = &on_stack_signal;
        sa.sa_flags |= SA_RESTART;
        sigaction(SIGXCPU, &sa, nullptr);
        pthread_t teller;
        pthread_create(&teller, nullptr, &tell_stacks, nullptr);
    }
    if (std::getenv("BENCH_PAD")) {
        pthread_t player;
        pthread_create(&player, nullptr, &use_pad, nullptr);
    }
    if (std::getenv("BENCH_PRESS") || std::getenv("BENCH_FORM")) frameworks::set_ui_form_sink(&answer_form);
    if (std::getenv("BENCH_KEYS")) {
        pthread_t player;
        pthread_create(&player, nullptr, &press_keys, nullptr);
    }
    if (std::getenv("BENCH_LOG")) {  // everything the runtime says
        machlator::set_log_sink([](machlator::LogLevel, const char* tag, const char* text) { std::fprintf(stderr, "[%s] %s\n", tag, text); });
    }
    if (const char* store = std::getenv("BENCH_STORE")) x86::set_store_dir(store);  // where translated code is kept
    if (std::getenv("BENCH_SLIDE")) {  // the program does not get the address it would like
        ::mmap(reinterpret_cast<void*>(0x100000000), 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    }
    const bool small = x86::is_program32(argv[1]);
    if (small && !x86::begin(x86::Guest::kIntel32)) return 6;
    if (is_intel(argv[1]) && !x86::begin(x86::Guest::kIntel)) return 6;
    static loader::SymbolResolver resolver;
    static loader::DyldRuntime dyld(resolver);
    g_resolver = &resolver;
    g_dyld = &dyld;
    const std::string program = argv[1];
    static std::vector<std::string> s_args(argv + 2, argv + argc);  // the game's, with what an engine adds (collect_game_argv)
    if (std::getenv("BENCH_SWIFT")) {  // what prepare_for_swift does, and as early
        objc::set_arc_program(true);
        objc::set_raw_class_identity(true);
    }
    if (const size_t inside = program.rfind("/Contents/MacOS/"); inside != std::string::npos) {  // a program of an app
        const std::string bundle = program.substr(0, inside);
        std::string id = "bench.program";
        if (std::FILE* plist = std::fopen((bundle + "/Contents/Info.plist").c_str(), "rb")) {
            std::string text(1u << 20, '\0');
            text.resize(std::fread(text.data(), 1, text.size(), plist));
            std::fclose(plist);
            const std::string own = frameworks::info_plist_string(text, "CFBundleIdentifier");
            if (!own.empty()) id = own;
        }
        const char* const home = std::getenv("HOME");
        frameworks::set_app_paths(bundle, home ? home : "/tmp");
        frameworks::set_app_identity(id, program.substr(program.rfind('/') + 1));
        game::LaunchArgs la{bundle + "/Contents", "", &s_args};
        game::run_launch_args_hooks(la);
    }
    // the order of game_runner.cpp
    darwin::register_darwin_symbols(resolver, &dyld, program);
    darwin::register_libcxx_symbols(resolver);
    const char* const pools = std::getenv("BENCH_POOLS");  // 0: strings and containers stay after their pool, as up to 0.6.74
    objc::set_pool_rules(!(pools && *pools == '0'));
    objc::set_watch_freed(true);  // run_runtime_test.py fails a program whose log names a use of a freed object
    objc::register_objc_runtime(resolver);
    frameworks::register_framework_shims(resolver);
    frameworks::register_extended_framework_shims(resolver);
    audio::register_audio_shims(resolver);
    objc::register_block_classes();
    frameworks::register_foundation_extras(resolver);
    frameworks::register_darwin_compat_shims(resolver, dyld);
    frameworks::register_host_net_shims(resolver);
    gfx::gl::register_opengl_framework(resolver, nullptr);  // over bench_gl.cpp
    if (const char* shots = std::getenv("BENCH_SHOT")) gfx::gl::watch_for_frame_shot(shots);  // the folder to put machlator_probe in
    x86::register_intel_symbols(resolver);
    register_bench_steam(resolver, dyld);
    resolver.register_host_symbol("_bench_take_the_game", x86::host_fn(&take_the_game));
    resolver.register_host_symbol("_bench_drawn_apart", x86::host_fn(+[](int on) {  // programs/apart.c
        static std::atomic<int> s_on;
        s_on = on;
        gfx::gl::set_drawn_apart(+[]() noexcept { return s_on.load() != 0; });
    }));
    resolver.register_host_symbol("_bench_gl_same", x86::host_fn(&bench_gl_same));
    resolver.register_host_symbol("_bench_gl_copied", x86::host_fn(+[](int which) -> unsigned {
        uint64_t sums[5] = {};
        return x86::buffer_copies32(sums) ? static_cast<unsigned>(sums[which]) : 0;
    }));
    resolver.register_host_symbol("_bench_big", x86::host_fn(&bench_big));
    resolver.register_host_symbol("_bench_mixed", x86::host_fn(&bench_mixed));
    resolver.register_host_symbol("_bench_position", x86::host_fn(&bench_position));
    resolver.register_host_symbol("_bench_four", x86::host_fn(&bench_four));
    resolver.register_host_symbol("_bench_many", x86::host_fn(&bench_many));
    resolver.register_host_symbol("_bench_call_back", x86::host_fn(&bench_call_back));
    resolver.register_host_symbol("_bench_call_back_held", x86::host_fn(&bench_call_back_held));
    resolver.register_host_symbol("_bench_vulkan", x86::host_fn_as<void* (*)(const char*)>(reinterpret_cast<void*>(&bench_vulkan)));
    resolver.register_host_symbol("_bench_lead", x86::host_fn(&bench_lead));
    resolver.register_host_symbol("_bench_lead_missing", x86::host_fn(&bench_lead_missing));
    resolver.register_host_symbol("_bench_register", x86::host_fn(+[](long which) -> long {
        x86::Registers r;
        return x86::caller_registers(r) ? static_cast<long>(r.gpr[which & 15]) : -1;
    }));
    // The C++ throws of the program as an engine module sees them: the name of the last one's type, and the register rbx of
    // the function that threw.
    static struct {
        long n = 0, rbx = 0;
        char type[64] = {};
    } s_thrown;
    darwin::set_throw_observer(+[](void*, const char* type) {
        ++s_thrown.n;
        std::snprintf(s_thrown.type, sizeof(s_thrown.type), "%s", type);
        x86::Registers r;
        s_thrown.rbx = x86::caller_registers(r) ? static_cast<long>(r.gpr[3]) : -1;
    });
    static std::map<std::string, int64_t> s_live;
    resolver.register_host_symbol("_bench_live_mark", x86::host_fn(+[]() -> void {
        s_live.clear();
        for (auto& [name, n] : objc::live_by_class()) s_live[name] = n;
    }));
    resolver.register_host_symbol("_bench_live_grown", x86::host_fn(+[](long limit) -> long {
        long more = 0;
        std::string names;
        for (auto& [name, n] : objc::live_by_class()) {
            const int64_t d = n - (s_live.count(name) ? s_live[name] : 0);
            more += d;
            if (d > 0) names += " " + name + "+" + std::to_string(d);
        }
        if (more > limit) std::printf("     grown:%s\n", names.c_str());
        return more;
    }));
    resolver.register_host_symbol("_bench_throws", x86::host_fn(+[]() -> long { return s_thrown.n; }));
    resolver.register_host_symbol("_bench_thrown_type", x86::host_fn(+[]() -> const char* { return s_thrown.type; }));
    resolver.register_host_symbol("_bench_thrown_rbx", x86::host_fn(+[]() -> long { return s_thrown.rbx; }));
    resolver.register_host_symbol("_bench_heard", x86::host_fn(&bench_heard));
    resolver.register_host_symbol("_bench_pad_present", x86::host_fn(+[]() -> int { frameworks::set_gamepad_present(true); return 0; }));
    resolver.register_host_symbol("_bench_pad_press", x86::host_fn(+[]() -> int {  // void() would be a function of unknown type
        frameworks::VirtualGamepadState st;
        st.buttons = 1;
        frameworks::set_virtual_gamepad_state(st);
        frameworks::hid_gamepad_feed(st);
        return 0;
    }));
    resolver.set_unresolved_handler(&unresolved);
    resolver.set_constant_finder(&name_constant_slot);
    darwin::init_darwin_sys_context(&dyld, program);
    dyld.set_image_mapped_hook([](loader::LoadedImage& img) {
        objc::register_macho_objc_metadata(img);
        const std::string& path = img.parsed.path;
        if (path.size() > 13 && path.compare(path.size() - 13, 13, "/libjvm.dylib") == 0) {  // as java_vm.cpp does
            uint64_t off = 0;
            bool weak = false;
            const bool found = img.parsed.find_export("_JNI_GetCreatedJavaVMs", off, weak);
            engines::java::provide_native_foundation(*g_resolver, path, found ? reinterpret_cast<void*>(img.base + off) : nullptr);
        }
    });
    dyld.set_before_initializers_hook([] { objc::run_pending_loads(); });
    if (const char* swift = std::getenv("BENCH_SWIFT")) dyld.set_system_library_dir("/usr/lib/swift/", swift);
    if (const char* libraries = std::getenv("BENCH_LIBRARIES")) x86::set_library_dir(libraries);
    if (x86::active()) x86::add_libraries(dyld);

    static std::vector<char*> s_argv{argv[1]};
    for (std::string& a : s_args) s_argv.push_back(a.data());
    s_argv.push_back(nullptr);
    if (small) {
        darwin_set_program_args(static_cast<int>(s_argv.size()) - 1, s_argv.data());
        x86::when_loaded32(+[] {  // programs32/ready.c
            if (auto* const word = static_cast<unsigned*>(x86::program_symbol32("_g_bench_word"))) *word = 0x600d0000u + x86::blank_text32(" -BENCHTEXT");
        });
        const char* const id = std::getenv("BENCH_PROFILE");  // the game's, by its id
        if (game::GameProfile* const profile = id ? game::find_profile(id) : nullptr) profile->prepare(game::RunnerConfig{});
        const int ret = x86::run_program32(resolver, program, static_cast<int>(s_argv.size()) - 1, s_argv.data(), environ);
        reinterpret_cast<void (*)(int)>(resolver.find("", "_exit"))(ret);
    }
    Run run{program, static_cast<int>(s_argv.size()) - 1, s_argv.data(), 0};
    run_program(&run);
    return run.ret;
}
}  // namespace

// The program's main thread is the one the functions are registered on, with a stack as run_game_on_stack gives it.
int main(int argc, char** argv) {
    static struct {
        int argc;
        char** argv;
        int ret;
    } all{argc, argv, 0};
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64u << 20);
    pthread_t thread;
    if (pthread_create(&thread, &attr, +[](void*) -> void* {
            all.ret = bench(all.argc, all.argv);
            return nullptr;
        }, nullptr) != 0) return 7;
    pthread_join(thread, nullptr);
    return all.ret;
}
