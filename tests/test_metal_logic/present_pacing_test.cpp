// The pacing of the runtime's own frame generation (metal_runtime_present_pacing.hpp) against a model of what it runs
// between: a game thread (frame rate limit, one swapchain image per frame from its start, CPU work, an image for the
// generated frame, at most one frame ahead of the GPU), a GPU that draws the frames one after the other, the present thread,
// and a FIFO display that takes one picture a refresh and gives its image back a refresh after the next one is shown.
// The numbers of the cases are those of real logs (2026-12-16: RE Village 144911, Control 145528).
#include "graphics/metal/metal_runtime_present_pacing.hpp"

#include <cstdio>
#include <deque>
#include <random>
#include <utility>
#include <vector>

using namespace machlator::gfx::metal;

namespace {

constexpr int64_t kMs = 1'000'000, kTick = kMs / 10;

struct Load {
    double limit_ms = 0, cpu_ms = 12, gpu_ms = 20;  // gpu_ms: with the generator's passes
};
struct Case {
    const char* name;
    Load from, then;        // `then` from switch_s on
    double switch_s = 0;    // 0 = one load for the whole run
    double vsync_ms = 8.279;
    double jitter_ms = 1.5;
    double stop_ms = 0;     // one long stop (the generator's shaders being made)
};
struct Result {              // of the last five seconds
    double fps = 0, shown = 0, latency_ms = 0, even = 0;  // even: the share of pictures on screen for the usual time
    int left_out = 0;
};
struct Item {
    int frame;
    bool first, held;
    int64_t step, commit;
};

Result run(const Case& c, int images, double secs) {
    std::mt19937 rng(7);
    std::normal_distribution<double> noise(0, 1);
    const int64_t vsync = static_cast<int64_t>(c.vsync_ms * kMs), end = static_cast<int64_t>(secs * 1000) * kMs;
    PairStep step;
    HeldStart start;
    // display
    std::deque<int64_t> fifo, coming_back;
    bool on_screen = false;
    int64_t last_shown = 0;
    std::vector<int> refreshes;
    int free_images = images;
    // GPU
    std::vector<char> done(1, 1), out(1, 1);
    std::deque<std::pair<int, int64_t>> gpu;
    int drawing = 0;
    int64_t gpu_end = 0;
    // game
    enum { kLimit, kImage, kCpu, kSecondImage, kGpuWait, kPacerWait } game = kLimit;
    int64_t until = 0, grid = 0, t0 = 0, blocked = 0;
    int frame = 0, games = 0, left = 0;
    bool stopped = false;
    // present thread
    enum { kIdle, kWaitGpu, kWaitSlot, kCall } pacer = kIdle;
    std::deque<Item> queue;
    Item cur{};
    int64_t slot = 0, last_present = 0, last_wait = 0;
    double latency = 0;
    int presents = 0;
    const auto finished = [&](int f) { return done[static_cast<size_t>(f)] != 0; };

    for (int64_t t = kTick; t < end; t += kTick) {
        const Load& l = c.switch_s > 0 && t > static_cast<int64_t>(c.switch_s * 1000) * kMs ? c.then : c.from;
        const bool count = t > end - 5000 * kMs;
        if (t % vsync < kTick && !fifo.empty() && fifo.front() + 8 * kMs <= t) {
            fifo.pop_front();
            if (on_screen) coming_back.push_back(t + vsync);
            on_screen = true;
            if (count && last_shown) refreshes.push_back(static_cast<int>((t - last_shown + vsync / 2) / vsync));
            last_shown = t;
        }
        while (!coming_back.empty() && coming_back.front() <= t) coming_back.pop_front(), ++free_images;
        if (drawing && t >= gpu_end) done[static_cast<size_t>(std::exchange(drawing, 0))] = 1;
        if (!drawing && !gpu.empty()) {
            drawing = gpu.front().first;
            gpu_end = t + gpu.front().second;
            gpu.pop_front();
        }
        switch (game) {
            case kLimit: {
                const int64_t limit = static_cast<int64_t>(l.limit_ms * kMs);
                if (!limit || !grid || t - grid > 4 * limit) grid = t;
                else grid = std::max(grid + limit, t - limit);
                until = std::max(t, grid);
                game = kImage;
                t0 = 0;
                break;
            }
            case kImage:
                if (t < until) break;
                if (!t0) t0 = t;
                if (free_images == 0) break;
                --free_images;
                blocked += t - t0;
                until = t + static_cast<int64_t>(std::max(1.0, l.cpu_ms + noise(rng) * 0.8) * kMs);
                if (c.stop_ms > 0 && !stopped && t > 500 * kMs) {
                    stopped = true;
                    until += static_cast<int64_t>(c.stop_ms * kMs);
                }
                game = kCpu;
                break;
            case kCpu:
                if (t < until) break;
                t0 = t;
                game = kSecondImage;
                [[fallthrough]];
            case kSecondImage: {
                const bool got = free_images > 0;
                if (!got && t - t0 < static_cast<int64_t>(9.3 * kMs)) break;
                if (got) --free_images;
                else if (count) ++left;
                blocked += t - t0;
                ++frame;
                if (count) ++games;
                done.push_back(0);
                out.push_back(0);
                gpu.emplace_back(frame, static_cast<int64_t>(std::max(2.0, l.gpu_ms + noise(rng) * c.jitter_ms) * kMs));
                const int64_t need = static_cast<int64_t>(std::max({l.limit_ms, l.cpu_ms, l.gpu_ms}) * kMs);
                const int64_t s = step.game_frame(t, 2, vsync, blocked, need);
                if (got) queue.push_back({frame, true, step.held(), s, t});
                queue.push_back({frame, !got, step.held(), s, t});
                blocked = 0;
                t0 = 0;
                game = kGpuWait;
                break;
            }
            case kGpuWait:
                if (!finished(frame - 1)) break;
                if (!t0) t0 = t;
                if (!out[static_cast<size_t>(frame - 1)]) break;
                until = t + start.delay(step.held(), last_wait, cur.step, vsync);
                game = kPacerWait;
                break;
            case kPacerWait:
                if (t < until) break;
                blocked += t - t0;
                game = kLimit;
                break;
        }
        if (pacer == kIdle && !queue.empty()) {
            cur = queue.front();
            queue.pop_front();
            pacer = kWaitGpu;
        }
        if (pacer == kWaitGpu && finished(cur.frame)) {
            if (cur.first) last_wait = last_present ? std::max<int64_t>(0, last_present + cur.step - t) : 0;
            slot = pair_slot(t, last_present, cur.step, cur.first, cur.held, vsync / 2);
            pacer = kWaitSlot;
        }
        if (pacer == kWaitSlot && t >= slot) {
            fifo.push_back(t);
            out[static_cast<size_t>(cur.frame)] = 1;
            last_present = t;
            if (count) latency += static_cast<double>(t - cur.commit) / kMs, ++presents;
            slot = t + kMs;
            pacer = kCall;
        } else if (pacer == kCall && t >= slot) {
            pacer = kIdle;
        }
    }
    Result r;
    r.fps = games / 5.0;
    r.shown = static_cast<double>(refreshes.size()) / 5.0;
    r.latency_ms = latency / std::max(1, presents);
    r.left_out = left;
    int most = 0;
    for (int n = 1; n <= 8; ++n) most = std::max(most, static_cast<int>(std::count(refreshes.begin(), refreshes.end(), n)));
    r.even = static_cast<double>(most) / static_cast<double>(std::max<size_t>(1, refreshes.size()));
    return r;
}

int g_failed = 0;
void check(bool ok, const char* what, const Case& c, const Result& r) {
    std::printf("%s %s: %s (game %.1f fps, shown %.1f a second, %.0f %% evenly, %.1f ms from commit to present, %d left out)\n",
                ok ? "ok  " : "FAIL", c.name, what, r.fps, r.shown, r.even * 100, r.latency_ms, r.left_out);
    if (!ok) ++g_failed;
}

}  // namespace

int main() {
    constexpr int kImages = 7;
    {
        const Case c{"limit 30 on a 120 Hz panel", {33.333, 10, 22}, {}};
        const Result r = run(c, kImages, 20);
        check(r.shown > 59 && r.even > 0.95 && r.left_out == 0, "every picture two refreshes", c, r);
        check(r.latency_ms < 36, "no queue builds up (0.4.19: 54 ms)", c, r);
    }
    {
        const Case c{"a 30 fps hold is lifted, the game has 45", {33.333, 12, 22}, {0, 12, 22}, 10};
        const Result r = run(c, kImages, 25);
        check(r.fps > 43 && r.shown > 86, "the step comes down with it (0.4.19 stayed at 30)", c, r);
    }
    {
        const Case c{"a heavy scene of 33 ms, then 18 ms", {0, 10, 33}, {0, 10, 18}, 10};
        const Result r = run(c, kImages, 25);
        check(r.fps > 50 && r.left_out == 0, "both frames of every pair are shown (0.4.19: 60 a second, 20 left out)", c, r);
    }
    {
        const Case c{"28 ms of GPU work, no limit", {0, 12, 28}, {}};
        const Result r = run(c, kImages, 20);
        check(r.fps > 29.5 && r.even > 0.95, "held to 60 even pictures", c, r);
        check(r.latency_ms < 46, "a held game starts later, its frames do not lie waiting", c, r);
    }
    {
        const Case c{"21 ms of GPU work, no limit", {0, 12, 21}, {}};
        const Result r = run(c, kImages, 20);
        check(r.fps > 46 && r.shown > 92 && r.left_out == 0, "not held back", c, r);
    }
    {
        const Case c{"a hot phone, 35 ms with much jitter", {25, 14, 35}, {}, 0, 8.279, 5};
        const Result r = run(c, kImages, 20);
        check(r.left_out == 0 && r.even > 0.8, "no generated frame left out", c, r);
    }
    {
        const Case c{"limit 40, the generator stops the game for 437 ms", {25, 12, 24}, {}, 0, 8.279, 2, 437};
        const Result r = run(c, kImages, 12);
        check(r.fps > 39.5 && r.left_out == 0, "the stop sets no step", c, r);
    }
    {
        const Case c{"limit 30 on a 60 Hz panel", {33.333, 10, 22}, {}, 0, 16.6};
        const Result r = run(c, kImages, 20);
        check(r.shown > 59 && r.even > 0.95 && r.left_out == 0, "every picture one refresh", c, r);
    }
    {
        // Frames without a generated one do not stretch the period: it is measured on every game frame.
        PairStep s;
        int64_t step = 0;
        for (int i = 1; i <= 50; ++i) step = s.game_frame(i * 25 * kMs, i % 2 ? 2 : 1, 8'279'000, 0, 0);
        const bool ok = s.period_ns() == 25 * kMs && step > 0;
        std::printf("%s the period of 25 ms frames is %.1f ms\n", ok ? "ok  " : "FAIL", static_cast<double>(s.period_ns()) / 1e6);
        if (!ok) ++g_failed;
        s.game_frame(51 * 25 * kMs + 400 * kMs, 2, 8'279'000, 0, 0);
        const bool gap = s.period_ns() == 0;
        std::printf("%s after a gap it is measured again\n", gap ? "ok  " : "FAIL");
        if (!gap) ++g_failed;
    }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}