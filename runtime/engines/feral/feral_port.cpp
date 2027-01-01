// Games Feral Interactive brought to the Mac (Rise of the Tomb Raider, Deus Ex: Mankind Divided, Sleeping Dogs): Info.plist
// names the game's settings file under FeralRegistryPath.
//
// Before the game such a program opens a window of its own for the options. The window is a web page inside an AppKit
// window, which is not shown here, and the game waits behind it. The programs can start without it: the newer ones take the
// argument "no-feral-options", all of them know the box "do not show this window at start" of that very window, kept in the
// settings file. The options are in the games' own menus too.
//
// A loop of Deus Ex that may not end is given an end (glacier_sweep.hpp). The turns their Direct3D takes with its OpenGL
// context, thousands a frame, are taken here in one call each (feral_turns.hpp).

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../../core/logger.hpp"
#include "../../darwin/darwin_abi.hpp"
#include "../../darwin/darwin_tsd.hpp"
#include "../../frameworks/frameworks_core.hpp"
#include "../../game/engine_module.hpp"
#include "../../graphics/gl/gl_api.hpp"
#include "../../loader/macho_mapper.hpp"
#include "../../x86/guest.hpp"
#include "feral_settings.hpp"
#include "feral_turns.hpp"
#include "glacier_resources.hpp"
#include "glacier_sweep.hpp"

namespace machlator::engines::feral {
namespace {

constexpr const char* kTag = "MLR_FERAL";
constexpr const char* kWithout = "no-feral-options";

std::string read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    if (f) ss << f.rdbuf();
    return ss.str();
}

// The program's file, to be looked through.
class ProgramText {
public:
    explicit ProgramText(const std::string& path) {
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        struct stat st{};
        if (fd >= 0 && ::fstat(fd, &st) == 0 && st.st_size > 0) {
            void* const at = ::mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
            if (at != MAP_FAILED) text_ = {static_cast<const char*>(at), static_cast<size_t>(st.st_size)};
        }
        if (fd >= 0) ::close(fd);
    }
    ~ProgramText() {
        if (!text_.empty()) ::munmap(const_cast<char*>(text_.data()), text_.size());
    }
    ProgramText(const ProgramText&) = delete;
    ProgramText& operator=(const ProgramText&) = delete;
    std::string_view get() const { return text_; }

private:
    std::string_view text_;
};

// Written beside it and put in its place: a process killed meanwhile leaves the old file.
bool write_whole(const std::string& path, const std::string& text) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    const std::string beside = path + ".mlr_tmp";
    FILE* const f = std::fopen(beside.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    return (std::fclose(f) == 0 && ok && std::rename(beside.c_str(), path.c_str()) == 0) || (::unlink(beside.c_str()), false);
}

bool read_memory(void* to, uint64_t from, size_t n) {  // through the kernel: what is gone meanwhile is an error, no fault
    const iovec here{to, n}, there{reinterpret_cast<void*>(from), n};
    return ::process_vm_readv(::getpid(), &here, 1, &there, 1, 0) == static_cast<ssize_t>(n);
}

// Deus Ex: Mankind Divided ends itself with this exception when its scene did not load, and says nothing about the reason. The
// scene's object is in the throwing function's rbx.
void on_throw(void*, const char* type) {
    if (std::strcmp(type, "15zhalt_exception") != 0) return;
    x86::Registers r;
    if (!x86::caller_registers(r)) return MLR_LOGW(kTag, "The scene did not load; the program's registers are not known here");
    for (const std::string& line : scene_that_failed(&read_memory, r.gpr[3])) MLR_LOGW(kTag, "The scene did not load: %s", line.c_str());
}

void start_without_options(game::LaunchArgs& la) {
    if (la.contents_dir.empty()) return;
    const std::string plist = read_file(la.contents_dir + "/Info.plist");
    const std::string settings = frameworks::info_plist_string(plist, "FeralRegistryPath");
    if (settings.empty()) return;
    if (x86::active()) darwin::set_throw_observer(&on_throw);
    for (const std::string& a : *la.args) {
        if (a.find("feral-options") != std::string::npos) return;  // the player's own word
    }
    const ProgramText program(la.contents_dir + "/MacOS/" + frameworks::info_plist_string(plist, "CFBundleExecutable"));
    if (program.get().find(kWithout) != std::string_view::npos) {
        la.args->push_back(kWithout);
        MLR_LOGI(kTag, "A game of Feral Interactive: started with %s (its options window is a web page, which is not shown here)", kWithout);
        return;
    }
    const char* const home = std::getenv("HOME");
    if (!home) return;
    const std::string path = std::string(home) + "/Library/Application Support/" + settings;
    const std::string before = read_file(path);
    // "<folder>/<game>/Preferences Data": the names if the program does not say them.
    const std::filesystem::path place(settings);
    std::string maker = name_in_program(program.get(), "cnam"), name = name_in_program(program.get(), "pnam");
    if (maker.empty()) maker = place.begin()->string();
    if (name.empty()) name = place.parent_path().filename().string();
    std::string text = before;
    const size_t setup = setup_of(text, maker, name);
    // Sleeping Dogs' first settings (Contents/Resources/specifications.xml) are put in once, and noted by their name. They would
    // take the place of the size below: noted as put in, with the one other value they bring, the level of the graphics.
    if (before.empty() && frameworks::info_plist_string(plist, "CFBundleIdentifier") == "com.feralinteractive.sleepingdogs") {
        set_number(text, setup, "SettingsClass1GB", 1) && set_number(text, setup, "DefaultGraphicsLevel", 2);
    }
    const frameworks::DisplayConfig screen = frameworks::get_display_config();
    const bool ok = without_options_window(text, setup, static_cast<int>(screen.width), static_cast<int>(screen.height)) &&
                    (text == before || write_whole(path, text));
    MLR_LOGI(kTag, "A game of Feral Interactive: its options window (a web page, which is not shown here) %s (%s, %s)",
             ok ? "is switched off in its settings, the size of the picture there is the screen's"
                : "could not be switched off: the settings file is not what was expected",
             maker.c_str(), name.c_str());
}

// ---- The turns with the OpenGL context (feral_turns.hpp) ----
using TurnFn = bool (*)(void* object);
constexpr const char* kTurnsSwitch = "MACHLATOR_FERAL_TURNS";
enum class Turns : int { kLearning, kKnown, kOff };
std::atomic<Turns> g_turns{Turns::kLearning};
TurnFields g_fields;
TurnKeys g_keys;              // once g_turns is kKnown
uint64_t* g_slots = nullptr;  // the two functions' places in the class's table
uint64_t g_own[2] = {};       // the program's functions
thread_local TurnKeys t_seen;

template <typename T>
T& field(void* object, uint32_t at) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(object) + at); }
bool own_turn(int which, void* object) { return x86::callable(reinterpret_cast<TurnFn>(g_own[which]))(object); }

// The program's own functions again, for good.
void turns_off(const char* why) {
    if (g_turns.exchange(Turns::kOff, std::memory_order_acq_rel) == Turns::kOff) return;
    for (int i : {0, 1}) __atomic_store_n(g_slots + i, g_own[i], __ATOMIC_RELEASE);
    MLR_LOGW(kTag, "Direct3D's turns with the OpenGL context: left to the program (%s)", why);
}

// The first turns are the program's own, and one is watched: which of the thread's values it sets.
[[gnu::noinline]] bool watched_take(void* object) {
    t_seen = {};
    if (g_turns.load(std::memory_order_acquire) == Turns::kOff || !field<uint64_t>(object, g_fields.ready) ||
        gfx::gl::current_context()) {
        return own_turn(0, object);
    }
    void* const* const values = darwin::tsd_table();
    const std::vector<void*> before(values, values + darwin::kTsdSlots);
    const bool answer = own_turn(0, object);
    if (!answer || field<uint32_t>(object, g_fields.depth) != 1) return answer;
    if (!t_seen.taken(before.data(), values, before.size(), field<void*>(object, g_fields.context), object)) {
        turns_off("a turn sets other values of the thread than expected");
    }
    return answer;
}
[[gnu::noinline]] bool watched_leave(void* object) {
    const TurnKeys seen = field<uint32_t>(object, g_fields.depth) == 1 ? std::exchange(t_seen, TurnKeys{}) : TurnKeys{};
    const bool answer = own_turn(1, object);
    if (!seen.known()) return answer;
    void* const* const values = darwin::tsd_table();
    if (field<uint32_t>(object, g_fields.depth) != 0 || values[seen.context] || values[seen.object]) {
        turns_off("a turn does not end as expected");
        return answer;
    }
    static std::atomic<bool> s_first{true};
    if (!s_first.exchange(false)) return answer;
    g_keys = seen;
    Turns learning = Turns::kLearning;
    if (g_turns.compare_exchange_strong(learning, Turns::kKnown, std::memory_order_acq_rel)) {
        MLR_LOGI(kTag, "Direct3D's turns with the OpenGL context: one call each way now (%s=0: the program's own functions)", kTurnsSwitch);
    }
    return answer;
}

// The same as the program's, step by step.
bool take_turn(void* object) {
    if (g_turns.load(std::memory_order_acquire) != Turns::kKnown) [[unlikely]] return watched_take(object);
    if (!field<uint64_t>(object, g_fields.ready)) return false;
    void* const context = field<void*>(object, g_fields.context);
    const int error = gfx::gl::lock_context(context);
    if (++field<uint32_t>(object, g_fields.depth) > 1) return true;
    gfx::gl::make_context_current(context);
    void** const values = darwin::tsd_table();
    values[g_keys.context] = context;
    values[g_keys.object] = object;
    return error == 0;
}
bool leave_turn(void* object) {
    if (g_turns.load(std::memory_order_acquire) != Turns::kKnown) [[unlikely]] return watched_leave(object);
    if (!field<uint64_t>(object, g_fields.ready)) return false;
    const bool last = --field<uint32_t>(object, g_fields.depth) == 0;
    const int error = gfx::gl::unlock_context(field<void*>(object, g_fields.context));
    if (!last || error != 0) return error == 0;
    const bool left = gfx::gl::make_context_current(nullptr);
    void** const values = darwin::tsd_table();
    values[g_keys.context] = values[g_keys.object] = nullptr;
    return left;
}

uint64_t address(const void* p) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p)); }

// Every place of the image's data that holds the address, and how many words follow it there.
template <typename F>
void each_pointer_to(const loader::LoadedImage& img, uint64_t to, F&& found) {
    for (const loader::ParsedSegment& segment : img.parsed.segments) {
        if (segment.segname.rfind("__DATA", 0) != 0) continue;
        for (const loader::ParsedSection& s : segment.sections) {
            if ((s.flags & 0xff) == 1 || (s.flags & 0xff) == 12 || s.addr % 8) continue;  // S_ZEROFILL, S_GB_ZEROFILL
            auto* const at = static_cast<uint64_t*>(img.vm_to_host(s.addr));
            for (size_t i = 0, n = s.size / 8; at && i < n; ++i) {
                if (at[i] == to) found(at + i, n - i);
            }
        }
    }
}

const uint8_t* find_name(const loader::LoadedImage& img, const char* name, size_t size) {
    for (const loader::ParsedSegment& segment : img.parsed.segments) {
        if (segment.segname != "__TEXT") continue;
        for (const loader::ParsedSection& s : segment.sections) {
            const void* const at = s.sectname == "__text" ? nullptr : img.vm_to_host(s.addr);
            if (const void* const found = at ? ::memmem(at, s.size, name, size) : nullptr) return static_cast<const uint8_t*>(found);
        }
    }
    return nullptr;
}

// `code`: the program's __text.
void take_over_turns(loader::LoadedImage& img, const uint8_t* code, size_t size) {
    constexpr char kClass[] = "17CMacOpenGLContext";
    constexpr size_t kHead = 80, kMost = 256;
    const char* const v = std::getenv(kTurnsSwitch);
    if (size < kHead || (v && std::strcmp(v, "0") == 0)) return;
    const uint8_t* const name = find_name(img, kClass, sizeof(kClass));
    if (!name) return;
    int pairs = 0;
    // The name <- the class's description (its second word) <- the word before the first virtual function.
    each_pointer_to(img, address(name), [&](uint64_t* named, size_t) {
        each_pointer_to(img, address(named - 1), [&](uint64_t* table, size_t words) {
            std::optional<TurnFields> before;
            for (size_t i = 1; i < std::min(words, kMost) && table[i] != 0; ++i) {
                const uint64_t at = table[i] - address(code);  // huge for one that is not the program's
                const uint8_t* const head = at <= size - kHead ? code + at : nullptr;
                if (head && before && fields_of_leave(head, kHead) == before && ++pairs == 1) {
                    g_fields = *before;
                    g_slots = table + i - 1;
                }
                before = head ? fields_of_take(head, kHead) : std::nullopt;
            }
        });
    });
    if (pairs != 1) {
        MLR_LOGI(kTag, "Direct3D's turns with the OpenGL context: %s, they stay the program's own", pairs ? "found more than once" : "not found");
        return;
    }
    const uintptr_t page = static_cast<uintptr_t>(::sysconf(_SC_PAGESIZE));
    const uintptr_t lo = address(g_slots) & ~(page - 1), hi = (address(g_slots + 2) + page - 1) & ~(page - 1);
    if (::mprotect(reinterpret_cast<void*>(lo), hi - lo, PROT_READ | PROT_WRITE) != 0) {  // data: it stays writable
        MLR_LOGW(kTag, "Direct3D's turns with the OpenGL context: the class's table cannot be changed (errno %d)", errno);
        return;
    }
    std::memcpy(g_own, g_slots, sizeof(g_own));
    g_slots[0] = address(x86::host_fn(&take_turn));
    g_slots[1] = address(x86::host_fn(&leave_turn));
}

// Before the program starts: the translator has seen nothing of its code yet, which is only read here (macho_mapper.cpp).
void on_program_mapped(loader::LoadedImage& img, const game::RunnerConfig&) {
    if (!x86::active() || !img.parsed.has_main) return;
    const loader::ParsedSection* const strings = img.parsed.find_section("__TEXT", "__cstring");
    const loader::ParsedSection* const text = img.parsed.find_section("__TEXT", "__text");
    const void* const names = strings ? img.vm_to_host(strings->addr) : nullptr;
    auto* const code = text ? static_cast<uint8_t*>(img.vm_to_host(text->addr)) : nullptr;
    if (code) take_over_turns(img, code, text->size);
    if (!names || !code || !::memmem(names, strings->size, kWithout, std::strlen(kWithout))) return;
    const std::optional<SweepLoop> loop = find_sweep_loop(code, text->size);
    if (!loop) return;
    const uintptr_t page = static_cast<uintptr_t>(::sysconf(_SC_PAGESIZE));
    const uintptr_t lo = reinterpret_cast<uintptr_t>(code + loop->count) & ~(page - 1);
    const uintptr_t hi = (reinterpret_cast<uintptr_t>(code + loop->first_end) + 2 + page - 1) & ~(page - 1);
    if (::mprotect(reinterpret_cast<void*>(lo), hi - lo, PROT_READ | PROT_WRITE) != 0) {
        MLR_LOGW(kTag, "The engine's sweep of a shape: its code cannot be changed (errno %d), it may go round for minutes", errno);
        return;
    }
    bound_sweep_loop(code, *loop);
    if (::mprotect(reinterpret_cast<void*>(lo), hi - lo, PROT_READ) != 0) MLR_LOGW(kTag, "The engine's code stays writable (errno %d)", errno);
    MLR_LOGI(kTag, "The engine's sweep of a shape (__text + 0x%zx) ends after %u rounds now: it could go round for minutes",
             loop->second_end, SweepLoop::kRounds + 1);
}
game::LaunchArgsHookRegistration g_registration(&start_without_options);
game::ImageHookRegistration g_image_registration(&on_program_mapped, game::HookFor::kAnyProcessor);

}  // namespace
}  // namespace machlator::engines::feral
