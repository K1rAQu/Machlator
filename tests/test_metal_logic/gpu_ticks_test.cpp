// The GPU's timestamps in the runtime's clock (metal_runtime_gpu_ticks.hpp), on a PC. Built and run by
// run_metal_logic_test.py.
#include <cstdio>
#include <cstdlib>

#include "../../runtime/graphics/metal/metal_runtime_gpu_ticks.hpp"

using machlator::gfx::metal::GpuTicks;

static int g_failed = 0;
static void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    g_failed += !ok;
}
static bool near(uint64_t a, int64_t b, int64_t by) { return std::llabs(static_cast<int64_t>(a) - b) <= by; }

int main() {
    constexpr double kTick = 1e9 / 19.2e6;  // an Adreno's
    check(!GpuTicks(kTick, 0).valid() && !GpuTicks(0.0, 64).valid() && GpuTicks(kTick, 48).valid(), "a queue without timestamps");

    // The GPU's clock began 1000 s before the CPU's; the CPU hears of the end of the work 300, 40 and 900 us late.
    GpuTicks g(kTick, 48);
    const auto ticks = [](int64_t cpu_ns) { return static_cast<uint64_t>(static_cast<double>(cpu_ns + 1000000000000) / kTick); };
    g.note(ticks(5'000'000'000), 5'000'300'000);
    check(near(g.at(ticks(5'000'000'000)), 5'000'300'000, 200), "the first pair, as late as the CPU heard of it");
    g.note(ticks(5'016'000'000), 5'016'040'000);
    check(near(g.at(ticks(5'000'000'000)), 5'000'040'000, 200), "the closest pair counts");
    g.note(ticks(5'033'000'000), 5'033'900'000);
    check(near(g.at(ticks(5'033'000'000)), 5'033'040'000, 2000), "a late one does not");
    const uint64_t a = g.at(ticks(5'033'000'000)), b = g.at(ticks(5'034'500'000));
    check(near(b - a, 1'500'000, 200), "the time between two stays exact");

    // The CPU's clock runs 20 millionths faster: after an hour that is 72 ms.
    GpuTicks d(kTick, 48);
    bool ok = true;
    for (int64_t s = 0; s < 3600; ++s) {
        const int64_t cpu = s * 1'000'000'000, gpu = cpu - cpu / 50000;
        d.note(ticks(gpu), cpu + 50'000 + (s % 7) * 100'000);
        ok &= near(d.at(ticks(gpu)), cpu, 700'000);
    }
    check(ok, "two clocks that drift apart");

    // Only the low 32 bits count: what stands above them is not part of the time.
    GpuTicks n(1.0, 32);
    n.note(0xABCD00001000ull, 10'000);
    check(n.at(0x1234000011F4ull) == 10'500, "bits that do not count");
    if (g_failed) std::printf("%d failed\n", g_failed);
    else std::printf("all passed\n");
    return g_failed != 0;
}
