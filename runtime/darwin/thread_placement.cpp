#include "thread_placement.hpp"

#include "thread_policy.hpp"
#include "../core/device_info.hpp"
#include "../core/logger.hpp"
#include "../x86/guest.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace machlator::darwin::placement {
namespace {

constexpr const char* kTag = "MLR_THR";
constexpr int kScanEveryTicks = 5;       // the thread list: the game starts and ends threads, and names them late
constexpr uint64_t kPlayingFrames = 5;   // frames in a second that mean "the game is running", not loading
constexpr float kHotHeadroom = 0.95f;    // 1.0 = the phone throttles
constexpr float kHotLimited = 0.90f;     // under a frame limit: from where the thermal guard sets one
// The same for a clock raised for a GPU that waits for the CPU, in mode 2 of MACHLATOR_CLOCK_STARVED. The forecast is the
// skin's (1.0 = 50 C on the Odin 3, a handheld with a fan), not the chip's: at 1.0-1.2 its GPU still ran at the full 1100 MHz
// in 23 of 27 busy windows, and the chip was at 87 C at most in walks up to 1.32 (Cronos, 2026-12-22). A phone held in the
// hand and without a fan is not to be taken there: mode 1 keeps the limits above.
constexpr float kHotHold = 1.40f;
// MACHLATOR_CLOCK_STARVED, off by default: 1 = a GPU that waits for the CPU may raise the clock as well, after a trial
// (Cronos under a limit of 40: the worst second of a walk 38 fps with it, 31 and 36 without). 2 = without a trial, and
// the clock stays ready for the next dip (BoostInput::hold), also on a hot device: for one with a fan.
int starved_mode() {
    static const int mode = [] {
        const char* v = std::getenv("MACHLATOR_CLOCK_STARVED");
        return v && (v[0] == '1' || v[0] == '2') ? v[0] - '0' : 0;
    }();
    return mode;
}
bool starved_on() { return starved_mode() != 0; }

std::atomic<bool> g_enabled{true};
std::atomic<bool> g_running{false};  // mlr-place runs
std::atomic<bool> g_translated{false};
std::atomic<int> g_main_tid{0};
std::atomic<float (*)()> g_headroom{nullptr};
std::atomic<int64_t> g_tick_ns{16'666'667};

// Written by the frame path, read once a second.
std::atomic<uint64_t> g_frames{0}, g_gpu_total_ns{0};
std::atomic<uint64_t> g_starved_ns{0};  // written by the completion thread
std::atomic<int64_t> g_last_present_ns{0}, g_paced_ns{0};
std::atomic<int> g_present_tid{0};
constexpr int kCommitSlots = 16;
std::atomic<int> g_commit_tids[kCommitSlots];
thread_local bool t_commit_noted = false;
struct CompileSlot {
    std::atomic<int> tid{0};
    std::atomic<int64_t> ns{0};          // in the driver's compiler, in all
    std::atomic<bool> compiler{false};   // written by mlr-place
};
constexpr int kCompileSlots = 16;
CompileSlot g_compilers[kCompileSlots];
thread_local CompileSlot* t_compiler = nullptr;
std::atomic<bool> g_compile_rest{false};  // written by mlr-place: the phone is hot

// Written by mlr-place, read by everyone.
std::atomic<int> g_frame_tids[kMaxFrameThreads];
std::atomic<int> g_first_tids[kMaxFirst];  // the threads that go before the others in the queue for a core
std::atomic<int> g_lead_tid{0};  // the thread that has the fastest core for itself; while a game loads it is no frame thread
std::atomic<int> g_hold_tids[2];  // the threads that hold the clock up (ClockHolder); they never end
std::atomic<bool> g_boosting{false};
std::atomic<int> g_boost_level{0};
std::atomic<bool> g_clamp_ok{false};  // sched_setattr may be called in this process (probe_clock_floor)
std::atomic<int64_t> g_target_ns{0};
std::vector<int> g_app_tids;  // sorted; written once in start()
std::string g_start_name;     // of the thread the game is started on: what a thread it never names is called
std::atomic<bool> g_app_tids_ready{false};

std::mutex g_mtx;
std::condition_variable g_cv;
bool g_poked = false;                  // g_mtx
std::vector<std::string> g_prefixes;   // g_mtx

// ---- Kernel ----------------------------------------------------------------------------------------------------------
CoreMask get_cores(int tid) {
    cpu_set_t s;
    CPU_ZERO(&s);
    if (sched_getaffinity(tid, sizeof(s), &s) != 0) return 0;
    CoreMask m = 0;
    for (int c = 0; c < 64; ++c) {
        if (CPU_ISSET(c, &s)) m |= CoreMask{1} << c;
    }
    return m;
}

bool set_cores(int tid, CoreMask m) {
    cpu_set_t s;
    CPU_ZERO(&s);
    for (int c = 0; c < 64; ++c) {
        if ((m >> c) & 1) CPU_SET(c, &s);
    }
    return sched_setaffinity(tid, sizeof(s), &s) == 0;
}

// sched_setattr (include/uapi/linux/sched/types.h): utilisation clamping. A minimum of 1024 makes the governor run the
// thread's core as if the thread kept it fully busy. No privilege is needed for the app's own threads.
struct SchedAttr {
    uint32_t size, policy;
    uint64_t flags;
    int32_t nice;
    uint32_t priority;
    uint64_t runtime, deadline, period;
    uint32_t util_min, util_max;
};
static_assert(sizeof(SchedAttr) == 56);
constexpr uint64_t kKeepPolicy = 0x08, kKeepParams = 0x10, kClampMin = 0x20;
#ifndef SYS_sched_setattr
#define SYS_sched_setattr 274  // arm64
#endif

int set_clock_floor(int tid, int level) {  // 0 or an errno
    SchedAttr a{};
    a.size = sizeof(a);
    a.flags = kKeepPolicy | kKeepParams | kClampMin;
    a.util_min = static_cast<uint32_t>(level);
    return syscall(SYS_sched_setattr, tid, &a, 0) == 0 ? 0 : errno;
}

// An Android version whose seccomp list for apps lacks the call kills the caller with SIGSYS instead of answering, so
// the first call is made by a child process that does nothing else. 0 = allowed, an errno, or -1 = the filter.
int probe_clock_floor() {
    sigset_t block, old;
    sigemptyset(&block);
    sigaddset(&block, SIGSYS);  // blocked: the kernel ends the child without running the crash handler in it
    pthread_sigmask(SIG_BLOCK, &block, &old);
    const pid_t pid = fork();
    if (pid == 0) _exit(set_clock_floor(0, 0));
    const int fork_err = errno;
    pthread_sigmask(SIG_SETMASK, &old, nullptr);
    machlator::x86::host_mask_changed();
    if (pid < 0) return fork_err;
    int st = 0;
    while (waitpid(pid, &st, 0) < 0) {
        if (errno != EINTR) return errno;
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

// What the system lets each class of cores run at now: lower than the cores can do while it cools or spares the phone.
std::vector<uint64_t> allowed_clocks() {
    std::vector<uint64_t> out;
    for (const CoreClass& c : core_classes()) {
        uint64_t khz = 0;
        char path[80], b[24] = {};
        std::snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_max_freq", __builtin_ctzll(c.cores));
        if (const int fd = open(path, O_RDONLY | O_CLOEXEC); fd >= 0) {
            if (read(fd, b, sizeof(b) - 1) > 0) khz = std::strtoull(b, nullptr, 10);
            close(fd);
        }
        out.push_back(khz);
    }
    return out;
}

int64_t thread_cpu_ns(int tid) {
    // MAKE_THREAD_CPUCLOCK(tid, CPUCLOCK_SCHED), as in perf_hint.cpp.
    timespec ts{};
    if (clock_gettime(static_cast<clockid_t>((~static_cast<uint32_t>(tid) << 3) | 6u), &ts) != 0) return -1;
    return static_cast<int64_t>(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
}

// How long a thread was ready to run and had no core, since it started; -1: the kernel does not say.
int64_t thread_waited_ns(int tid) {
    char path[48], b[80] = {};
    std::snprintf(path, sizeof(path), "/proc/self/task/%d/schedstat", tid);
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    const ssize_t n = read(fd, b, sizeof(b) - 1);
    close(fd);
    long long ran = 0, waited = 0;
    return n > 0 && std::sscanf(b, "%lld %lld", &ran, &waited) == 2 ? waited : -1;
}

int64_t mono_ns() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
}

std::vector<int> list_threads() {
    std::vector<int> out;
    if (DIR* d = opendir("/proc/self/task")) {
        while (const dirent* e = readdir(d)) {
            if (e->d_name[0] >= '0' && e->d_name[0] <= '9') out.push_back(std::atoi(e->d_name));
        }
        closedir(d);
    }
    return out;
}

std::string thread_name(int tid) {
    char path[48], b[32] = {};
    std::snprintf(path, sizeof(path), "/proc/self/task/%d/comm", tid);
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {};
    const ssize_t n = read(fd, b, sizeof(b) - 1);
    close(fd);
    std::string s(b, n > 0 ? static_cast<size_t>(n) : 0);
    while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
    return s;
}

std::string cores_text(CoreMask m) {
    std::string s;
    for (int c = 0; c < 64; ++c) {
        if (!((m >> c) & 1)) continue;
        int e = c;
        while (e + 1 < 64 && ((m >> (e + 1)) & 1)) ++e;
        if (!s.empty()) s += ",";
        s += std::to_string(c);
        if (e > c) s += "-" + std::to_string(e);
        c = e;
    }
    return s.empty() ? "none" : s;
}

// ---- mlr-hold-clock --------------------------------------------------------------------------------------------------
// Fills the time a core stands idle, so that the governor leaves its clock up (ClockHold). SCHED_IDLE: any other thread that
// wants the core has it at once. No lock is shared with it, it takes no memory and logs nothing: it may stand still for as
// long as others work. set() is for mlr-place.
class ClockHolder {
public:
    // `core`: -1 = none. `level`: of BoostController::kFull, the share of the time the core is to be busy.
    void set(int core, int level) {
        const uint32_t want = core < 0 || level <= 0 ? 0 : static_cast<uint32_t>(core + 1) << 16 | static_cast<uint32_t>(level);
        if (want == want_.load(std::memory_order_relaxed) || (want == 0 && !started_)) return;
        want_.store(want, std::memory_order_release);
        if (!std::exchange(started_, true)) {
            std::thread([this] { run(); }).detach();
            return;
        }
        syscall(SYS_futex, reinterpret_cast<uint32_t*>(&want_), FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
    }
    int refused() const { return refused_.load(std::memory_order_relaxed); }  // the errno that keeps it from working

private:
    static constexpr int64_t kSliceNs = 2'000'000;

    void run() {
        pthread_setname_np(pthread_self(), "mlr-hold-clock");
        sigset_t most;  // a signal for the process must not end up on a thread that may stand still
        sigfillset(&most);
        for (int s : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGABRT, SIGSYS}) sigdelset(&most, s);
        pthread_sigmask(SIG_BLOCK, &most, nullptr);
        const sched_param none{};
        if (sched_setscheduler(0, SCHED_IDLE, &none) != 0) {
            refused_.store(errno ? errno : EPERM, std::memory_order_relaxed);
            return;  // at an ordinary priority it would take the time from the game
        }
        for (auto& slot : g_hold_tids) {
            int none_yet = 0;
            if (slot.compare_exchange_strong(none_yet, gettid(), std::memory_order_release)) break;
        }
        uint32_t bound = 0;
        for (;;) {
            const uint32_t want = want_.load(std::memory_order_acquire);
            if (want == 0) {
                syscall(SYS_futex, reinterpret_cast<uint32_t*>(&want_), FUTEX_WAIT_PRIVATE, 0, nullptr, nullptr, 0);
                continue;
            }
            if (want >> 16 != bound) {
                if (!set_cores(0, CoreMask{1} << ((want >> 16) - 1))) {
                    refused_.store(errno, std::memory_order_relaxed);
                    std::this_thread::sleep_for(std::chrono::seconds(1));  // the core is not ours at the moment
                    continue;
                }
                refused_.store(0, std::memory_order_relaxed);
                bound = want >> 16;
            }
            const int64_t begin = mono_ns(), busy = kSliceNs * static_cast<int64_t>(want & 0xFFFF) / BoostController::kFull;
            while (mono_ns() - begin < busy) {
                for (int i = 0; i < 64; ++i) {
#if defined(__aarch64__)
                    // Empties the pipeline each time: the core stays awake and does next to nothing. Not wfe, which stops the
                    // cycle counter some governors measure the load with.
                    __asm__ __volatile__("isb");
#else
                    __asm__ __volatile__("" ::: "memory");
#endif
                }
            }
            if (busy < kSliceNs) std::this_thread::sleep_for(std::chrono::nanoseconds(kSliceNs - busy));
        }
    }

    std::atomic<uint32_t> want_{0};  // core + 1 << 16 | level, 0 = rest
    static_assert(std::atomic<uint32_t>::is_always_lock_free && sizeof(std::atomic<uint32_t>) == 4);
    std::atomic<int> refused_{0};
    bool started_ = false;
};
bool holds_clock(int tid) {
    return std::any_of(std::begin(g_hold_tids), std::end(g_hold_tids),
                       [&](const auto& s) { return tid != 0 && s.load(std::memory_order_acquire) == tid; });
}

// MACHLATOR_HOLD_CLOCK: "0" = not at all. Off by default on Linux, where the governor is the user's to choose.
bool hold_clock_on() {
    static const bool s_on = [] {
        const char* const v = std::getenv("MACHLATOR_HOLD_CLOCK");
#if defined(__ANDROID__)
        return !v || *v != '0';
#else
        return v && *v == '1';
#endif
    }();
    return s_on;
}

double core_ghz(int core) {  // now; 0 = not known
    char path[80], b[24] = {};
    std::snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", core);
    const int fd = core < 0 ? -1 : open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0.0;
    if (read(fd, b, sizeof(b) - 1) <= 0) b[0] = 0;
    close(fd);
    return std::strtod(b, nullptr) * 1e-6;
}

// ---- mlr-place -------------------------------------------------------------------------------------------------------
class Placer {
public:
    explicit Placer(int clamp) : clamp_(clamp) {}

    void run() {
        pthread_setname_np(pthread_self(), "mlr-place");
        const int self = gettid();
        device::set_cpu_mask_reference(self);  // this thread is never bound: its cores are the process's cores
        g_running.store(true, std::memory_order_release);
        g_clamp_ok.store(clamp_ == 0, std::memory_order_release);
        MLR_LOGI(kTag, "Thread placement: on | cores %s of classes %s | clock floor for frame threads (uclamp): %s",
                 cores_text(get_cores(0)).c_str(), cpu_classes_text(),
                 clamp_ == 0 ? "available" : clamp_ < 0 ? "not allowed for apps on this Android" : std::strerror(clamp_));
        last_ns_ = mono_ns();
        for (;;) {
            bool poked = false;
            {
                std::unique_lock lk(g_mtx);
                g_cv.wait_for(lk, std::chrono::seconds(1), [] { return g_poked; });
                poked = std::exchange(g_poked, false);
            }
            step(poked);
        }
    }

private:
    struct Seen {
        std::string name;
        int64_t cpu_ns = 0;
        Role role = Role::kFree;
        int floor = 0;      // the clock floor we gave it
        CoreMask compile = 0;  // the cores we gave it as a thread that compiles
        bool first = false;    // it goes before the others in the queue for a core
        int64_t waited_ns = -1;  // thread_waited_ns at the last scan that asked for it
        uint32_t pass = 0;  // the last scan that saw it
    };

    void step(bool poked) {
        const int64_t now = mono_ns();
        if (poked) {  // the player changed the cores: every thread carries the new mask now
            if (playing_) scan(now);
            return;
        }
        const uint64_t frames = g_frames.load(std::memory_order_relaxed);
        const uint64_t drawn = frames - last_frames_;
        last_frames_ = frames;
        const bool was = playing_;
        // Two seconds of frames before anything is bound: a logo between two loads is no reason.
        steady_ = drawn >= kPlayingFrames ? steady_ + 1 : 0;
        playing_ = steady_ >= 2 || (was && steady_ >= 1);
        if (!playing_) {
            if (was) {
                // Loading: background work is what the player waits for, so it gets every core back.
                boost_.pause();
                own_.pause();
                own_tid_ = 0;
                apply_floor();
                held_.stop();
                hold_clock();
                g_compile_rest.store(false, std::memory_order_relaxed);
            }
            const bool solo = solo_.solo;
            const bool changed = judge_solo(now) != solo;
            if (changed || was || (solo_.solo && ++since_scan_ >= kScanEveryTicks)) {
                since_scan_ = 0;
                scan(now);
            }
            last_ns_ = now;
            rebase_frame_clocks();
            return;
        }
        if (!was) solo_ = {};
        if (judge_compilers(now, was) || !was || std::exchange(rescan_, false) || ++since_scan_ >= kScanEveryTicks) {
            since_scan_ = 0;
            scan(now);
        }
        judge(drawn, now);
        last_ns_ = now;
    }

    // Whether a loading game waits for its main thread alone (SoloJudge).
    bool judge_solo(int64_t now) {
        const int tid = g_main_tid.load(std::memory_order_relaxed);
        const int64_t cpu = tid ? thread_cpu_ns(tid) : -1;
        const int64_t before = std::exchange(solo_cpu_, cpu), since = std::exchange(solo_ns_, now);
        if (cpu < 0 || before < 0 || since == 0 || now <= since) return solo_.solo;
        return solo_.tick(static_cast<double>(cpu - before) / static_cast<double>(now - since));
    }

    // Which threads of the game do nothing but compile, and whether that has to spare the phone. True = it changed.
    bool judge_compilers(int64_t now, bool was_playing) {
        const double span = static_cast<double>(now - last_ns_);
        bool changed = false;
        for (int i = 0; i < kCompileSlots; ++i) {
            CompileSlot& s = g_compilers[i];
            if (!s.tid.load(std::memory_order_acquire)) continue;
            const int64_t ns = s.ns.load(std::memory_order_relaxed);
            const double share = was_playing && span > 0.0 ? static_cast<double>(ns - compile_ns_[i]) / span : 0.0;
            compile_ns_[i] = ns;
            const bool before = compile_judge_[i].compiler;
            if (compile_judge_[i].tick(share) == before) continue;
            s.compiler.store(!before, std::memory_order_release);
            changed = true;
        }
        const bool sparing = heat_.sparing;
        const bool limited = g_paced_ns.load(std::memory_order_relaxed) > 0;
        const auto headroom = g_headroom.load(std::memory_order_relaxed);
        heat_.tick(limited, headroom ? headroom() : NAN);
        g_compile_rest.store(heat_.resting, std::memory_order_relaxed);
        return changed || (sparing != heat_.sparing && compilers() > 0);
    }
    static int compilers() {
        int n = 0;
        for (const CompileSlot& s : g_compilers) n += s.compiler.load(std::memory_order_relaxed);
        return n;
    }

    // Which threads are which, and their cores.
    void scan(int64_t now) {
        std::vector<std::string> prefixes;
        {
            std::lock_guard lk(g_mtx);
            prefixes = g_prefixes;
        }
        const int self = gettid();
        const int main_tid = g_main_tid.load(std::memory_order_relaxed);
        const int present_tid = g_present_tid.load(std::memory_order_relaxed);
        const double span = scanned_ns_ ? static_cast<double>(now - scanned_ns_) : 0.0;
        scanned_ns_ = now;
        ++pass_;
        std::vector<ThreadInfo> threads;
        std::vector<QueueInfo> queue;
        for (int tid : list_threads()) {
            if (tid == self || holds_clock(tid)) continue;
            const int64_t cpu = thread_cpu_ns(tid);
            if (cpu < 0) continue;
            auto [it, fresh] = seen_.try_emplace(tid);
            Seen& s = it->second;
            if (cpu < s.cpu_ns) s = Seen{}, fresh = true;  // the number belongs to a new thread now
            s.name = thread_name(tid);  // again each time: threads are named after they start
            ThreadInfo t;
            t.tid = tid;
            t.name = s.name;
            t.share = !fresh && span > 0.0 ? static_cast<double>(cpu - s.cpu_ns) / span : 0.0;
            t.main = tid == main_tid;
            t.presents = tid == present_tid;
            t.app = is_app_thread(tid);
            t.before = s.role;
            t.compiles = is_compile_thread(tid);
            t.unnamed = s.name == g_start_name;
            t.frame_name = s.name.rfind("GameThread", 0) == 0;
            for (const std::string& p : prefixes) t.frame_name |= s.name.rfind(p, 0) == 0;
            for (const auto& c : g_commit_tids) t.commits |= c.load(std::memory_order_relaxed) == tid;
            errno = 0;
            const int nice = getpriority(PRIO_PROCESS, static_cast<id_t>(tid));
            t.low_class = errno == 0 && nice >= 4 && s.name.rfind("mlr-", 0) != 0;  // QoS utility / background
            queue.push_back(queue_info(t, s, nice, span));
            s.cpu_ns = cpu;
            s.pass = pass_;
            threads.push_back(std::move(t));
        }
        for (auto it = seen_.begin(); it != seen_.end();) it = it->second.pass == pass_ ? std::next(it) : seen_.erase(it);
        for (auto& c : g_commit_tids) {  // a slot of an ended thread is free again
            int tid = c.load(std::memory_order_relaxed);
            if (tid && !seen_.count(tid)) c.compare_exchange_strong(tid, 0, std::memory_order_relaxed);
        }
        for (int i = 0; i < kCompileSlots; ++i) {
            CompileSlot& c = g_compilers[i];
            int tid = c.tid.load(std::memory_order_relaxed);
            if (!tid || seen_.count(tid) || thread_cpu_ns(tid) >= 0) continue;  // one that just started lives
            c.compiler.store(false, std::memory_order_relaxed);
            c.ns.store(0, std::memory_order_relaxed);
            compile_judge_[i] = {};
            compile_ns_[i] = 0;
            c.tid.compare_exchange_strong(tid, 0, std::memory_order_release);
        }

        std::vector<Role> roles = assign_roles(threads);
        int busy_frame = 0;
        for (size_t i = 0; i < threads.size(); ++i) {
            const double least = threads[i].before == Role::kFrame ? kFrameStayShare : kFrameShare;
            if (roles[i] == Role::kFrame && threads[i].share >= least) ++busy_frame;
        }
        const CoreMask allowed = get_cores(0);
        const Masks masks = playing_ ? pick_masks(core_classes(), allowed, busy_frame) : Masks{masks_.frame & allowed};
        remember(masks);
        busy_frame_ = busy_frame;
        choose_lead(allowed);
        const CoreMask free = free_cores(allowed, lead_);
        if (free != allowed && !ours(free)) masks_seen_.push_back(free);
        choose_own(threads, roles, allowed);
        order_queue(threads, queue);
        const CoreMask compile = playing_ ? game_compile_cores(core_classes(), allowed, masks.frame, heat_.sparing) : 0;
        // New frame threads are named to the others before they are bound: what they create from now on resets itself.
        int n = 0;
        for (size_t i = 0; i < threads.size(); ++i) {
            if (roles[i] == Role::kFrame) g_frame_tids[n++].store(threads[i].tid, std::memory_order_release);
        }
        while (n < static_cast<int>(kMaxFrameThreads)) g_frame_tids[n++].store(0, std::memory_order_release);

        int moved = 0, refused = 0, err = 0;
        std::string text[4];
        std::map<std::string, int> groups[4];
        for (size_t i = 0; i < threads.size(); ++i) {
            const ThreadInfo& t = threads[i];
            Seen& s = seen_[t.tid];
            const Role role = roles[i];
            CoreMask want = role == Role::kFrame        ? frame_cores(t.tid)
                            : role == Role::kHelper     ? masks.helper
                            : role == Role::kBackground ? (t.compiles ? compile : masks.background)
                                                        : free;
            if (want == 0) want = free;
            if (lead_ && t.tid == lead_tid_) want = lead_;
            const CoreMask cur = get_cores(t.tid);
            // A mask that is neither the process's nor one of ours is a choice of someone else (the shader compile
            // threads): left alone. A free thread with one of ours inherited it.
            if (cur != 0 && cur != want && (cur == allowed || ours(cur) || cur == s.compile)) {
                if (set_cores(t.tid, want)) {
                    ++moved;
                } else if (errno != ESRCH) {
                    ++refused;
                    err = errno;
                }
            }
            s.compile = role == Role::kBackground && t.compiles ? want : 0;
            if (role != Role::kFrame && (s.floor != 0 || (s.role == Role::kFree && cur != allowed && cur != want && ours(cur)))) {
                if (clamp_ == 0) set_clock_floor(t.tid, 0);
                s.floor = 0;
            }
            s.role = role;
            if (role == Role::kFrame) {
                char b[64];
                std::snprintf(b, sizeof(b), "%s%s(%d) %.0f%%%s", text[1].empty() ? "" : ", ", t.name.c_str(), t.tid,
                              t.share * 100.0, t.main ? " main" : t.presents ? " presents" : "");
                text[1] += b;
            } else if (role != Role::kFree) {
                ++groups[static_cast<int>(role)][std::string(name_stem(t.name))];
            }
        }
        apply_floor();
        log_scan(threads, roles, masks, allowed, text[1], groups, moved, refused, err);
        log_compilers(threads, compile ? compile : allowed);
    }

    // ---- Who goes first in the queue for a core (first_in_queue) ----
    static bool queue_order() {
        static const bool s_on = [] {
            const char* const v = std::getenv("MACHLATOR_FRAME_FIRST");
            return !v || *v != '0';
        }();
        return s_on;
    }
    static QueueInfo queue_info(const ThreadInfo& t, Seen& s, int nice, double span) {
        QueueInfo q;
        q.before = s.first;
        q.share = t.share;
        const bool ours = nice == (s.first ? kFirstNice : 0);  // the game has not said anything about it
        q.feeds = ours && (t.main || t.presents || t.commits) && !t.app && !t.compiles && t.name.rfind("mlr-", 0) != 0;
        if (!q.feeds) {
            s.first = s.first && nice == kFirstNice;
            s.waited_ns = -1;
            return q;
        }
        const int64_t waited = thread_waited_ns(t.tid), before = std::exchange(s.waited_ns, waited);
        if (waited >= 0 && before >= 0 && span > 0.0) q.waited = static_cast<double>(waited - before) / span;
        return q;
    }
    void order_queue(const std::vector<ThreadInfo>& threads, const std::vector<QueueInfo>& queue) {
        const std::vector<bool> first = queue_order() && playing_ ? first_in_queue(queue) : std::vector<bool>(queue.size(), false);
        // Named before they get their place, as the frame threads: what they create from now on resets itself.
        size_t n = 0;
        for (size_t i = 0; i < first.size(); ++i) {
            if (first[i]) g_first_tids[n++].store(threads[i].tid, std::memory_order_release);
        }
        while (n < kMaxFirst) g_first_tids[n++].store(0, std::memory_order_release);
        std::string names;
        bool changed = false;
        for (size_t i = 0; i < first.size(); ++i) {
            Seen& s = seen_[threads[i].tid];
            if (first[i] != s.first) {
                if (setpriority(PRIO_PROCESS, static_cast<id_t>(threads[i].tid), first[i] ? kFirstNice : 0) != 0) continue;
                s.first = first[i];
                changed = true;
            }
            if (!s.first) continue;
            char b[80];
            std::snprintf(b, sizeof(b), "%s%s(%d) %.0f%%, had no core %.0f%% of the time", names.empty() ? "" : "; ", threads[i].name.c_str(),
                          threads[i].tid, threads[i].share * 100.0, queue[i].waited * 100.0);
            names += b;
        }
        if (changed && ++first_logs_ <= 40) {
            MLR_LOGI(kTag, "First in the queue for a core (MACHLATOR_FRAME_FIRST): %s", names.empty() ? "none" : names.c_str());
        }
    }

    // ---- A core of its own for the busiest thread of a translated game (own_core) ----
    void choose_own(const std::vector<ThreadInfo>& threads, const std::vector<Role>& roles, CoreMask allowed) {
        own_core_ = 0;
        own_tid_now_ = 0;
        if (!playing_ || !g_translated.load(std::memory_order_relaxed)) return;
        clocks_ = allowed_clocks();
        own_core_ = own_core(core_classes(), clocks_, allowed, own_.on());
        if (!own_core_) return;
        std::vector<BusyThread> busy;
        for (size_t i = 0; i < threads.size(); ++i) {
            const ThreadInfo& t = threads[i];
            if (t.app || t.compiles || t.low_class || (roles[i] != Role::kFree && roles[i] != Role::kFrame)) continue;
            if (t.name.rfind("mlr-", 0) == 0) continue;  // the runtime's own threads have their places
            busy.push_back({t.tid, t.share});
        }
        own_tid_now_ = own_core_thread(busy, own_.on() ? own_tid_ : 0);
    }
    bool judge_own(const BoostInput& in) {
        const bool late = own_.on() || in.period_ms > in.target_ms * BoostController::kMiss;
        const bool wanted = own_core_ && own_tid_now_ && late && in.gpu_ms < in.period_ms * BoostController::kGpuBound;
        const bool was = own_.on();
        const OwnCoreTrial::Event e = own_.tick(wanted, in.period_ms, in.target_ms);
        const int before = own_tid_;
        if (wanted) own_tid_ = own_tid_now_;
        if (!own_.on()) own_tid_ = 0;
        const bool changed = was != own_.on() || before != own_tid_;
        using Event = OwnCoreTrial::Event;
        if ((e != Event::kNone || (changed && own_tid_)) && ++own_logs_ <= 60) {
            const int tid = own_tid_ ? own_tid_ : before;
            char more[96] = "";
            if (e == Event::kKept || e == Event::kWorse) {
                std::snprintf(more, sizeof(more), " (a frame took %.1f ms before, %.1f ms with it)", own_.before_ms(), own_.after_ms());
            }
            MLR_LOGI(kTag, "A core for the busiest thread, %s(%d): %s%s | core %s; the phone allows: %s", thread_name(tid).c_str(), tid,
                     e == Event::kTrial   ? "trying"
                     : e == Event::kKept  ? "KEPT"
                     : e == Event::kWorse ? "the frames got longer, given back for now"
                     : e == Event::kOff   ? "not needed any more"
                                          : "another thread is the busiest now",
                     more, cores_text(own_core_).c_str(), clocks_text(clocks_).c_str());
        }
        return changed;
    }
    static std::string clocks_text(const std::vector<uint64_t>& now) {
        std::string held;
        for (size_t i = 0; i < now.size() && i < core_classes().size(); ++i) {
            char b[64];
            std::snprintf(b, sizeof(b), "%s%s %.2f of %.2f GHz", i ? ", " : "", cores_text(core_classes()[i].cores).c_str(),
                          static_cast<double>(now[i]) * 1e-6, static_cast<double>(core_classes()[i].speed) * 1e-6);
            held += b;
        }
        return held;
    }

    void log_compilers(const std::vector<ThreadInfo>& threads, CoreMask on) {
        std::string names;
        for (const ThreadInfo& t : threads) {
            if (t.compiles) names += (names.empty() ? "" : ", ") + t.name + "(" + std::to_string(t.tid) + ")";
        }
        const std::string key = names.empty() ? names : names + cores_text(on) + (heat_.sparing ? "s" : "");
        if (key == compilers_logged_) return;
        compilers_logged_ = key;
        if (++compiler_logs_ > 40) return;
        if (names.empty()) {
            MLR_LOGI(kTag, "The game's own threads that compile pipelines all the time: none any more");
            return;
        }
        MLR_LOGI(kTag, "The game's own threads that compile pipelines all the time: %s | on cores %s, %s; no frame waits for "
                 "them, so ADPF is not told of them", names.c_str(), cores_text(on).c_str(),
                 !playing_        ? "no frames (loading)"
                 : heat_.sparing  ? "where they need the least energy (a frame limit holds)"
                                  : "beside the frame threads");
    }

    void log_scan(const std::vector<ThreadInfo>& threads, const std::vector<Role>& roles, const Masks& masks,
                  CoreMask allowed, const std::string& frame, std::map<std::string, int>* groups, int moved, int refused,
                  int err) {
        // Once when the frame threads, the cores or the state change; the counts alone are no news.
        std::string key = std::to_string(playing_) + cores_text(masks.frame) + cores_text(masks.background) +
                          cores_text(masks.helper) + cores_text(allowed) + cores_text(lead_);
        for (size_t i = 0; i < threads.size(); ++i) {
            if (roles[i] == Role::kFrame) key += "," + std::to_string(threads[i].tid);
        }
        if (key == logged_ && refused == 0) return;
        logged_ = key;
        if (++logs_ > 40 && logs_ % 32 != 0) return;
        auto names = [](const std::map<std::string, int>& g) {
            std::string s;
            int shown = 0;
            for (const auto& [name, count] : g) {
                if (++shown > 10) {
                    s += ", ...";
                    break;
                }
                s += (s.empty() ? "" : ", ") + (name.empty() ? std::string("?") : name);
                if (count > 1) s += " x" + std::to_string(count);
            }
            return s.empty() ? std::string("none") : s;
        };
        if (!playing_) {
            MLR_LOGI(kTag, "Thread placement: no frames (loading): background work on cores %s again, %d threads moved%s%s",
                     cores_text(free_cores(allowed, lead_)).c_str(), moved,
                     lead_ ? "; the main thread is all it waits for and has for itself core " : "",
                     lead_ ? cores_text(lead_).c_str() : "");
            return;
        }
        MLR_LOGI(kTag, "Thread placement: frame threads on cores %s: %s | app threads on %s: %s | background work on %s: "
                 "%s | everything else (job workers) on %s | %d of %zu threads moved%s%s (line #%u)",
                 masks.frame ? cores_text(masks.frame).c_str() : "any", frame.empty() ? "none found" : frame.c_str(),
                 masks.helper ? cores_text(masks.helper).c_str() : "any", names(groups[2]).c_str(),
                 masks.background ? cores_text(masks.background).c_str() : "any", names(groups[3]).c_str(),
                 cores_text(free_cores(allowed, lead_)).c_str(), moved, threads.size(), refused ? ", REFUSED for some: " : "",
                 refused ? std::strerror(err) : "", logs_);
    }

    // ---- The busiest frame thread, alone on the fastest cores while the clock is raised (lead_cores) ----
    CoreMask frame_cores(int tid) const {
        if (!lead_) return masks_.frame;
        return tid == lead_tid_ ? lead_ : masks_.frame & ~lead_;
    }

    // Decides, binds nothing. True = it changed. Given once, it stays until the clock is lowered again: the limit of the
    // other cores comes and goes every few seconds.
    bool choose_lead(CoreMask allowed) {
        CoreMask cores = 0;
        int tid = 0;
        if (!playing_ && solo_.solo) {
            tid = g_main_tid.load(std::memory_order_relaxed);
            clocks_ = allowed_clocks();
            cores = tid == lead_tid_ && lead_ ? lead_ & allowed : lead_cores(core_classes(), clocks_, allowed, 1);
        }
        if (playing_ && own_tid_ && (own_core_ & allowed) && thread_cpu_ns(own_tid_) >= 0) {
            tid = own_tid_;
            cores = own_core_ & allowed;
        } else if (playing_ && boost_.active() && masks_.frame) {
            tid = lead_tid_ && thread_cpu_ns(lead_tid_) >= 0 ? lead_tid_ : busiest_;
            const bool frame = std::any_of(std::begin(g_frame_tids), std::end(g_frame_tids),
                                           [&](const auto& s) { return s.load(std::memory_order_relaxed) == tid; });
            if (!tid || !frame) {
                tid = 0;
            } else if (lead_ && (lead_ & masks_.frame) == lead_ && (masks_.frame & ~lead_)) {
                cores = lead_;
            } else {
                clocks_ = allowed_clocks();
                cores = lead_cores(core_classes(), clocks_, masks_.frame, busy_frame_);
            }
        }
        if (!cores) tid = 0;
        if (tid == lead_tid_ && cores == lead_) return false;
        lead_tid_ = tid;
        lead_ = cores;
        g_lead_tid.store(tid, std::memory_order_release);  // before it is bound, as the frame threads are named
        for (CoreMask m : {lead_, masks_.frame & ~lead_}) {
            if (m && !ours(m)) masks_seen_.push_back(m);
        }
        return true;
    }

    // After the clock went up or down, between two scans.
    void apply_lead() {
        if (!choose_lead(get_cores(0))) return;
        rescan_ = true;  // the threads left to the system have to make room, or may come back
        for (auto& slot : g_frame_tids) {
            const int tid = slot.load(std::memory_order_relaxed);
            const CoreMask want = tid ? frame_cores(tid) : 0;
            const CoreMask cur = want ? get_cores(tid) : 0;
            if (cur && cur != want && ours(cur)) set_cores(tid, want);
        }
        if (++lead_logs_ > 40) return;
        if (!lead_) {
            MLR_LOGI(kTag, "Frame threads: together on cores %s again", cores_text(masks_.frame).c_str());
            return;
        }
        const std::string held = clocks_text(clocks_);
        MLR_LOGI(kTag, "Frame threads: the busiest one, %s(%d), alone on cores %s, the others on %s; the phone allows now: %s",
                 thread_name(lead_tid_).c_str(), lead_tid_, cores_text(lead_).c_str(),
                 cores_text(masks_.frame & ~lead_).c_str(), held.c_str());
    }

    bool ours(CoreMask m) const { return std::find(masks_seen_.begin(), masks_seen_.end(), m) != masks_seen_.end(); }
    void remember(const Masks& m) {
        for (CoreMask c : {m.frame, m.helper, m.background}) {
            if (c != 0 && !ours(c)) masks_seen_.push_back(c);
        }
        masks_ = m;
    }

    // One second of frames: does a higher clock help?
    void judge(uint64_t drawn, int64_t now) {
        const int64_t last_present = g_last_present_ns.load(std::memory_order_relaxed);
        const uint64_t gpu_total = g_gpu_total_ns.load(std::memory_order_relaxed);
        const int64_t span = last_present - judged_present_ns_;
        const uint64_t gpu = gpu_total - judged_gpu_ns_;
        const bool first = judged_present_ns_ == 0;
        judged_present_ns_ = last_present;
        judged_gpu_ns_ = gpu_total;
        const uint64_t starved_total = g_starved_ns.load(std::memory_order_relaxed);
        const uint64_t starved = starved_total - judged_starved_ns_;
        judged_starved_ns_ = starved_total;
        timespec all{};
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &all);
        const int64_t all_total = static_cast<int64_t>(all.tv_sec) * 1'000'000'000 + all.tv_nsec - held_cpu_ns();
        const int64_t all_cpu = all_total - judged_all_ns_;
        judged_all_ns_ = all_total;
        double cpu = 0.0;
        for (auto& slot : g_frame_tids) {
            const int tid = slot.load(std::memory_order_relaxed);
            if (!tid) continue;
            const int64_t v = thread_cpu_ns(tid);
            auto& last = frame_cpu_[tid];
            if (v >= 0 && last > 0 && v >= last && static_cast<double>(v - last) > cpu) {
                cpu = static_cast<double>(v - last);
                busiest_ = tid;
            }
            last = std::max<int64_t>(v, 0);
        }
        if (first || drawn == 0 || span <= 0) return;
        const int64_t paced = g_paced_ns.load(std::memory_order_relaxed);
        const int64_t target = std::max(paced, g_tick_ns.load(std::memory_order_relaxed));
        const double n = static_cast<double>(drawn) * 1e6;
        BoostInput in;
        in.period_ms = static_cast<double>(span) / n;
        in.target_ms = static_cast<double>(target) / 1e6;
        in.gpu_ms = static_cast<double>(gpu) / n;
        in.cpu_ms = cpu / n;
        in.all_cpu_ms = static_cast<double>(all_cpu) / n;
        const auto headroom = g_headroom.load(std::memory_order_relaxed);
        const float heat = headroom ? headroom() : NAN;
        if (starved_on()) in.starved_ms = static_cast<double>(starved) / n;
        in.hold = starved_mode() == 2;
        const bool for_gpu = boost_.starving() || (!boost_.active() && in.starved_ms >= BoostController::kStarved);
        const float too_hot = for_gpu && in.hold ? kHotHold : paced > 0 ? kHotLimited : kHotHeadroom;
        in.hot = !std::isnan(heat) && heat >= too_hot;
        const BoostController::Event e = boost_.tick(in);
        if (clamp_ != 0 && hold_clock_on()) {
            const ClockHold::Event h = held_.tick(boost_.level(), boost_.trying(), in);
            if (h != ClockHold::Event::kNone && ++hold_proofs_ <= 40) {
                MLR_LOGI(kTag, "Clock held up: %s | off and on in turn, %d times %d s each: a frame took %.1f ms without it, %.1f ms with it",
                         h == ClockHold::Event::kKept ? "KEPT, it makes the frames shorter" : "no gain, given up for now",
                         ClockHold::kTurns, ClockHold::kTurn, held_.without_ms(), held_.with_ms());
            }
        }
        g_target_ns.store(target, std::memory_order_relaxed);
        if (judge_own(in)) rescan_ = true;  // it need not be a frame thread, and the others make room
        apply_floor();
        apply_lead();
        hold_clock();
        log_boost(e, in, heat);
        (void)now;
    }

    void log_boost(BoostController::Event e, const BoostInput& in, float heat) {
        using Event = BoostController::Event;
        if (e == Event::kNone) return;
        if (++boost_logs_ > 80 && boost_logs_ % 32 != 0) return;
        const char* what = e == Event::kTrial     ? "trying full clock for the frame threads"
                           : e == Event::kKept    ? "KEPT, the frames got shorter"
                           : e == Event::kNoGain  ? "no gain, given up for now"
                           : e == Event::kLowered ? "the game keeps its rate, one step down"
                           : e == Event::kRaised  ? "missed frames again, full clock"
                           : e == Event::kHot     ? "off, the phone is hot"
                           : e == Event::kStarved ? "raised, the GPU waits for the CPU"
                           : e == Event::kNewTarget ? "off, the frame limit changed"
                                                  : "off, not needed";
        char more[96] = "";
        if (e == Event::kKept || e == Event::kNoGain) {
            std::snprintf(more, sizeof(more), " (a frame took %.1f ms before, %.1f ms with it)", boost_.before_ms(),
                          boost_.after_ms());
        }
        MLR_LOGI(kTag, "Frame clock: %s%s | level %d of %d%s | this second: a frame every %.1f ms, target %.1f ms, GPU "
                 "%.1f ms (%.1f ms idle for want of work), busiest frame thread %.1f ms of CPU, all threads %.1f, thermal headroom %.2f "
                 "(line #%u)", what, more,
                 boost_.level(), BoostController::kFull, clamp_ == 0 ? "" : ", through ADPF only", in.period_ms,
                 in.target_ms, in.gpu_ms, in.starved_ms, in.cpu_ms, in.all_cpu_ms, static_cast<double>(heat), boost_logs_);
    }

    // The controller's level on the frame threads that do not have it yet.
    void apply_floor() {
        g_boosting.store(boost_.active(), std::memory_order_relaxed);
        g_boost_level.store(boost_.level(), std::memory_order_relaxed);
        if (clamp_ != 0) return;
        const int level = boost_.level();
        for (auto& slot : g_frame_tids) {
            const int tid = slot.load(std::memory_order_relaxed);
            auto it = tid ? seen_.find(tid) : seen_.end();
            if (it == seen_.end() || it->second.floor == level) continue;
            const int err = set_clock_floor(tid, level);
            if (err == 0) {
                it->second.floor = level;
            } else if (err != ESRCH) {
                MLR_LOGW(kTag, "Frame clock: sched_setattr('%s' %d, level %d) failed: %s; ADPF only from now on",
                         it->second.name.c_str(), tid, level, std::strerror(err));
                clamp_ = err;
                return;
            }
        }
    }

    // The clock of the frame's cores, held up from outside where no floor can be asked for (ClockHold).
    void hold_clock() {
        HoldCores want;
        if (held_.lead) want = hold_cores(core_classes(), get_cores(0), masks_.frame, lead_);
        if (!held_.others) want.others = -1;
        const int level = held_.lead ? boost_.level() : 0;
        const bool changed = !(want == holding_) || level != hold_level_;
        const double lead_ghz = changed || hold_look_ ? core_ghz(want.lead) : 0.0;
        const double others_ghz = changed || hold_look_ ? core_ghz(want.others) : 0.0;
        holders_[0].set(want.lead, level);
        holders_[1].set(want.others, level);
        if (changed) {
            const bool began = holding_.lead < 0 && want.lead >= 0;
            holding_ = want;
            hold_level_ = level;
            hold_look_ = want.lead >= 0 ? 3 : 0;
            if (++hold_logs_ > 60) return;
            if (want.lead < 0) {
                MLR_LOGI(kTag, "Clock held up (MACHLATOR_HOLD_CLOCK): no more");
                return;
            }
            MLR_LOGI(kTag, "Clock held up (MACHLATOR_HOLD_CLOCK): the idle time of %s is filled, level %d of %d%s; the phone allows: %s",
                     held_text(want, lead_ghz, others_ghz).c_str(), level, BoostController::kFull, began ? "" : " (changed)",
                     clocks_text(allowed_clocks()).c_str());
        } else if (hold_look_ && --hold_look_ == 0 && hold_logs_ <= 60) {
            const int no = holders_[0].refused() ? holders_[0].refused() : holders_[1].refused();
            MLR_LOGI(kTag, "Clock held up: three seconds later %s%s%s", held_text(want, lead_ghz, others_ghz).c_str(),
                     no ? " | REFUSED: " : "", no ? std::strerror(no) : "");
        }
    }
    static std::string held_text(const HoldCores& c, double lead_ghz, double others_ghz) {
        char b[96];
        const int n = std::snprintf(b, sizeof(b), "core %d (now %.2f GHz)", c.lead, lead_ghz);
        if (c.others >= 0) std::snprintf(b + n, sizeof(b) - static_cast<size_t>(n), " and core %d (now %.2f GHz)", c.others, others_ghz);
        return b;
    }

    void rebase_frame_clocks() {
        frame_cpu_.clear();
        judged_present_ns_ = 0;
    }

    int clamp_;  // probe_clock_floor: 0 = the clock floor works
    int busiest_ = 0;      // the frame thread with the most CPU time in the last second
    int busy_frame_ = 0;   // how many of them the last scan found busy
    int lead_tid_ = 0;     // the one that has cores of its own now
    CoreMask lead_ = 0;    // those cores
    std::vector<uint64_t> clocks_;  // what the system allowed when they were given
    OwnCoreTrial own_;
    CoreMask own_core_ = 0;    // the core there is for it at the last scan
    int own_tid_now_ = 0;      // the thread it would be for, by the last scan
    int own_tid_ = 0;          // the thread that has it
    uint32_t own_logs_ = 0, first_logs_ = 0;
    uint32_t lead_logs_ = 0;
    bool rescan_ = false;
    SoloJudge solo_;
    int64_t solo_cpu_ = -1, solo_ns_ = 0;  // the main thread's time at the last look of a loading game
    bool playing_ = false;
    int steady_ = 0, since_scan_ = 0;
    uint64_t last_frames_ = 0;
    int64_t last_ns_ = 0, scanned_ns_ = 0;
    uint32_t pass_ = 0, logs_ = 0, boost_logs_ = 0;
    std::string logged_;
    std::unordered_map<int, Seen> seen_;
    std::unordered_map<int, int64_t> frame_cpu_;
    Masks masks_;
    std::vector<CoreMask> masks_seen_;
    BoostController boost_;
    ClockHold held_;
    uint32_t hold_proofs_ = 0;
    ClockHolder holders_[2];
    HoldCores holding_;  // what they were told last
    int hold_level_ = 0, hold_look_ = 0;
    uint32_t hold_logs_ = 0;
    HeatJudge heat_;
    CompileJudge compile_judge_[kCompileSlots];
    int64_t compile_ns_[kCompileSlots] = {};
    std::string compilers_logged_;
    uint32_t compiler_logs_ = 0;
    int64_t judged_present_ns_ = 0;
    uint64_t judged_gpu_ns_ = 0;
    uint64_t judged_starved_ns_ = 0;
    int64_t judged_all_ns_ = 0;
};

}  // namespace

void set_enabled(bool on) { g_enabled.store(on, std::memory_order_relaxed); }
void set_translated() { g_translated.store(true, std::memory_order_relaxed); }

int main_tid() noexcept { return g_main_tid.load(std::memory_order_relaxed); }
void note_main_thread() { g_main_tid.store(gettid(), std::memory_order_relaxed); }

void start() {
    static std::atomic<bool> s_started{false};
    if (s_started.exchange(true)) return;
    note_main_thread();
    if (!g_enabled.load(std::memory_order_relaxed)) {
        MLR_LOGI(kTag, "Thread placement: OFF (launcher Debug switch): the system places the game's threads, as before "
                 "0.3.72");
        return;
    }
    const int self = gettid();
    g_start_name = thread_name(self);
    for (int tid : list_threads()) {
        if (tid != self && thread_name(tid).rfind("mlr-", 0) != 0) g_app_tids.push_back(tid);
    }
    std::sort(g_app_tids.begin(), g_app_tids.end());
    g_app_tids_ready.store(true, std::memory_order_release);
    const int clamp = probe_clock_floor();  // here: nothing of the game's or the GPU driver's runs yet
    std::thread([clamp] {
        static Placer placer(clamp);
        placer.run();
    }).detach();
}

void set_thermal_source(float (*headroom)()) { g_headroom.store(headroom, std::memory_order_relaxed); }

void add_frame_prefix(const char* prefix) {
    if (!prefix || !*prefix) return;
    std::lock_guard lk(g_mtx);
    const std::string p = std::string(prefix).substr(0, 15);  // what the kernel keeps of a name
    if (std::find(g_prefixes.begin(), g_prefixes.end(), p) == g_prefixes.end()) g_prefixes.push_back(p);
}

void set_frame_tick_ns(int64_t ns) {
    if (ns < 2'000'000 || ns > 200'000'000) return;
    constexpr int64_t k60 = 17'000'000;  // a 60 Hz tick and a little
    g_tick_ns.store(ns * std::max<int64_t>(1, k60 / ns), std::memory_order_relaxed);
}

void note_commit() noexcept {
    if (t_commit_noted) return;
    t_commit_noted = true;
    const int tid = gettid();
    for (auto& slot : g_commit_tids) {
        int cur = slot.load(std::memory_order_relaxed);
        if (cur == tid) return;
        if (cur == 0 && slot.compare_exchange_strong(cur, tid, std::memory_order_relaxed)) return;
    }
}

void compiled(int64_t ns) noexcept {
    if (ns <= 0) return;
    if (!t_compiler) {
        const int tid = gettid();
        for (CompileSlot& s : g_compilers) {
            int cur = 0;
            if (!s.tid.compare_exchange_strong(cur, tid, std::memory_order_acq_rel)) continue;
            t_compiler = &s;
            break;
        }
        if (!t_compiler) return;
    }
    t_compiler->ns.fetch_add(ns, std::memory_order_relaxed);
    if (!g_compile_rest.load(std::memory_order_relaxed) || !t_compiler->compiler.load(std::memory_order_relaxed)) return;
    if (ns < 2'000'000) return;  // the cache had it: no heat
    std::this_thread::sleep_for(std::chrono::nanoseconds(std::min<int64_t>(ns / 2, 400'000'000)));
}

bool is_compile_thread(int tid) noexcept {
    for (const CompileSlot& s : g_compilers) {
        if (s.tid.load(std::memory_order_acquire) == tid) return s.compiler.load(std::memory_order_acquire);
    }
    return false;
}

void note_present(int64_t now_ns, uint64_t gpu_busy_total_ns, int64_t paced_period_ns, int tid) noexcept {
    g_present_tid.store(tid ? tid : gettid(), std::memory_order_relaxed);
    g_gpu_total_ns.store(gpu_busy_total_ns, std::memory_order_relaxed);
    g_paced_ns.store(paced_period_ns, std::memory_order_relaxed);
    g_last_present_ns.store(now_ns, std::memory_order_relaxed);
    g_frames.fetch_add(1, std::memory_order_relaxed);
}

void note_gpu_starved(int64_t ns) noexcept { g_starved_ns.fetch_add(static_cast<uint64_t>(ns), std::memory_order_relaxed); }

void cores_changed() noexcept {
    if (!g_running.load(std::memory_order_acquire)) return;
    {
        std::lock_guard lk(g_mtx);
        g_poked = true;
    }
    g_cv.notify_one();
}

bool boosting() noexcept { return g_boosting.load(std::memory_order_relaxed); }
int boost_level() noexcept { return g_boost_level.load(std::memory_order_relaxed); }
int64_t target_ns() noexcept { return g_target_ns.load(std::memory_order_relaxed); }

bool is_app_thread(int tid) noexcept {
    return g_app_tids_ready.load(std::memory_order_acquire) &&
           std::binary_search(g_app_tids.begin(), g_app_tids.end(), tid);
}

int64_t held_cpu_ns() noexcept {
    int64_t sum = 0;
    for (const auto& slot : g_hold_tids) {
        if (const int tid = slot.load(std::memory_order_acquire)) sum += std::max<int64_t>(0, thread_cpu_ns(tid));
    }
    return sum;
}

bool is_frame_thread(int tid) noexcept {
    for (const auto& slot : g_frame_tids) {
        if (slot.load(std::memory_order_acquire) == tid) return true;
    }
    return tid != 0 && g_lead_tid.load(std::memory_order_acquire) == tid;
}

bool goes_first(int tid) noexcept {
    for (const auto& slot : g_first_tids) {
        if (tid != 0 && slot.load(std::memory_order_acquire) == tid) return true;
    }
    return false;
}

void reset_new_thread() noexcept {
    if (!g_running.load(std::memory_order_acquire)) return;
    if (getpriority(PRIO_PROCESS, 0) == kFirstNice) setpriority(PRIO_PROCESS, 0, 0);
    const CoreMask allowed = get_cores(device::cpu_mask_reference());
    if (allowed != 0 && get_cores(0) != allowed) set_cores(0, allowed);
    if (g_clamp_ok.load(std::memory_order_acquire) && g_boosting.load(std::memory_order_relaxed)) set_clock_floor(0, 0);
}

}  // namespace machlator::darwin::placement
