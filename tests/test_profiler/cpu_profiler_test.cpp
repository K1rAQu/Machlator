// The CPU function profiler (runtime/game/cpu_profiler.cpp) on this PC: the share of CPU time of functions whose share
// is known, their callers, a thread that only sleeps, threads that come and go, an image of the game described by hand.
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <pthread.h>
#include <signal.h>

#include "../../runtime/core/logger.hpp"
#include "../../runtime/game/cpu_profiler.hpp"

namespace machlator {
void log_msg(LogLevel, const char* tag, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::printf("[%s] ", tag);
    std::vprintf(fmt, ap);
    std::printf("\n");
    va_end(ap);
}
}  // namespace machlator

namespace prof = machlator::game::cpu_profiler;
using Clock = std::chrono::steady_clock;

static int g_failed = 0;
static void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failed;
}

#define NOINLINE extern "C" __attribute__((noinline, used, visibility("default")))
static volatile uint64_t g_sink;
// Called at the end of each: on x86 a function that calls nothing has no stack frame, and there is no link register to
// see its caller by (arm64 has one).
NOINLINE void keep(uint64_t x) { g_sink = x; }
NOINLINE void spin_for_us(int us) {
    const auto until = Clock::now() + std::chrono::microseconds(us);
    uint64_t x = 1;
    while (Clock::now() < until) {
        for (int i = 0; i < 2000; ++i) x = x * 6364136223846793005ull + 1442695040888963407ull;
    }
    g_sink = x;
}
NOINLINE void burn_three_quarters() {
    uint64_t x = g_sink;
    for (int i = 0; i < 3000000; ++i) x = x * 6364136223846793005ull + 1442695040888963407ull;
    keep(x);
    asm volatile("" ::: "memory");
}
NOINLINE void burn_one_quarter() {
    uint64_t x = g_sink;
    for (int i = 0; i < 1000000; ++i) x = x * 6364136223846793005ull + 1442695040888963407ull;
    keep(x);
    asm volatile("" ::: "memory");
}
NOINLINE void game_frame() {
    burn_three_quarters();
    burn_one_quarter();
    asm volatile("" ::: "memory");
}

// "... 74.9% <name>..." -> 74.9; 0 when the name is not there.
static double share(const std::string& line, const std::string& name) {
    const size_t list = line.find(" | ");
    size_t at = line.find(name, list);
    while (at != std::string::npos) {
        const size_t pct = line.rfind("% ", at);
        size_t from = line.find_last_of(" ;", pct - 1);
        // The caller in brackets names functions too: only what directly follows its percentage counts.
        if (pct != std::string::npos && line.find_first_of("(;", pct) >= at) return std::atof(line.c_str() + from + 1);
        at = line.find(name, at + 1);
    }
    return 0;
}

int main() {
    prof::set_manual_reports(true);
    check(prof::start(SIGRTMIN + 8, ~uintptr_t{0}), "started");
    std::atomic<bool> quit{false};
    std::thread busy([&] {
        pthread_setname_np(pthread_self(), "busy");
        while (!quit) game_frame();
    });
    std::thread idle([&] {
        pthread_setname_np(pthread_self(), "idle");
        while (!quit) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(1300));
    (void)prof::report(1.0);  // the threads are known now
    for (int i = 0; i < 40; ++i) {  // threads that end while they are watched
        std::thread([] { spin_for_us(20000); }).detach();
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
    }
    const std::vector<std::string> r = prof::report(3.2);
    std::string own, incl;
    bool idle_shown = false;
    for (const std::string& l : r) {
        std::printf("  %s\n", l.c_str());
        if (l.find(", busy (tid") != std::string::npos) (l.find("time of its own") != std::string::npos ? own : incl) = l;
        idle_shown |= l.find(", idle (tid") != std::string::npos;
    }
    const double a = share(own, "burn_three_quarters"), b = share(own, "burn_one_quarter");
    std::printf("  own time: %.1f %% and %.1f %%\n", a, b);
    check(a > 68 && a < 82 && b > 18 && b < 32, "the two functions' shares");
    check(own.find("burn_three_quarters (from") != std::string::npos && own.find("game_frame)") != std::string::npos,
          "and who calls them");
    check(share(incl, "burn_three_quarters") > 68, "time with callees of a leaf is its own time");
    check(incl.find("game_frame") == std::string::npos, "what everything runs under is left out");
    check(!idle_shown, "a thread that sleeps is not shown");
    const size_t core = own.find("% of a core");
    const double of_core = core == std::string::npos ? 0 : std::atof(own.c_str() + own.rfind(' ', core) + 1);
    std::printf("  %.0f %% of a core\n", of_core);
    check(of_core > 80 && of_core < 120, "its CPU time");

    // The same code as an image of the game: functions by their starts, a C++ symbol, one without a name.
    prof::Image img;
    img.name = "Player.dylib";
    const auto lo = reinterpret_cast<uintptr_t>(&burn_three_quarters), hi = reinterpret_cast<uintptr_t>(&burn_one_quarter);
    const auto frame = reinterpret_cast<uintptr_t>(&game_frame);
    img.base = std::min({lo, hi, frame});
    img.span = std::max({lo, hi, frame}) + 256 - img.base;
    for (uintptr_t f : {lo, hi, frame}) img.starts.push_back(static_cast<uint32_t>(f - img.base));
    std::sort(img.starts.begin(), img.starts.end());
    img.names = {{static_cast<uint32_t>(lo - img.base), "__ZN5Scene6RenderEPKc"}};
    char quarter[64];
    std::snprintf(quarter, sizeof(quarter), "Player.dylib+0x%x", static_cast<uint32_t>(hi - img.base));
    prof::add_image(std::move(img));
    (void)prof::report(1.0);
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));
    own.clear();
    for (const std::string& l : prof::report(2.0)) {
        if (l.find(", busy (tid") != std::string::npos && l.find("time of its own") != std::string::npos) own = l;
    }
    std::printf("  %s\n", own.c_str());
    check(share(own, "Player.dylib") > 68 && own.find(" Scene::Render") != std::string::npos, "an image's symbol");
    check(own.find(quarter) != std::string::npos, "and a function without one by its offset");
    quit = true;
    busy.join();
    idle.join();
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    std::fflush(stdout);
    std::_Exit(g_failed ? 1 : 0);
}