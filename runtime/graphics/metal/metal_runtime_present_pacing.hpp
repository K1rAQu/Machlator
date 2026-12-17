// When the frames of the runtime's own frame generation (FSR 3.1 / LSFG at present) go to the display: how far apart the
// presents of one game frame lie, and when each of them may go out. No Vulkan and no clock here, so tests/test_metal_logic
// runs it on a PC against a model of game, GPU and display; metal_runtime_submit_commit.inl uses it.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace machlator::gfx::metal {

// The step between the presents of a game frame, from the game's own pace. Presenting thread only.
//
// The step is a whole number of display refreshes: k of them, where a game frame of `parts` presents takes about k * parts
// or more; the rest of the period falls before the next game frame's first present, which goes out when it is ready (why:
// game_fg::present_step_ns). Every present is on screen equally long only when nothing is left over, so a game a little
// faster than that (kHold refreshes a frame) is held to it: 60 even frames a second look better than 72 uneven ones.
//
// Two things kept the step too long until 0.4.19 (Control, log 145528, 2026-12-16: limit 40 fps, 28 presents a second
// instead of 80, "game frame 85.6 ms, step 41.7 ms"):
//   * the period was measured between game frames that had a generated frame. One left out (no swapchain image in time)
//     made the period twice as long, the step longer, the images scarcer and more frames left out. Every game frame counts
//     here (game_frame), with or without a generated one;
//   * a step that is too long holds the game back itself, and the period measured is then the pacer's own, so it never came
//     down again. While the game waits for the pacer or for swapchain images, the step follows what its frame needs.
class PairStep {
public:
    // A game frame was committed at `now` (ns) and is shown as `parts` frames on a display that refreshes every `vsync` ns;
    // since the last one the game waited `blocked` ns for the pacer and for swapchain images. `need`: what a frame of the
    // game takes without them, the longest of its GPU work, its CPU work and a frame rate limit (the wait runs beside the
    // GPU's work, so the period less the wait is too short for it). Returns the step, 0 while nothing is known.
    int64_t game_frame(int64_t now, uint32_t parts, int64_t vsync, int64_t blocked, int64_t need) {
        const int64_t dt = last_ ? now - last_ : 0;
        last_ = now;
        if (dt <= 0 || dt > kGapNs) {  // the first frame, or a gap (loading, pause): measure again
            seen_ = 0;
            k_ = 0;
            period_ = free_ = 0.0;
        } else if (dt >= kSameFrameNs) {
            // The median of the last few: one long frame (a chain being built, a shader) does not set the step.
            const size_t i = seen_++ % kMedian;
            all_[i] = static_cast<double>(dt);
            own_[i] = static_cast<double>(blocked > kNoWaitNs ? std::clamp(need, std::max<int64_t>(0, dt - blocked), dt) : dt);
            const size_t n = std::min<size_t>(seen_, kMedian);
            const double all = median(all_, n), own = median(own_, n);
            const bool settled = seen_ > kMedian;
            period_ = settled ? period_ + (all - period_) * 0.15 : all;
            free_ = settled ? free_ + (own - free_) * 0.15 : own;
        }
        if (period_ <= 0.0) return 0;
        parts = std::max(1u, parts);
        if (vsync < kVsyncMinNs || vsync > kVsyncMaxNs) return static_cast<int64_t>(period_ / parts);
        const double x = free_ / static_cast<double>(vsync), p = static_cast<double>(parts);
        if (vsync_far(vsync)) k_ = 0;
        if (k_ <= 0 || x >= p * (k_ + 1) - kHold || x < p * k_ - kHold - 0.5) {
            k_ = std::max(1, static_cast<int>((x + kHold) / p));
        }
        vsync_ = vsync;
        held_ = x < p * k_ - 0.15;
        return k_ * vsync;
    }
    // The presents of a game frame take longer than the game would: it waits for them (pair_slot).
    bool held() const { return held_; }
    // Between two commits of game frames, as they come (with the waiting for images in it); 0 = not measured yet.
    int64_t period_ns() const { return static_cast<int64_t>(period_); }
    // What a game frame needs, as far as it is known: the period without the waits. The step follows this one.
    int64_t need_ns() const { return static_cast<int64_t>(free_); }

private:
    static constexpr int64_t kGapNs = 250'000'000, kSameFrameNs = 2'000'000, kNoWaitNs = 500'000;
    static constexpr int64_t kVsyncMinNs = 2'000'000, kVsyncMaxNs = 42'000'000;
    static constexpr size_t kMedian = 5;
    static constexpr double kHold = 0.7;  // refreshes a game frame may be drawn out by, for an even picture

    static double median(std::array<double, kMedian> v, size_t n) {  // a copy: sorted here
        std::sort(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(n));
        return v[(n - 1) / 2];
    }
    // The panel's refresh is an estimate that moves by some ns; another display mode is not.
    bool vsync_far(int64_t v) const { return std::llabs(v - vsync_) * 50 > v; }

    int64_t last_ = 0, vsync_ = 0;
    size_t seen_ = 0;
    std::array<double, kMedian> all_{}, own_{};
    double period_ = 0.0, free_ = 0.0;
    int k_ = 0;
    bool held_ = false;
};

// When a present whose frame was finished at `ready` goes out, the previous one having gone out at `last` (0 = none).
// `first`: the first present of its game frame. One that has to wait for its slot though it is ready shows that the frames
// queue up behind the display's beat, and every later frame is shown that much later: with a game held to exactly two
// steps a frame nothing ever took this queue down (RE Village at 30 fps, log 144911: commit to screen 56 ms instead of
// about 35). Its slot is moved forward a little each time until only `keep` of the wait is left, which still evens out
// frames that finish early or late. `held` (PairStep::held): the wait is what holds the game to the display's beat.
inline int64_t pair_slot(int64_t ready, int64_t last, int64_t step, bool first, bool held, int64_t keep) {
    if (last == 0 || step <= 0) return ready;
    const int64_t slot = last + step;
    const int64_t wait = slot - ready;
    if (wait <= 0) return ready;
    if (!first || held || wait <= keep) return slot;
    return slot - std::min(wait - keep, step / 8);
}

// A held game starts its next frame later by the time its finished frames would otherwise lie waiting for their slots: the
// picture is as even, and what the player does reaches the screen a frame sooner. The delay is learned from the waits.
class HeldStart {
public:
    // `wait`: how long the last game frame's first present waited for its slot. Returns how long to sleep now.
    int64_t delay(bool held, int64_t wait, int64_t step, int64_t keep) {
        if (!held) return delay_ = 0;
        delay_ = std::clamp<int64_t>(delay_ + (wait - keep) / 4, 0, 2 * step);
        return delay_;
    }

private:
    int64_t delay_ = 0;
};

}  // namespace machlator::gfx::metal
