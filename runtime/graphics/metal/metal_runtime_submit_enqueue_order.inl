// metal_runtime.cpp, part: -[MTLCommandBuffer enqueue] and the order it fixes.
// Included by metal_runtime_submit_completion.inl inside metal_runtime.cpp's anonymous namespace: one translation unit
// (docs/runtime-audit.md, phase 5). With stand-ins for the rest: tests/test_metal_logic/enqueue_order_test.cpp.

// -[MTLCommandBuffer enqueue] fixes the buffer's place in its queue before it is committed; a buffer that was never
// enqueued takes its place when it is committed. Metal runs the buffers in that order, so one that is committed while
// an earlier-enqueued buffer is still being encoded does not start before that one was committed too.
//
// Up to 0.3.56 the order of -commit was the order of execution here, and a commit out of the enqueued order was only
// logged ("no game seen so far does it"). Valheim (Unity 6000.0.85, log 20261213_121609) does it all the time: ten
// such lines in the first seconds, the log's limit. Unity needs the order: work a draw of the frame depends on, which
// it cannot encode into the frame's own buffer while a render pass is open there (the compute kernel of a
// tessellated draw, which writes the control points and factors that draw reads), goes into a buffer enqueued
// ahead of the frame's; with the commit order that work ran after the draws that read its results.
//
// Now a buffer committed too early is held (retained, its recording untouched) and submitted right after the buffer
// it waits for, on the thread that commits that one. What cannot be waited for is not, and goes out of its order:
//   * a held present that -nextDrawable misses: a Mac has three drawables to hand out before a present must have
//     happened, a swapchain here may have one. Only when no image came for a while (let_present_go, Patience);
//   * a buffer the game waits for (-waitUntilCompleted / -waitUntilScheduled) whose turn does not come in kTurnNs;
//   * one held for kHoldLimitNs: a game that never commits or releases an enqueued buffer would hang a Mac. Here it costs
//     a late frame and a log line, once: what stood in the way holds nothing back after that.
// The order among buffers that were never enqueued and are committed from different threads at the same moment stays
// what it was: whoever reaches the submission lock first.
//
// Up to 0.6.72 every -nextDrawable let all held buffers go at once, image or not, and so did a wait. Rise of the Tomb
// Raider (log 20261230_221255, frame probe f3419) enqueues a frame's buffers from one thread, encodes them on several and
// asks for the next drawable meanwhile: 937 of 4096 held buffers ran ahead of their turn in 90 s. In that frame the
// lighting passes ran in front of the depth pass they read, and the picture came out white.
bool cb_commit_now(MlrMTLCommandBuffer* cb);  // metal_runtime_submit_commit.inl
namespace enqueue_order {
constexpr int64_t kHoldLimitNs = 1'000'000'000;
constexpr int64_t kTurnNs = 100'000'000;
// How long -nextDrawable goes without an image before it lets held presents go. A thread that asks for a drawable before it
// commits the buffer in front of the held present would wait that long for every frame, so the time gets shorter as long as
// each request needs it; every 64th tries the whole of it again.
struct Patience {
    static constexpr int64_t kFullNs = 100'000'000;
    std::atomic<uint32_t> run{0};  // requests in a row that had to let something go
    int64_t ns() const {
        const uint32_t r = run.load(std::memory_order_relaxed);
        return r % 64 == 0 ? kFullNs : kFullNs >> std::min(r, 6u);
    }
    void needed() { run.fetch_add(1, std::memory_order_relaxed); }
    void not_needed() { run.store(0, std::memory_order_relaxed); }
};
Patience g_patience;
struct Held {
    MlrMTLCommandBuffer* cb;
    const void* queue;    // the order is that of one MTLCommandQueue
    int64_t since;
    bool presents;
    bool forced = false;  // no longer waits: the game waits for it, or it was held too long
};
std::mutex g_mtx;
std::condition_variable g_cv;  // g_held changed
uint64_t g_next MLR_GUARDED_BY(g_mtx) = 1;
// Enqueued by the game and not numbered for submission yet (still being encoded, held, or in its commit).
std::map<uint64_t, const MlrMTLCommandBuffer*> g_waiting MLR_GUARDED_BY(g_mtx);
std::map<uint64_t, Held> g_held;  // committed, waiting for an earlier one; retained (all four under g_mtx)
bool g_draining = false;          // a thread is submitting held buffers
bool g_watchdog = false;
// Whether a buffer of `queue` enqueued before `serial` is still not numbered for submission (g_mtx held).
const MlrMTLCommandBuffer* waiting_before(const void* queue, uint64_t serial) MLR_REQUIRES(g_mtx) {
    for (const auto& [s, w] : g_waiting) {
        if (s >= serial) break;
        if (w->queue == queue) return w;
    }
    return nullptr;
}
std::atomic<uint32_t> g_used{0};
std::atomic<uint64_t> g_stat_held{0}, g_stat_forced{0}, g_stat_hold_max_ns{0};
std::atomic<uint32_t> g_given_up{0};  // buffers that stood in the way for kHoldLimitNs

void note(MlrMTLCommandBuffer* cb) {
    if (!cb || cb->committed.load(std::memory_order_acquire)) return;
    std::lock_guard lock(g_mtx);
    if (cb->enqueue_serial != 0) return;
    cb->enqueue_serial = g_next++;
    g_waiting.emplace(cb->enqueue_serial, cb);
    // -status says Enqueued from here on (up to 0.3.90 it stayed NotEnqueued until the commit). MoltenVK hands a
    // command buffer it encoded ahead to its submission with -enqueue and then commits it by itself if it is still
    // NotEnqueued (a buffer nobody submitted); it was committed there, before the submission had added the completion
    // handler that signals the game's fence: Path of Exile waited for that fence for ever (log 20261214_150236).
    uint32_t not_enqueued = 0;
    cb->status.compare_exchange_strong(not_enqueued, 1, std::memory_order_acq_rel);  // MTLCommandBufferStatusEnqueued
    if (g_used.exchange(1, std::memory_order_acq_rel) == 0) MLR_LOGI(kTag, "-[MTLCommandBuffer enqueue] is used by the game");
}
void forget(MlrMTLCommandBuffer* cb) {
    if (g_used.load(std::memory_order_acquire) == 0) return;
    std::lock_guard lock(g_mtx);
    // A buffer that dies without a commit frees those behind it: they go at the next commit, or with the watchdog.
    if (cb->enqueue_serial != 0) g_waiting.erase(cb->enqueue_serial);
}
// At the buffer's submission number (g_submit_mtx held): it no longer holds anything back.
void on_commit(MlrMTLCommandBuffer* cb) {
    if (g_used.load(std::memory_order_acquire) == 0) return;
    std::lock_guard lock(g_mtx);
    if (cb->enqueue_serial != 0) g_waiting.erase(cb->enqueue_serial);
}

// Submits the held buffers that wait for nothing any more, in their order. One thread at a time; another caller
// leaves at once, and the one at work looks again after every buffer.
void release_ready() {
    if (g_used.load(std::memory_order_acquire) == 0) return;
    {
        std::lock_guard lock(g_mtx);
        if (g_draining || g_held.empty()) return;
        g_draining = true;
    }
    for (;;) {
        MlrMTLCommandBuffer* cb = nullptr;
        uint64_t serial = 0;
        int64_t since = 0;
        bool forced = false;
        {
            std::lock_guard lock(g_mtx);
            // The first of each queue's held buffers may go once nothing enqueued before it is left; it stays in
            // g_held while it is submitted, so that a commit behind it is held until it has its number.
            const void* blocked[8];
            uint32_t n_blocked = 0;
            for (const auto& [s, h] : g_held) {
                if (std::find(blocked, blocked + n_blocked, h.queue) != blocked + n_blocked) continue;
                if (h.forced || !waiting_before(h.queue, s)) {
                    cb = h.cb;
                    serial = s;
                    since = h.since;
                    forced = h.forced;
                    break;
                }
                if (n_blocked == 8) break;
                blocked[n_blocked++] = h.queue;
            }
            if (!cb) {
                g_draining = false;
                return;
            }
        }
        const uint64_t waited = static_cast<uint64_t>(mono_now_ns() - since);
        uint64_t mx = g_stat_hold_max_ns.load(std::memory_order_relaxed);
        while (waited > mx && !g_stat_hold_max_ns.compare_exchange_weak(mx, waited, std::memory_order_relaxed)) {
        }
        if (forced) {
            const uint64_t n = g_stat_forced.fetch_add(1, std::memory_order_relaxed) + 1;
            if (n <= 8 || (n & (n - 1)) == 0) {
                MLR_LOGW(kTag, "Command buffer %p submitted ahead of a buffer enqueued before it (#%llu): it could not wait "
                         "any longer, held %.0f ms; it runs first here, last on a Mac", static_cast<void*>(cb),
                         static_cast<unsigned long long>(n), static_cast<double>(waited) / 1e6);
            }
        }
        cb_commit_now(cb);
        {
            std::lock_guard lock(g_mtx);
            g_held.erase(serial);
        }
        g_cv.notify_all();
        objc::release_object(cb);
    }
}

// Held buffers that have waited kHoldLimitNs are submitted from here.
void watchdog_main() {
    pthread_setname_np(pthread_self(), "mlr-cb-order");
    for (;;) {
        {
            UniqueLock lock(g_mtx);
            g_cv.wait(lock.std_lock(), [] { return !g_held.empty(); });
            const uint64_t oldest = g_held.begin()->first;
            // A game that leaves one buffer after the other behind: not a second for each.
            const int64_t limit = g_given_up.load(std::memory_order_relaxed) < 4 ? kHoldLimitNs : kTurnNs;
            const auto until = std::chrono::steady_clock::now() + std::chrono::nanoseconds(limit);
            if (g_cv.wait_until(lock.std_lock(), until, [oldest] { return g_held.empty() || g_held.begin()->first != oldest; })) {
                continue;
            }
            // What the oldest waits for is not coming: it holds nothing back any more. A commit of it goes at once.
            const void* queue = g_held.begin()->second.queue;
            for (auto it = g_waiting.begin(); it != g_waiting.end() && it->first < oldest;) {
                if (it->second->queue != queue) {
                    ++it;
                    continue;
                }
                const uint32_t n = g_given_up.fetch_add(1, std::memory_order_relaxed) + 1;
                if (n <= 8 || (n & (n - 1)) == 0) {
                    MLR_LOGW(kTag, "Command buffer %p was enqueued and is not committed: it holds back the ones behind it no "
                             "longer, after %lld ms (x%u)", static_cast<const void*>(it->second),
                             static_cast<long long>(limit / 1'000'000), n);
                }
                it = g_waiting.erase(it);
            }
            // Its turn has come, unless it stands behind a buffer another thread is submitting right now.
        }
        release_ready();
        // When another thread is submitting them, it looks again after the one it is at.
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

// -commit: true when the buffer has to wait for an earlier one (it is retained and submitted later, see above).
bool hold(MlrMTLCommandBuffer* cb) {
    if (g_used.load(std::memory_order_acquire) == 0) return false;
    const MlrMTLCommandBuffer* earlier = nullptr;
    uint64_t n = 0;
    {
        std::lock_guard lock(g_mtx);
        if (cb->enqueue_serial == 0) cb->enqueue_serial = g_next++;  // not enqueued: its place is behind all that are
        const uint64_t serial = cb->enqueue_serial;
        earlier = waiting_before(cb->queue, serial);
        for (auto it = g_held.begin(); !earlier && it != g_held.end() && it->first < serial; ++it) {
            if (it->second.queue == cb->queue) earlier = it->second.cb;
        }
        if (!earlier) return false;
        objc::retain_object(cb);  // the game may drop its reference right after -commit
        g_held.emplace(serial, Held{cb, cb->queue, mono_now_ns(), cb->pending_present != nullptr});
        n = g_stat_held.fetch_add(1, std::memory_order_relaxed) + 1;
        if (!g_watchdog) {
            g_watchdog = true;
            std::thread(watchdog_main).detach();
        }
    }
    g_cv.notify_all();
    if (n <= 6 || (n & (n - 1)) == 0) {
        MLR_LOGI(kTag, "Command buffer %p committed while %p, enqueued before it, is not submitted yet: held until that "
                 "one is (Metal runs them in the enqueued order); #%llu, longest wait so far %.1f ms, %llu not waited "
                 "out", static_cast<void*>(cb), static_cast<const void*>(earlier), static_cast<unsigned long long>(n),
                 static_cast<double>(g_stat_hold_max_ns.load(std::memory_order_relaxed)) / 1e6,
                 static_cast<unsigned long long>(g_stat_forced.load(std::memory_order_relaxed)));
    }
    return true;
}

// -nextDrawable has had no image for `waited_ns`: a held present may be what frees one. True: something was let go.
bool let_present_go(int64_t waited_ns) {
    if (g_used.load(std::memory_order_acquire) == 0 || waited_ns < g_patience.ns()) return false;
    {
        std::lock_guard lock(g_mtx);
        // Without a present of its own it may still be the one: the game can show a drawable from a scheduled handler.
        bool any = false;
        for (const auto& [s, h] : g_held) any |= !h.forced && (h.presents || waited_ns >= Patience::kFullNs);
        if (!any) return false;
        for (auto& [s, h] : g_held) h.forced = true;
    }
    release_ready();  // when another thread is submitting them, it sees the marks before it leaves
    return true;
}

// -nextDrawable has its image. `let_go`: only after a held present went out of its order.
void got_image(bool let_go) {
    if (g_used.load(std::memory_order_relaxed) == 0) return;
    if (let_go) g_patience.needed();
    else g_patience.not_needed();
}

// The game waits for this buffer: if it is held, it gets kTurnNs for its turn to come; then it and those in front of it are
// submitted. `at_once`: a completion handler waits, and what the turn needs may be behind that one.
void release_for(MlrMTLCommandBuffer* cb, bool at_once) {
    if (!cb || g_used.load(std::memory_order_acquire) == 0) return;
    const auto turn = std::chrono::steady_clock::now() + std::chrono::nanoseconds(at_once ? 0 : kTurnNs);
    for (;;) {
        {
            UniqueLock lock(g_mtx);
            const auto held = [cb]() MLR_NO_THREAD_SAFETY_ANALYSIS {
                const auto it = cb->enqueue_serial ? g_held.find(cb->enqueue_serial) : g_held.end();
                return it != g_held.end() && it->second.cb == cb;
            };
            if (!held() || g_cv.wait_until(lock.std_lock(), turn, [&held] { return !held(); })) return;
            for (auto& [s, h] : g_held) {
                if (s <= cb->enqueue_serial && h.queue == cb->queue) h.forced = true;
            }
            if (g_draining) {  // another thread submits them: until this one is out of the list
                g_cv.wait_for(lock.std_lock(), std::chrono::milliseconds(5));
                continue;
            }
        }
        release_ready();
    }
}
}  // namespace enqueue_order
