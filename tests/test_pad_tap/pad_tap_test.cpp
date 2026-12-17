// Short presses of the virtual gamepad (runtime/frameworks/pad_tap_logic.hpp). No device, no runtime:
//   zig c++ -std=c++20 -O1 -o pad_tap_test tests/test_pad_tap/pad_tap_test.cpp && ./pad_tap_test
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "../../runtime/frameworks/pad_tap_logic.hpp"

using namespace machlator::frameworks;

namespace {
int g_checks = 0;
void check(bool ok, const char* what) {
    ++g_checks;
    if (ok) return;
    std::printf("FAILED: %s\n", what);
    std::exit(1);
}
constexpr int64_t ms = 1'000'000;

struct Edge { int64_t at; uint32_t buttons; };

// Runs the input through the pump as the main run loop does: at every input, and at every time it was told is due.
// Returns what the game is shown, change by change.
std::vector<Edge> run(const std::vector<Edge>& in, int64_t pump_late = 0) {
    PadButtonTaps t;
    std::vector<Edge> out;
    uint32_t last = 0;
    int64_t due = 0;
    auto pump = [&](int64_t now) {
        due = 0;
        const uint32_t b = t.shown(now, due);
        if (b != last) out.push_back({now, b});
        last = b;
    };
    size_t i = 0;
    for (int guard = 0; guard < 10000 && (i < in.size() || due != 0); ++guard) {
        if (i < in.size() && (due == 0 || in[i].at <= due)) {
            t.feed(in[i].buttons);
            const int64_t now = in[i].at + pump_late;
            ++i;
            while (i < in.size() && in[i].at <= now) t.feed(in[i++].buttons);  // came before the pump got there
            pump(now);
        } else {
            pump(due);
        }
    }
    check(due == 0, "nothing is left waiting");
    return out;
}

// What a game sees that looks at `fps` from `phase` on: the number of presses of bit 0.
int presses_seen(const std::vector<Edge>& shown, double fps, int64_t phase) {
    int n = 0;
    bool was = false;
    for (int f = 0; f < 400; ++f) {
        const int64_t at = phase + static_cast<int64_t>(f * 1e9 / fps);
        bool now = false;
        for (const Edge& e : shown) if (e.at <= at) now = (e.buttons & 1u) != 0;
        if (now && !was) ++n;
        was = now;
    }
    return n;
}
}  // namespace

int main() {
    // An ordinary press is shown as it came.
    auto o = run({{1000 * ms, 1}, {1130 * ms, 0}});
    check(o.size() == 2 && o[0].at == 1000 * ms && o[1].at == 1130 * ms, "a long press keeps its times");

    // A short one: the press at once, the release after the minimum.
    o = run({{1000 * ms, 1}, {1008 * ms, 0}});
    check(o.size() == 2 && o[0].at == 1000 * ms && o[0].buttons == 1, "a short press is shown at once");
    check(o[1].at == 1000 * ms + kPadMinShownNs && o[1].buttons == 0, "and held for the minimum");

    // Both between two turns of a slow run loop.
    o = run({{1000 * ms, 1}, {1008 * ms, 0}}, 30 * ms);
    check(o.size() == 2 && o[0].buttons == 1 && o[1].at - o[0].at == kPadMinShownNs, "press and release before the turn");

    // Any tap is seen once at 30 and at 60 fps, whatever the frames' phase.
    for (int len : {1, 8, 16, 33, 50, 90}) {
        for (int64_t phase = 0; phase < 34 * ms; phase += ms) {
            const auto s = run({{1000 * ms, 1}, {(1000 + len) * ms, 0}});
            check(presses_seen(s, 30.0, phase) == 1, "one press at 30 fps");
            check(presses_seen(s, 60.0, phase) == 1, "one press at 60 fps");
        }
    }
    // Ten quick presses a second: none lost, none joined to the next.
    for (int on : {10, 30, 50, 70}) {
        std::vector<Edge> in;
        for (int k = 0; k < 10; ++k) {
            in.push_back({(1000 + k * 100) * ms, 1});
            in.push_back({(1000 + k * 100 + on) * ms, 0});
        }
        const auto s = run(in);
        for (int64_t phase = 0; phase < 34 * ms; phase += ms) {
            check(presses_seen(s, 30.0, phase) == 10 || on > 66, "ten presses at 30 fps");
        }
        check(s.size() == 20, "ten presses shown");
    }
    // Faster than can be shown: whole presses go, the button ends up.
    std::vector<Edge> in;
    for (int k = 0; k < 50; ++k) {
        in.push_back({(1000 + k * 4) * ms, 1});
        in.push_back({(1002 + k * 4) * ms, 0});
    }
    o = run(in);
    check(!o.empty() && o.back().buttons == 0, "the button ends up");
    check(o.back().at < (1200 + 260) * ms, "and not long after the last press");

    // Buttons do not wait for one another.
    o = run({{1000 * ms, 1}, {1010 * ms, 3}, {1015 * ms, 2}, {1200 * ms, 0}});
    check(o.size() == 4 && o[1].at == 1010 * ms && o[1].buttons == 3, "another button is shown at once");
    check(o[2].at == 1050 * ms && o[2].buttons == 2 && o[3].at == 1200 * ms, "each has its own minimum");

    // Triggers: a pull between two turns is shown at its peak, an ordinary one as it is.
    PadTriggerTap tr;
    int64_t due = 0;
    tr.feed(0.9f);
    tr.feed(0.0f);
    check(tr.shown(0.0f, 1000 * ms, due) == 0.9f && due == 1000 * ms + kPadMinShownNs, "a short pull is held");
    due = 0;
    check(tr.shown(0.0f, 1020 * ms, due) == 0.9f && due == 1050 * ms, "until its time");
    due = 0;
    check(tr.shown(0.0f, 1050 * ms, due) == 0.0f && due == 0, "and let go");
    tr.feed(0.7f);
    check(tr.shown(0.7f, 2000 * ms, due) == 0.7f && due == 0, "a pull that lasts");
    tr.feed(0.0f);
    check(tr.shown(0.0f, 2100 * ms, due) == 0.0f && due == 0, "ends when it ends");

    std::printf("pad_tap_test: %d checks passed\n", g_checks);
    return 0;
}
