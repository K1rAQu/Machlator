#pragma once

// The decisions of thread_placement.cpp, free of Android and of system calls: which cores the game's frame threads and
// its background work get, which thread is which, and when the frame threads' clock is raised.
// tests/test_darwin/thread_placement_test.cpp runs all of it on the PC.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace machlator::darwin::placement {

using CoreMask = uint64_t;  // bit i = core i

inline int core_count(CoreMask m) { return __builtin_popcountll(m); }

// Cores of one speed (the maximum clock, or cpu_capacity where the clock files are closed).
struct CoreClass {
    uint64_t speed = 0;
    CoreMask cores = 0;
    uint64_t capacity = 0;  // what one of them gets done (cpu_capacity, 1024 = the fastest), 0 = not known
    bool big = false;       // Cortex-X (is_big_core)
};

// ---- Priorities a game sets ----------------------------------------------------------------------------------------
// Linux's nice value for a thread whose attributes carry a Darwin policy (1 other, 2 round robin, 4 first in first out) and
// priority (15..47 for a program, 31 the default). An app gets no realtime threads here: the nearest thing is a nice value
// above the frame threads' (-4), so that a game's sound threads are not left waiting behind its workers. 0 = nothing to do:
// a lowered priority is not applied, the game's frame may wait for such a thread.
constexpr int kDarwinPolicyOther = 1, kDarwinPolicyRoundRobin = 2, kDarwinPolicyFifo = 4, kDarwinDefaultPriority = 31;
constexpr int sched_to_nice(int policy, int priority) {
    const bool realtime = policy == kDarwinPolicyRoundRobin || policy == kDarwinPolicyFifo;
    if (realtime) return priority > kDarwinDefaultPriority ? -8 : -4;
    return priority > kDarwinDefaultPriority ? -4 : 0;
}

// ---- Which cores -----------------------------------------------------------------------------------------------------
// 0 = leave the thread on every core the process may use.
struct Masks {
    CoreMask frame = 0;       // the frame threads: the fastest classes
    CoreMask helper = 0;      // the app's own threads (touch, overlay): the other cores, when some of them are not slow
    CoreMask background = 0;  // background work: the other cores
    bool operator==(const Masks&) const = default;
};

// `classes`: slowest first. `frame_threads`: how many threads share the frame cores.
// 8s Gen 4 (0-1 2.02, 5-6 2.80, 2-4 3.01, 7 3.21 GHz): frame 2-4 + 7, the rest 0-1 + 5-6.
inline Masks pick_masks(const std::vector<CoreClass>& classes, CoreMask allowed, int frame_threads) {
    Masks out;
    if (core_count(allowed) < 4) return out;  // the player gave the game few cores: nothing to share out
    std::vector<CoreMask> have;
    for (const CoreClass& c : classes) {
        if (c.cores & allowed) have.push_back(c.cores & allowed);
    }
    if (have.size() < 2) return out;  // all cores alike
    // Two cores at least: the main thread and the render thread work at the same time.
    const int need = std::max(2, frame_threads);
    CoreMask fast = 0;
    for (size_t i = have.size(); i > 0 && core_count(fast) < need;) fast |= have[--i];
    CoreMask rest = allowed & ~fast;
    if (core_count(rest) < 2) {
        // The frame threads need (nearly) every core: they stay free, background work only leaves the fastest class.
        fast = 0;
        rest = allowed & ~have.back();
        if (core_count(rest) < 2) return out;
    }
    out.frame = fast;
    out.background = rest;
    // A phone whose other cores are only the slowest class (a 1 + 4 + 3 design with three small cores): the app's
    // touch handling and overlay stay free there.
    if (core_count(rest & ~have.front()) >= 2) out.helper = rest;
    return out;
}

// ---- The fastest core for the thread a frame waits for ---------------------------------------------------------------
// Phones lower the clock of one class of cores and leave the others alone: the 8s Gen 4 of an Oppo K13 Turbo Pro held
// 2-4 at 2.21 of 3.01 GHz for nearly a whole run with core 7 still allowed its 3.21. Raising the frame threads' clock did
// nothing there (Graveyard Keeper, log of 2026-12-29: three trials, no gain): the scheduler kept the main thread on 2-4 for
// 80 % of the time, at their limit, and core 7 idled at 1.1-1.7 GHz. So while the clock is raised, and only then, the
// busiest frame thread gets the fastest class for itself. The trial decides about both together.
constexpr double kHeldDown = 0.85;   // of its own clock: a class below that is held down
constexpr double kLeadWorth = 1.30;  // of what one core of the next class gets done now

// `now`: the clock each class is allowed at the moment, kHz, in the order of `classes`, 0 = not known. `frame`: the frame
// threads' cores. The cores for the busiest one of `frame_threads`; 0 = it stays with the others.
inline CoreMask lead_cores(const std::vector<CoreClass>& classes, const std::vector<uint64_t>& now, CoreMask frame,
                           int frame_threads) {
    if (now.size() != classes.size()) return 0;
    auto below = [&](size_t end) {  // the fastest class before `end` with frame cores, as its index + 1
        while (end > 0 && !(classes[end - 1].cores & frame)) --end;
        return end;
    };
    const size_t top = below(classes.size());
    const size_t next = top ? below(top - 1) : 0;
    if (!next) return 0;  // one class only
    const CoreClass &a = classes[top - 1], &b = classes[next - 1];
    const uint64_t a_now = now[top - 1], b_now = now[next - 1];
    if (!a_now || !b_now || !a.speed || !b.speed) return 0;
    if (core_count(frame & ~a.cores) < std::max(1, frame_threads - 1)) return 0;  // the others need these cores as well
    if (static_cast<double>(b_now) >= static_cast<double>(b.speed) * kHeldDown) return 0;
    auto power = [](const CoreClass& c, uint64_t khz) {
        return (c.capacity ? static_cast<double>(c.capacity) : static_cast<double>(c.speed)) * static_cast<double>(khz) /
               static_cast<double>(c.speed);
    };
    return power(a, a_now) >= power(b, b_now) * kLeadWorth ? a.cores & frame : 0;
}

// A loading game that does everything on its main thread: 7 Days to Die reads its interface for 40 s with that thread at 97 %
// of a core and nothing else to do, on cores held at 2.2 GHz, while core 7 idled (log of 2026-12-30). There the main thread
// gets the fastest core as well (lead_cores says whether that is worth it). `share`: of one core, in the last second.
struct SoloJudge {
    static constexpr double kEnter = 0.85, kStay = 0.60;
    static constexpr int kEnterTicks = 2, kLeaveTicks = 3;
    bool solo = false;
    int odd = 0;

    bool tick(double share) {
        odd = (solo ? share < kStay : share >= kEnter) ? odd + 1 : 0;
        if (odd >= (solo ? kLeaveTicks : kEnterTicks)) {
            solo = !solo;
            odd = 0;
        }
        return solo;
    }
};

// Where the threads go that are left to the system: not onto the core the frame waits for. Two threads that hand work to
// each other shared core 7 there, and the bound one stood 180 - 290 ms of every second in the queue of its only core.
inline CoreMask free_cores(CoreMask allowed, CoreMask lead) {
    const CoreMask rest = allowed & ~lead;
    return lead && core_count(rest) >= 4 ? rest : allowed;
}

// ---- A core of its own for the thread a translated game waits for ----------------------------------------------------
// Code translated from x86-64 is long and jumps about: it needs the wide front end and the caches of a Cortex-X. On the 8s
// Gen 4 the render thread of Deus Ex: Mankind Divided took 25 us of CPU for a draw on the Cortex-A720 at 2.67 GHz and 10 - 12
// on the Cortex-X4 at 2.87 (logs of 2026-12-31; over 50 windows of 10 s an A720 did 0.41 - 0.48 of the X4's work per cycle).
// The kernel's cpu_capacity says 0.89, so its scheduler sees no loss in leaving such a thread on the middle cores, and it
// spent 30 - 80 % of its time there; worse on a warm phone, which holds those cores down to 1.6 GHz and lets the fastest one
// run on (Sleeping Dogs, the same day). So the busiest thread of a translated game gets the fastest core for itself, when
// there is one such core and the frames are late. A trial: given back when the frames got longer.
constexpr double kBigWorth = 1.8;                         // a Cortex-X against another core, beyond what cpu_capacity says
constexpr double kOwnWorth = 1.15, kOwnStayWorth = 1.0;   // of what a core of any other class gets done now
constexpr double kOwnShare = 0.55, kOwnStayShare = 0.25;  // of a core, for the thread; on the faster core it needs less
constexpr double kOwnChange = 2.0;                        // another thread is that much busier: it is the one now

// MIDR's implementer << 16 | part number of every core, by core number, from /proc/cpuinfo. 0 = not said.
inline std::vector<uint32_t> core_parts(std::string_view cpuinfo) {
    std::vector<uint32_t> out;
    size_t core = 64;
    for (size_t at = 0; at < cpuinfo.size();) {
        const size_t end = std::min(cpuinfo.find('\n', at), cpuinfo.size());
        const std::string_view line = cpuinfo.substr(at, end - at);
        at = end + 1;
        const size_t colon = line.find(':');
        if (colon == std::string_view::npos) continue;
        uint32_t v = 0;
        size_t i = line.find_first_not_of(" \t", colon + 1);
        const bool hex = i != std::string_view::npos && line.substr(i, 2) == "0x";
        for (i = hex ? i + 2 : i; i < line.size(); ++i) {
            const char c = line[i];
            const int d = c >= '0' && c <= '9' ? c - '0' : hex && c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (d < 0) break;
            v = v * (hex ? 16u : 10u) + static_cast<uint32_t>(d);
        }
        if (line.rfind("processor", 0) == 0) {
            core = v;
            if (core < 64 && out.size() <= core) out.resize(core + 1, 0);
        } else if (core < out.size() && line.rfind("CPU implementer", 0) == 0) {
            out[core] = (out[core] & 0xFFFFu) | v << 16;
        } else if (core < out.size() && line.rfind("CPU part", 0) == 0) {
            out[core] = (out[core] & 0xFFFF0000u) | (v & 0xFFFFu);
        }
    }
    return out;
}

// The same, of this phone.
inline std::vector<uint32_t> core_parts() {
    std::string text;
    if (std::FILE* f = std::fopen("/proc/cpuinfo", "re")) {
        char b[1024];
        while (const size_t n = std::fread(b, 1, sizeof(b), f)) text.append(b, n);
        std::fclose(f);
    }
    return core_parts(text);
}

// Arm's erratum 3877900: LDAPUR waits like LDAR on these cores, for every release store before it to reach the cache; LDAPR
// does not. LLVM and FEX keep off LDAPUR there too. Threads change cores, so one such core decides for all. Where the
// kernel names no core: yes, for an addition too many costs far less than that wait.
inline bool slow_ldapur(const std::vector<uint32_t>& parts) {
    bool named = false;
    for (const uint32_t part : parts) {
        named = named || part != 0;
        switch (part) {
            case 0x41'0d4e:  // Cortex-X3
            case 0x41'0d4f:  // Neoverse V2
            case 0x41'0d82:  // X4
            case 0x41'0d83:  // V3AE
            case 0x41'0d84:  // V3
            case 0x41'0d85:  // X925
            case 0x41'0d8c:  // C1-Ultra
            case 0x41'0d90:  // C1-Premium
                return true;
            default: break;
        }
    }
    return !named;
}

inline bool is_big_core(uint32_t part) {
    switch (part) {
        case 0x41'0d44:  // Cortex-X1
        case 0x41'0d4c:  // X1C
        case 0x41'0d48:  // X2
        case 0x41'0d4e:  // X3
        case 0x41'0d82:  // X4
        case 0x41'0d85:  // X925
        case 0x41'0d8c:  // C1-Ultra
            return true;
        default: return false;
    }
}

// The fastest core, when there is one alone and it gets more done now than any other. `now` as in lead_cores. `before`: it is
// in use.
inline CoreMask own_core(const std::vector<CoreClass>& classes, const std::vector<uint64_t>& now, CoreMask allowed, bool before) {
    if (now.size() != classes.size()) return 0;
    size_t top = classes.size();
    while (top > 0 && !(classes[top - 1].cores & allowed)) --top;
    if (top == 0) return 0;
    const CoreClass& a = classes[top - 1];
    const CoreMask core = a.cores & allowed;
    if (core_count(core) != 1 || core_count(allowed & ~core) < 4) return 0;
    auto power = [&](size_t i) {
        const CoreClass& c = classes[i];
        return c.speed ? (c.capacity ? static_cast<double>(c.capacity) : static_cast<double>(c.speed)) *
                             static_cast<double>(now[i]) / static_cast<double>(c.speed)
                       : 0.0;
    };
    const double mine = power(top - 1);
    if (mine <= 0.0) return 0;
    for (size_t i = 0; i + 1 < top; ++i) {
        if (!(classes[i].cores & allowed)) continue;
        const double other = power(i);
        const double worth = a.big && !classes[i].big ? kBigWorth : 1.0;
        if (other <= 0.0 || mine * worth < other * (before ? kOwnStayWorth : kOwnWorth)) return 0;
    }
    return core;
}

struct BusyThread {
    int tid = 0;
    double share = 0.0;  // of a core
};

// Which of them it is; `holder`: the one that has the core, 0 = none. 0 = none is busy enough.
inline int own_core_thread(const std::vector<BusyThread>& threads, int holder) {
    BusyThread best, held;
    for (const BusyThread& t : threads) {
        if (t.share > best.share) best = t;
        if (holder && t.tid == holder) held = t;
    }
    if (held.tid && held.share >= kOwnStayShare && best.share < held.share * kOwnChange) return held.tid;
    return best.share >= kOwnShare ? best.tid : 0;
}

// Once a second: do the frames get shorter with it?
class OwnCoreTrial {
public:
    enum class Event : uint8_t { kNone, kTrial, kKept, kWorse, kOff };
    static constexpr int kLook = 6, kTry = 8;  // seconds that are compared
    static constexpr double kLonger = 1.08;    // views differ: only a clear loss counts
    static constexpr int kFirstWait = 60, kMaxWait = 480;

    bool on() const { return state_ == State::kTry || state_ == State::kOn; }
    double before_ms() const { return before_; }
    double after_ms() const { return after_; }

    void pause() {
        if (state_ != State::kWait) look();
    }

    // `wanted`: there is such a thread and such a core, the frames are late, and the GPU is not the reason.
    Event tick(bool wanted, double period_ms, double target_ms) {
        if (state_ == State::kWait) {
            if (--wait_ <= 0) look();
            return Event::kNone;
        }
        if (!wanted || period_ms <= 0.0) {
            if (!on()) {
                look();
                return Event::kNone;
            }
            if (++odd_ < 4) return Event::kNone;  // a second or two without it say nothing
            look();
            return Event::kOff;
        }
        odd_ = 0;
        if (state_ == State::kOn) return Event::kNone;
        // Another frame limit: what was measured under the old one is no measure any more. (The screen's own tick varies.)
        if (target_ms > target_ * 1.1 || target_ms < target_ * 0.9) {
            target_ = target_ms;
            sum_ = 0.0;
            ticks_ = 0;
        }
        if (state_ == State::kLook) {
            sum_ += period_ms;
            if (++ticks_ < kLook) return Event::kNone;
            before_ = sum_ / ticks_;
            state_ = State::kTry;
            ticks_ = 0;
            sum_ = 0.0;
            return Event::kTrial;
        }
        if (++ticks_ == 1) return Event::kNone;  // the change itself
        sum_ += period_ms;
        if (ticks_ <= kTry) return Event::kNone;
        after_ = sum_ / (ticks_ - 1);
        if (after_ <= before_ * kLonger) {
            state_ = State::kOn;
            next_wait_ = kFirstWait;
            return Event::kKept;
        }
        state_ = State::kWait;
        wait_ = next_wait_;
        next_wait_ = std::min(next_wait_ * 2, kMaxWait);
        return Event::kWorse;
    }

private:
    enum class State : uint8_t { kLook, kTry, kOn, kWait };
    void look() {
        state_ = State::kLook;
        ticks_ = odd_ = 0;
        sum_ = 0.0;
    }
    State state_ = State::kLook;
    int ticks_ = 0, odd_ = 0, wait_ = 0, next_wait_ = kFirstWait;
    double sum_ = 0.0, before_ = 0.0, after_ = 0.0, target_ = 0.0;
};

// ---- Where shaders and pipelines are compiled ------------------------------------------------------------------------
enum class CompileCores : uint8_t {
    kMiddle,  // what the game has asked for, next to its frames: not the slowest class, and not the fastest, which the
              // render thread needs and which costs the most energy (heat) for the same compile
    kFast,    // what a frame stands still for, or the loading game: every class but the slowest
    kBulk,    // many at once before the game starts: every core but a small fastest class, which heats up the most
    kSlow,    // what nobody waits for while the game runs: the slowest class
};

// `classes`: slowest first. 0 = leave the thread on every core the process may use.
// 8s Gen 4 (0-1 2.02, 5-6 2.80, 2-4 3.01, 7 3.21 GHz): 2-6, 2-7, 0-6, 0-1.
inline CoreMask compile_cores(CompileCores which, const std::vector<CoreClass>& classes, CoreMask allowed) {
    if (classes.size() < 2) return 0;  // all cores alike
    const CoreMask slowest = classes.front().cores, fastest = classes.back().cores;
    switch (which) {
        case CompileCores::kMiddle: {
            CoreMask middle = 0;
            for (size_t i = 1; i + 1 < classes.size(); ++i) middle |= classes[i].cores;
            return allowed & middle;
        }
        case CompileCores::kFast: {
            const CoreMask fast = allowed & ~slowest;
            return core_count(fast) >= 4 ? fast : 0;  // two prime cores next to six others: too few for a pool
        }
        case CompileCores::kBulk: {
            int all = 0;
            for (const CoreClass& c : classes) all += core_count(c.cores);
            // Half the phone's cores in the fastest class (4 + 4): without them it would take twice as long.
            return core_count(fastest) * 4 > all ? 0 : allowed & ~fastest;
        }
        case CompileCores::kSlow: return allowed & slowest;
    }
    return 0;
}

// ---- A game that compiles on threads of its own ----------------------------------------------------------------------
// A game that calls Vulkan itself has the driver compile its pipelines on its own threads. Path of Exile (log
// 20261214_201641) keeps two of them at 98 % of a core for minutes: at 2.9 GHz next to the frame threads, also under a
// limit of 30 fps, and the heat took the GPU's clock away.

// Whether a thread is one of them, by the share of each second it spent in the driver's compiler.
struct CompileJudge {
    static constexpr double kEnter = 0.30, kStay = 0.05;
    static constexpr int kEnterTicks = 2, kLeaveTicks = 5;
    bool compiler = false;
    int odd = 0;

    bool tick(double share) {
        odd = (compiler ? share < kStay : share >= kEnter) ? odd + 1 : 0;
        if (odd >= (compiler ? kLeaveTicks : kEnterTicks)) {
            compiler = !compiler;
            odd = 0;
        }
        return compiler;
    }
};

// Whether background compiling is to make as little heat as possible: only while a frame limit holds, that is when the
// player or the thermal guard wants the phone to do less. Without one the shaders come first, however warm the phone is:
// 0.3.95 spared a warm phone as well, and Path of Exile's pipelines came at 4 a second (log 20261214_211328: the slowest
// cores at 1.0 GHz, a third of the time in pauses, and always more to do). `heat`: the 10 s forecast, 1.0 = throttling.
struct HeatJudge {
    bool sparing = false;  // on the cores that need the least energy
    bool resting = false;  // and with a pause after each pipeline

    void tick(bool limited, float heat) {  // NaN compares false: an unknown heat changes nothing
        sparing = limited;
        if (!limited || !(heat >= 0.80f)) resting = false;
        else if (heat >= 0.90f) resting = true;
    }
};

// `frame`: the frame threads' cores (Masks). 0 = any core.
// 8s Gen 4: 0-1 + 5-6 beside the frame threads, 0-1 to spare the phone (A720 cores as the others, at 2.0 GHz). Small
// cores (a third of the speed or less) would take minutes longer: there the compiler keeps off the fastest class only.
inline CoreMask game_compile_cores(const std::vector<CoreClass>& classes, CoreMask allowed, CoreMask frame, bool sparing) {
    if (classes.size() < 2) return 0;
    const CoreClass &slowest = classes.front(), &fastest = classes.back();
    const bool small = slowest.capacity * 5 < fastest.capacity * 2 || slowest.capacity == 0;
    const CoreMask slow = allowed & slowest.cores;
    if (sparing && !small && core_count(slow) >= 2) return slow;
    const CoreMask beside = allowed & ~frame & (small ? ~slow : ~CoreMask{0});
    if (core_count(beside) >= 2) return beside;
    const CoreMask most = allowed & ~fastest.cores;
    return core_count(most) >= 2 ? most : 0;
}

// ---- Which thread ----------------------------------------------------------------------------------------------------
enum class Role : uint8_t { kFree, kFrame, kHelper, kBackground };

struct ThreadInfo {
    int tid = 0;
    std::string name;
    double share = 0.0;        // of one core, since the previous look
    bool main = false;         // the game's main thread
    bool presents = false;     // the thread that hands frames to the screen
    bool commits = false;      // commits Metal command buffers
    bool frame_name = false;   // GameThread*, or a name an engine module gave
    bool app = false;          // existed before the game started: Android's and the launcher's threads
    bool low_class = false;    // asked for QoS utility / background
    bool compiles = false;     // spends its time in the driver's compiler (CompileJudge)
    bool unnamed = false;      // the game never named it: it carries the name of the thread the game was started on
    Role before = Role::kFree;
};

inline constexpr size_t kMaxFrameThreads = 4;
inline constexpr double kFrameShare = 0.05;      // a frame thread uses at least this much of a core ...
inline constexpr double kFrameStayShare = 0.02;  // ... and stays one down to this, so it does not come and go
// Of a thread without a name nothing is known but how busy it is.
inline constexpr double kUnnamedShare = 0.70, kUnnamedStayShare = 0.50;

// Engine names of work that no frame waits for: Unity "Background Job.Worker N" and its asset collector, Unreal
// "Background Worker" / "BackgroundThreadPool"; and the runtime's own helpers.
inline bool background_name(std::string_view n) {
    static constexpr std::string_view kNames[] = {"Background", "AssetGarbageCol", "BatchDeleteObj", "mlr-sched-smp",
                                                  "mlr-adpf-scan", "mlr-unity-log", "mlr-aud-stats", "mlr-gpu-clock",
                                                  "mlr-mali-hwcnt", "mlr-defaults", "mlr-log"};
    for (std::string_view p : kNames) {
        if (n.substr(0, p.size()) == p) return true;
    }
    return false;
}

// "Job.Worker 3" -> "Job.Worker ": threads of a pool differ in the number only.
inline std::string_view name_stem(std::string_view n) {
    while (!n.empty() && n.back() >= '0' && n.back() <= '9') n.remove_suffix(1);
    return n;
}

// The role of each thread, in the order given. The frame threads are the main thread, the threads that commit Metal
// work and those with an engine's frame-thread name, the busiest kMaxFrameThreads of them; the presenting thread is
// always one. Pools (three threads or more of one name: job workers, parallel encoders) are left to the system: their
// work has to spread over every core.
// An engine that names no thread looks like one big pool. There the frame waits for the threads that hardly ever rest:
// Dying Light (log of 2026-12-30) has three at 83 - 94 % of a core, five that encode at 43 - 48 %, and a main thread at 18 %,
// which was the only one called a frame thread and got the fastest core for itself.
inline std::vector<Role> assign_roles(const std::vector<ThreadInfo>& threads) {
    std::map<std::string_view, int> stems;
    for (const ThreadInfo& t : threads) ++stems[name_stem(t.name)];
    std::vector<Role> out(threads.size(), Role::kFree);
    std::vector<size_t> frame;
    for (size_t i = 0; i < threads.size(); ++i) {
        const ThreadInfo& t = threads[i];
        const bool never_rests = t.unnamed && !t.compiles && !t.low_class &&
                                 t.share >= (t.before == Role::kFrame ? kUnnamedStayShare : kUnnamedShare);
        if (!t.app && (t.main || t.presents || t.commits || t.frame_name || never_rests)) {
            const bool pool = !t.main && !t.presents && !never_rests && stems[name_stem(t.name)] >= 3;
            const double least = t.before == Role::kFrame ? kFrameStayShare : kFrameShare;
            if (!pool && (t.presents || t.share >= least)) {
                frame.push_back(i);
                continue;
            }
            if (t.main || t.presents || t.commits) continue;  // idle now, but never background
        }
        if (t.app) {
            out[i] = Role::kHelper;
        } else if (t.low_class || t.compiles || background_name(t.name)) {
            out[i] = Role::kBackground;
        }
    }
    std::sort(frame.begin(), frame.end(), [&](size_t a, size_t b) {
        if (threads[a].presents != threads[b].presents) return threads[a].presents;
        return threads[a].share > threads[b].share;
    });
    if (frame.size() > kMaxFrameThreads) frame.resize(kMaxFrameThreads);
    for (size_t i : frame) out[i] = Role::kFrame;
    return out;
}

// ---- First in the queue ----------------------------------------------------------------------------------------------
// A game with more busy threads than there are good cores makes them all wait for one, and the system lets them wait alike.
// Deus Ex: Mankind Divided (log of 2026-12-31): 17 job threads, and the threads that write the frame's command buffers stood
// 4 - 17 % of the time without a core while the GPU had nothing to do for a quarter of the frame. The threads the GPU waits
// for go before the others there: those that commit Metal work, the one that shows the picture and the main thread. Only
// where they do wait, and never one the game gave a class or a priority of its own.
constexpr int kFirstNice = -3;  // nothing else sets this one: a new thread that has it inherited it (reset_new_thread)
constexpr double kFirstWait = 0.03;                           // of the time, ready to run and without a core
constexpr double kFirstShare = 0.10, kFirstStayShare = 0.04;  // of a core, for the thread
constexpr size_t kMaxFirst = 4;

struct QueueInfo {
    bool feeds = false;     // commits, presents or is the main thread; the program's, with no priority of its own
    double share = 0.0;     // of one core
    double waited = 0.0;    // share of the time it was ready and had no core
    bool before = false;    // it goes first already
};

inline std::vector<bool> first_in_queue(const std::vector<QueueInfo>& threads) {
    std::vector<size_t> pick;
    for (size_t i = 0; i < threads.size(); ++i) {
        const QueueInfo& t = threads[i];
        // One that goes first waits less: that is no reason to take it back.
        if (t.feeds && (t.before ? t.share >= kFirstStayShare : t.share >= kFirstShare && t.waited >= kFirstWait)) pick.push_back(i);
    }
    std::stable_sort(pick.begin(), pick.end(), [&](size_t a, size_t b) { return threads[a].share > threads[b].share; });
    if (pick.size() > kMaxFirst) pick.resize(kMaxFirst);
    std::vector<bool> out(threads.size(), false);
    for (size_t i : pick) out[i] = true;
    return out;
}

// ---- When the clock is raised ----------------------------------------------------------------------------------------
// The governor sets a core's clock by how busy it is. A game whose main thread waits for its workers, the render
// thread and the GPU in turn is never busy for long, so its core stays at half its clock while the frame misses the
// screen's tick (Death Must Die, 2026-12-13: 45 % of a core at 1.5-2.0 GHz of 3.0, 33-48 fps; on one core alone at
// 3.05 GHz 50-55 fps). Raising the clock costs heat, so it is tried, not assumed: kept only when the frames got
// shorter, given up for a while when not (a game that caps itself at 30, one the GPU holds back), lowered step by step
// once the game keeps its rate.
struct BoostInput {
    double period_ms = 0.0;  // average time between two frames since the previous tick
    double target_ms = 0.0;  // the frame limit, or the screen's tick the game was told
    double gpu_ms = 0.0;     // GPU time of a frame
    double cpu_ms = 0.0;     // CPU time a frame takes on the busiest frame thread
    bool hot = false;        // the phone is about to throttle
    double starved_ms = 0.0; // of a frame: the GPU had nothing to do and waited for the game's next command buffer
    // Raise for a starved GPU without a trial, and stay ready for the next dip. A trial compares frame times of two
    // different views when the camera moves: Cronos, seven equal walks, 2026-12-22: three trials passed and two failed by
    // the view alone. Same seconds of the route: 0.9 ms less GPU idle and 1.8 fps more with the clock raised.
    bool hold = false;
    double all_cpu_ms = 0.0;  // CPU time a frame takes on all threads of the process together
};

class BoostController {
public:
    enum class Event : uint8_t { kNone, kTrial, kKept, kNoGain, kLowered, kRaised, kOff, kHot, kNewTarget, kStarved };
    static constexpr int kFull = 1024;
    static constexpr int kMissTicks = 3;      // ticks (seconds) of missed frames before a trial
    static constexpr int kTrialTicks = 5;     // the first one is the change itself and is not counted
    static constexpr double kGain = 0.95;     // the frames must get at least 5 % shorter
    static constexpr double kMiss = 1.06;     // of the target
    static constexpr double kGpuBound = 0.85; // of the frame period
    static constexpr double kCpuShare = 0.35; // of the target: below it a faster CPU has nothing to shorten
    // ... unless the frame is work handed from thread to thread, each waiting for the one before: then none of them is busy
    // for long and yet every one of them holds the frame back (Divinity: Original Sin through OpenGL, 2026-12-29: 34 ms a
    // frame, 5 ms of it on the busiest thread, 53 ms on all, 1.5 ms on the GPU; raised, the frames took 28 - 42 ms instead of
    // 45 - 57, and the rule above took the clock away again). Seen by a GPU with little to do and more than a frame's
    // worth of work on all threads together. The trial says whether it helps.
    static constexpr double kChainGpu = 0.5;  // of the frame period: more than that and the GPU is a part of it
    static constexpr double kChainCpu = 1.0;  // of the target
    static constexpr int kMaxWait = 240;
    // A GPU that is busy for 91 % of the frame and idle for the rest because the CPU is not ready (Cronos, 2026-12-22:
    // 25.8 ms of 28.4, cores at 2.1 GHz of 2.75) looks GPU-bound by its share, yet the idle part is the CPU's. There
    // is less to win than for a game the CPU holds back, so less is asked for, and a smaller miss counts.
    static constexpr double kStarved = 1.0;       // ms of a frame
    static constexpr double kStarvedBusy = 0.6;   // of the frame: a GPU with less to do waits for the game's own frame limit
    static constexpr double kStarvedMiss = 1.02;  // of the target
    static constexpr double kStarvedGain = 0.98;
    static constexpr int kStarvedTicks = 2;

    int level() const { return kLevels[step_]; }  // 0 .. kFull
    bool active() const { return step_ != 0; }
    bool trying() const { return state_ == State::kTrial; }
    bool starving() const { return starving_; }  // raised because the GPU waited for the CPU
    double before_ms() const { return before_; }  // frame period before the trial / the last change
    double after_ms() const { return after_; }
    int wait_ticks() const { return wait_; }

    // No frames (loading, in the background): off, and the next frames are judged afresh.
    void pause() {
        step_ = 0;
        state_ = state_ == State::kWait ? State::kWait : State::kWatch;
        misses_ = ticks_ = good_ = odd_ = 0;
        starving_ = false;
        sum_ = 0.0;
    }

    Event tick(const BoostInput& in) {
        if (in.period_ms <= 0.0 || in.target_ms <= 0.0) return Event::kNone;
        // Another frame limit: a clock raised for the old one is not needed for the new one. Until 0.3.94 it stayed
        // (Silksong, log 20261213_202420: raised for 60 fps, and at full level for half a minute of a 30 fps limit).
        const double was_target = target_;
        target_ = in.target_ms;
        if (was_target > 0.0 && (target_ > was_target * 1.1 || target_ < was_target * 0.9)) {
            const bool was = active();
            pause();
            state_ = State::kWatch;
            wait_ = 0;
            next_wait_ = kFirstWait;
            patience_ = kFirstPatience;
            return was ? Event::kNewTarget : Event::kNone;
        }
        const bool chain = in.gpu_ms < in.period_ms * kChainGpu && in.all_cpu_ms > in.target_ms * kChainCpu;
        const bool plain = in.gpu_ms < in.period_ms * kGpuBound && (chain || in.cpu_ms > in.target_ms * kCpuShare);
        const bool starved = starving_ || (state_ == State::kWatch && !plain && in.starved_ms >= kStarved &&
                                           in.gpu_ms >= in.period_ms * kStarvedBusy);
        const bool missing = in.period_ms > in.target_ms * (starved ? kStarvedMiss : kMiss);
        const bool useful = plain || starved;  // raised for a starved GPU it stays useful: the wait is gone, not the reason
        if (in.hot && state_ != State::kWait) {
            const bool was = active();
            // Nothing is raised, so there is nothing to rest from: the next starved second has a heat limit of its own.
            if (in.hold && !was) return Event::kNone;
            rest(30);
            return was ? Event::kHot : Event::kNone;
        }
        switch (state_) {
            case State::kWatch:
                if (!missing || !useful) {
                    misses_ = 0;
                    sum_ = 0.0;
                    return Event::kNone;
                }
                sum_ += in.period_ms;
                if (starved && in.hold) {
                    starving_ = true;
                    state_ = State::kOn;
                    step_ = kTop;
                    good_ = odd_ = misses_ = 0;
                    sum_ = 0.0;
                    return Event::kStarved;
                }
                if (++misses_ < (starved ? kStarvedTicks : kMissTicks)) return Event::kNone;
                starving_ = starved;
                before_ = sum_ / misses_;
                state_ = State::kTrial;
                step_ = kTop;
                ticks_ = 0;
                sum_ = 0.0;
                return Event::kTrial;
            case State::kTrial:
                if (++ticks_ == 1) return Event::kNone;
                sum_ += in.period_ms;
                if (missing && ticks_ < kTrialTicks) return Event::kNone;
                after_ = sum_ / (ticks_ - 1);
                if (!missing || after_ <= before_ * (starving_ ? kStarvedGain : kGain)) {
                    state_ = State::kOn;
                    good_ = odd_ = 0;
                    next_wait_ = kFirstWait;
                    return Event::kKept;
                }
                rest(next_wait_);
                next_wait_ = std::min(next_wait_ * 2, kMaxWait);
                return Event::kNoGain;
            case State::kOn:
                // The scene changed: the GPU holds the frames back now, or the CPU has little left to do.
                odd_ = useful ? 0 : odd_ + 1;
                if (odd_ >= 4) {
                    pause();
                    return Event::kOff;
                }
                if (!missing) {
                    if (++good_ < patience_) return Event::kNone;
                    good_ = 0;
                    if (starving_ && in.hold && step_ == 1) return Event::kNone;  // from here one missed second raises it
                    --step_;
                    if (step_ == 0) {
                        state_ = State::kWatch;
                        starving_ = false;
                        misses_ = 0;
                        sum_ = 0.0;
                        return Event::kOff;
                    }
                    return Event::kLowered;
                }
                good_ = 0;
                if (step_ == kTop) return Event::kNone;
                step_ = kTop;  // lowered too far: back up, and a longer look before the next step down
                patience_ = std::min(patience_ * 2, kMaxWait);
                return Event::kRaised;
            case State::kWait:
                if (--wait_ <= 0) {
                    wait_ = 0;
                    state_ = State::kWatch;
                    misses_ = 0;
                    sum_ = 0.0;
                }
                return Event::kNone;
        }
        return Event::kNone;
    }

private:
    enum class State : uint8_t { kWatch, kTrial, kOn, kWait };
    static constexpr int kLevels[] = {0, 512, 768, kFull};
    static constexpr int kTop = 3;
    static constexpr int kFirstWait = 30;
    static constexpr int kFirstPatience = 10;

    void rest(int ticks) {
        step_ = 0;
        state_ = State::kWait;
        wait_ = ticks;
        misses_ = ticks_ = good_ = odd_ = 0;
        starving_ = false;
        sum_ = 0.0;
    }

    State state_ = State::kWatch;
    int step_ = 0;
    bool starving_ = false;
    int misses_ = 0, ticks_ = 0, good_ = 0, odd_ = 0, wait_ = 0;
    int next_wait_ = kFirstWait;
    int patience_ = kFirstPatience;  // seconds at the target before the level goes one step down
    double target_ = 0.0;            // of the tick before
    double sum_ = 0.0, before_ = 0.0, after_ = 0.0;
};

// ---- A clock held up from outside ------------------------------------------------------------------------------------
// Where an app may not ask for a minimum clock (utilisation clamping), a raised level went through ADPF alone, and on an
// Oppo K13 Turbo Pro that changed nothing: Sleeping Dogs' main thread, Mesa's two and the driver work one after the other,
// none of them is busy for long, and minute by minute the cores went down, 2.2 GHz of 3.21 on the main thread's own core at
// the start of a level and 1.25 at its end, 2-4 at 0.9 - 1.4 of 3.01, while the frames went from 48 to 65 ms (logs of
// 2026-12-31, 0.6.78, level 1024 all the time). So the time those cores stand idle is filled by a thread that gives way to
// every other one at once (SCHED_IDLE): the governor sees a busy core and leaves its clock up. It costs power, so it follows
// the controller above (off when that gives up or the phone is hot) and only helps a game the CPU holds back.
//
// And it has to prove itself. One trial, the seconds before against the seconds after, is not enough for that: the same game
// with 0.6.79 went from 37 to 26 ms in the seconds of the trial because the view changed, and in the half minute after it the
// frames were as long as in the ten seconds before (31.8 fps without it, 31.1 and 31.4 with it, 9.9 W against 11.4 - 12.2).
// So it is off and on in turn, kTurns times each, and stays only if the frames with it were shorter over all of them.
struct ClockHold {
    static constexpr double kGpuStay = 0.65;    // of the frame period; it begins below BoostController::kChainGpu
    static constexpr double kOthersStay = 0.8;  // of the target; it begins above BoostController::kChainCpu
    static constexpr int kTurn = 4;             // seconds; the first one of a turn is the change itself and is not counted
    static constexpr int kTurns = 3;            // of each kind
    static constexpr double kGain = 0.96;       // the frames must get at least 4 % shorter
    static constexpr int kProven = 300;         // seconds until it is looked at again
    static constexpr int kFirstRest = 120, kMaxRest = 960;
    enum class Event : uint8_t { kNone, kKept, kNoGain };

    bool lead = false;    // the core of the thread the frame waits for
    bool others = false;  // and the cores of those it hands its work to

    double with_ms() const { return with_; }  // of the last proof: a frame's time
    double without_ms() const { return without_; }

    // Once a second. `level`: BoostController::level(); `trying`: its trial runs, which judges both together. A GPU with a good
    // part of the frame to do needs the power itself.
    Event tick(int level, bool trying, const BoostInput& in) {
        wanted_ = level > 0 && in.period_ms > 0.0 && in.gpu_ms < in.period_ms * (wanted_ ? kGpuStay : BoostController::kChainGpu);
        if (!wanted_) {
            stop();
            if (rest_ > 0) --rest_;
            return Event::kNone;
        }
        Event e = Event::kNone;
        if (rest_ > 0) {
            --rest_;
            lead = false;
        } else if (trying) {
            lead = true;
            begin();
        } else if (proven_ > 0) {
            if (--proven_ == 0) begin();
            lead = true;
        } else {
            // The second that just ended belongs to the turn that was on during it.
            if (second_ >= 0 && second_ % kTurn != 0) sum_[lead] += in.period_ms;
            if (++second_ >= 2 * kTurns * kTurn) {
                constexpr double kCounted = kTurns * (kTurn - 1);
                with_ = sum_[1] / kCounted;
                without_ = sum_[0] / kCounted;
                begin();
                if (with_ <= without_ * kGain) {
                    lead = true;
                    proven_ = kProven;
                    next_rest_ = kFirstRest;
                    e = Event::kKept;
                } else {
                    lead = false;
                    rest_ = next_rest_;
                    next_rest_ = next_rest_ * 2 < kMaxRest ? next_rest_ * 2 : kMaxRest;
                    e = Event::kNoGain;
                }
            } else {
                lead = second_ / kTurn % 2 != 0;
            }
        }
        others = lead && in.all_cpu_ms > in.target_ms * (others ? kOthersStay : BoostController::kChainCpu);
        return e;
    }

    // No frames, or nothing to hold up. What a proof said stays known.
    void stop() {
        wanted_ = lead = others = false;
        begin();
    }

private:
    void begin() {
        second_ = -1;
        sum_[0] = sum_[1] = 0.0;
    }

    bool wanted_ = false;
    int second_ = -1;  // of the proof that runs
    int proven_ = 0, rest_ = 0, next_rest_ = kFirstRest;
    double sum_[2] = {0.0, 0.0};
    double with_ = 0.0, without_ = 0.0;
};

struct HoldCores {
    int lead = -1, others = -1;  // one core each, its class has one clock for all of its cores; -1 = none
    bool operator==(const HoldCores&) const = default;
};

// `classes`: slowest first. `frame`: the frame threads' cores, 0 = any. `lead`: the core of the busiest of them, 0 = it has none.
// 8s Gen 4: 7 and 4 (for 2-4).
inline HoldCores hold_cores(const std::vector<CoreClass>& classes, CoreMask allowed, CoreMask frame, CoreMask lead) {
    HoldCores out;
    auto highest = [](CoreMask m) { return m ? 63 - __builtin_clzll(m) : -1; };
    CoreMask of_lead = 0;
    const CoreMask among = lead & allowed ? lead & allowed : frame & allowed ? frame & allowed : allowed;
    for (size_t i = classes.size(); i > 0; --i) {
        const CoreMask here = classes[i - 1].cores;
        if (out.lead < 0) {
            if (!(here & among)) continue;
            out.lead = highest(here & among);
            of_lead = here;
        }
    }
    if (out.lead < 0) return out;
    for (size_t i = classes.size(); i > 0; --i) {
        const CoreMask here = classes[i - 1].cores & allowed;
        if (!here || classes[i - 1].cores == of_lead) continue;
        out.others = highest(here);
        break;
    }
    return out;
}

}  // namespace machlator::darwin::placement
