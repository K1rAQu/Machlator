// The rests of the compile governor (runtime/graphics/metal/compile_governor.cpp): a job beside the running game rests in
// proportion to its work on a hot phone, and gives its slot back before that.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>

#include "core/logger.hpp"
#include "graphics/metal/compile_governor.hpp"

namespace machlator {
void log_msg(LogLevel, const char*, const char*, ...) {}
namespace darwin {
int bulk_compile_core_count() { return 4; }
}
namespace gfx::vk::perf_hint {
float thermal_headroom() { return NAN; }
}
}  // namespace machlator

namespace gov = machlator::gfx::metal::compile_gov;
using Clock = std::chrono::steady_clock;

static void check(bool ok, const char* what) {
    if (ok) return;
    std::printf("FAILED: %s\n", what);
    std::exit(1);
}
static double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

// How long the destructor of a slot takes after `work_ms` of work.
static double rest_after(int work_ms, bool beside_game) {
    Clock::time_point t;
    {
        gov::Slot slot(beside_game);
        std::this_thread::sleep_for(std::chrono::milliseconds(work_ms));
        t = Clock::now();
    }
    return ms_since(t);
}

int main() {
    gov::set_mode(gov::kFast);  // rests 0 / 0 / 10 / 100 / 1000 ms
    gov::set_cpu_temp(50.f);
    check(gov::look() == 0, "cool is level 0");
    check(rest_after(60, true) < 60, "a cool phone: no rest, whatever the work");

    gov::set_cpu_temp(97.f);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));  // the temperature is looked at every 250 ms
    check(gov::look() == 3, "97 C is level 3 of the fast mode");
    double r = rest_after(150, false);
    check(r >= 95 && r < 400, "level 3, a start's job: the fixed rest");
    r = rest_after(150, true);
    check(r >= 580, "level 3, beside the game: four times the work");
    r = rest_after(2, true);
    check(r < 60, "less than 10 ms of work: no rest");

    // At level 3 there is one slot. It comes back after the fixed rest, not after the long one.
    std::atomic<bool> working{false};
    std::thread game([&] {
        gov::Slot slot(true);
        working = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(400));  // then 1600 ms of rest
    });
    while (!working) std::this_thread::yield();
    const auto t = Clock::now();
    {
        gov::Slot other;
        r = ms_since(t);
    }
    check(r >= 400 && r < 1300, "another job gets the slot before the long rest is over");
    game.join();

    // A phone that cools down ends the rest.
    std::thread cool([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(700));
        gov::set_cpu_temp(50.f);
    });
    r = rest_after(500, true);  // 2000 ms at level 3
    check(r < 1500, "the rest ends when the phone has cooled down");
    cool.join();
    std::puts("all passed");
}
