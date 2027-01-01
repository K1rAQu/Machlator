// -[MTLCommandBuffer enqueue]: the order of the submissions, and what may go out of it
// (metal_runtime_submit_enqueue_order.inl) with its real threads and locks; the rest of the Metal runtime is what this
// file declares. Built and run by run_metal_logic_test.py.

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <pthread.h>

#include "core/thread_annotations.hpp"

static std::atomic<int> g_failed{0};
#define CHECK(x) \
    do { \
        if (!(x)) { \
            std::printf("FAILED %s:%d  %s\n", __FILE__, __LINE__, #x); \
            ++g_failed; \
        } \
    } while (0)

static std::mutex g_log_mtx;
static std::string g_log;
__attribute__((format(printf, 2, 3))) static void log_line(const char*, const char* fmt, ...) {
    char text[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    std::lock_guard lock(g_log_mtx);
    g_log += text;
    g_log += '\n';
}
#define MLR_LOGI(...) log_line(__VA_ARGS__)
#define MLR_LOGW(...) log_line(__VA_ARGS__)

namespace machlator::objc {
struct ObjcObject { std::atomic<int> refs{1}; };
void retain_object(ObjcObject* o) { o->refs.fetch_add(1); }
void release_object(ObjcObject* o);
}  // namespace machlator::objc

namespace machlator::gfx::metal {
namespace {
constexpr const char* kTag = "test";
struct MlrMTLCommandBuffer : objc::ObjcObject {
    std::atomic<bool> committed{false};
    std::atomic<uint32_t> status{0};
    uint64_t enqueue_serial = 0;
    const void* queue = nullptr;
    void* pending_present = nullptr;
    int id = 0;
};
int64_t mono_now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
void sleep_us(int64_t us) { std::this_thread::sleep_for(std::chrono::microseconds(us)); }

#include "../../runtime/graphics/metal/metal_runtime_submit_enqueue_order.inl"

std::atomic<int> g_alive{0};
std::mutex g_submit_mtx;
std::vector<int> g_order;  // the ids as they were submitted, under g_submit_mtx
std::atomic<int64_t> g_submit_us{0};

bool cb_commit_now(MlrMTLCommandBuffer* cb) {
    std::lock_guard lock(g_submit_mtx);
    enqueue_order::on_commit(cb);
    g_order.push_back(cb->id);
    if (const int64_t us = g_submit_us.load()) sleep_us(us);
    return true;
}
std::vector<int> take_order() {
    std::lock_guard lock(g_submit_mtx);
    return std::exchange(g_order, {});
}
int g_queue_a, g_queue_b, g_drawable;
MlrMTLCommandBuffer* make(int id, const void* queue = &g_queue_a, bool presents = false) {
    auto* cb = new MlrMTLCommandBuffer;
    ++g_alive;
    cb->id = id;
    cb->queue = queue;
    if (presents) cb->pending_present = &g_drawable;
    return cb;
}
// -commit, and the game's reference goes.
void commit(MlrMTLCommandBuffer* cb) {
    cb->committed = true;
    if (!enqueue_order::hold(cb)) cb_commit_now(cb);
    enqueue_order::release_ready();
    objc::release_object(cb);
}
uint64_t forced() { return enqueue_order::g_stat_forced.load(); }
double ms_since(int64_t t0) { return static_cast<double>(mono_now_ns() - t0) / 1e6; }
bool settled(size_t n) {
    for (int i = 0; i < 4000; ++i) {
        {
            std::lock_guard lock(g_submit_mtx);
            if (g_order.size() >= n) return true;
        }
        sleep_us(1000);
    }
    return false;
}

// Before the game's first -enqueue nothing is held.
void test_unused() {
    MlrMTLCommandBuffer* cb = make(1);
    commit(cb);
    CHECK((take_order() == std::vector<int>{1}));
    CHECK(enqueue_order::g_stat_held.load() == 0);
    CHECK(!enqueue_order::let_present_go(5'000'000'000));
}

// Rise of the Tomb Raider's frame: one thread enqueues the frame's buffers and asks for the next drawable while four
// threads encode them, each in its own time.
void test_frames() {
    constexpr int kFrames = 150, kBuffers = 6;
    const uint64_t forced0 = forced(), held0 = enqueue_order::g_stat_held.load();
    std::mutex mtx;
    std::condition_variable cv;
    std::vector<MlrMTLCommandBuffer*> jobs;
    bool end = false;
    auto worker = [&](uint32_t seed) {
        for (;;) {
            MlrMTLCommandBuffer* cb;
            {
                std::unique_lock lock(mtx);
                cv.wait(lock, [&] { return end || !jobs.empty(); });
                if (jobs.empty()) return;
                cb = jobs.front();
                jobs.erase(jobs.begin());
            }
            seed = seed * 1664525 + 1013904223;
            sleep_us(100 + (seed >> 16) % 1500);
            commit(cb);
        }
    };
    std::vector<std::thread> threads;
    for (uint32_t i = 0; i < 4; ++i) threads.emplace_back(worker, i + 1);
    for (int f = 0; f < kFrames; ++f) {
        std::vector<MlrMTLCommandBuffer*> frame;
        for (int b = 0; b < kBuffers; ++b) {
            frame.push_back(make(f * kBuffers + b + 1, &g_queue_a, b == kBuffers - 1));
            enqueue_order::note(frame.back());
        }
        {
            std::lock_guard lock(mtx);
            jobs.insert(jobs.end(), frame.begin(), frame.end());
        }
        cv.notify_all();
        // -nextDrawable: an image after 0 to 4 ms.
        const int64_t t0 = mono_now_ns(), waits = (f % 5) * 1'000'000;
        bool let_go = false;
        while (mono_now_ns() - t0 < waits) {
            let_go |= enqueue_order::let_present_go(mono_now_ns() - t0);
            sleep_us(500);
        }
        enqueue_order::got_image(let_go);
        CHECK(!let_go);
        sleep_us(1500);
    }
    {
        std::lock_guard lock(mtx);
        end = true;
    }
    cv.notify_all();
    for (std::thread& t : threads) t.join();
    CHECK(settled(kFrames * kBuffers));
    const std::vector<int> order = take_order();
    CHECK(order.size() == kFrames * kBuffers);
    for (size_t i = 0; i < order.size(); ++i) {
        if (order[i] != static_cast<int>(i) + 1) {
            CHECK(!"a buffer went out of its order");
            break;
        }
    }
    CHECK(forced() == forced0);
    CHECK(enqueue_order::g_stat_held.load() > held0 + 50);  // or the test tested nothing
}

// The thread that asks for a drawable commits the buffer in front of the held present afterwards.
void test_next_drawable() {
    using enqueue_order::Patience;
    const uint64_t forced0 = forced();
    for (int round = 0; round < 8; ++round) {
        MlrMTLCommandBuffer *a = make(1), *b = make(2, &g_queue_a, true);
        enqueue_order::note(a);
        enqueue_order::note(b);
        commit(b);
        CHECK(take_order().empty());
        const int64_t patience = round == 0 ? 100'000'000 : Patience::kFullNs >> std::min(round, 6);
        CHECK(!enqueue_order::let_present_go(patience - 1));
        CHECK(take_order().empty());
        CHECK(enqueue_order::let_present_go(patience));
        CHECK((take_order() == std::vector<int>{2}));
        CHECK(!enqueue_order::let_present_go(patience));  // nothing left to let go
        enqueue_order::got_image(true);
        commit(a);
        CHECK((take_order() == std::vector<int>{1}));
    }
    CHECK(forced() == forced0 + 8);
    CHECK(enqueue_order::g_patience.ns() < Patience::kFullNs);
    enqueue_order::g_patience.run = 64;  // now and then the whole time again
    CHECK(enqueue_order::g_patience.ns() == Patience::kFullNs);
    enqueue_order::g_patience.run = 65;
    CHECK(enqueue_order::g_patience.ns() < Patience::kFullNs / 32);
    enqueue_order::got_image(false);
    CHECK(enqueue_order::g_patience.ns() == Patience::kFullNs);
    // A held buffer without a present: only after the whole time, whatever was learned.
    enqueue_order::g_patience.run = 5;
    MlrMTLCommandBuffer *a = make(1), *b = make(2);
    enqueue_order::note(a);
    enqueue_order::note(b);
    commit(b);
    CHECK(!enqueue_order::let_present_go(50'000'000));
    CHECK(enqueue_order::let_present_go(100'000'000));
    CHECK((take_order() == std::vector<int>{2}));
    commit(a);
    take_order();
    enqueue_order::got_image(false);
}

// -waitUntilCompleted of a held buffer: its turn comes, or it goes after a while.
void test_wait() {
    const uint64_t forced0 = forced();
    {
        MlrMTLCommandBuffer *a = make(1), *b = make(2);
        enqueue_order::note(a);
        enqueue_order::note(b);
        objc::retain_object(b);
        commit(b);
        std::thread other([a] {
            sleep_us(30'000);
            commit(a);
        });
        const int64_t t0 = mono_now_ns();
        enqueue_order::release_for(b, false);
        const double waited = ms_since(t0);
        CHECK(waited > 20 && waited < 90);
        CHECK((take_order() == std::vector<int>{1, 2}));
        CHECK(forced() == forced0);
        other.join();
        enqueue_order::release_for(b, false);  // not held: at once
        objc::release_object(b);
    }
    for (const bool at_once : {false, true}) {
        MlrMTLCommandBuffer *a = make(1), *b = make(2), *c = make(3);
        for (MlrMTLCommandBuffer* cb : {a, b, c}) enqueue_order::note(cb);
        objc::retain_object(b);
        commit(b);
        commit(c);
        const int64_t t0 = mono_now_ns();
        enqueue_order::release_for(b, at_once);
        const double waited = ms_since(t0);
        CHECK(at_once ? waited < 50 : waited > 95 && waited < 300);
        CHECK((take_order() == std::vector<int>{2}));  // the one behind it stays
        commit(a);
        CHECK((take_order() == std::vector<int>{1, 3}));
        objc::release_object(b);
    }
    CHECK(forced() == forced0 + 2);
}

// Another queue's buffers do not wait, a buffer that was never enqueued stands behind all that are, one that dies without
// a commit frees those behind it.
void test_queues() {
    MlrMTLCommandBuffer *a = make(1), *b = make(2, &g_queue_b), *c = make(3);
    enqueue_order::note(a);
    enqueue_order::note(b);
    CHECK(a->status == 1);
    commit(b);
    CHECK((take_order() == std::vector<int>{2}));
    commit(c);
    CHECK(take_order().empty());
    commit(a);
    CHECK((take_order() == std::vector<int>{1, 3}));

    MlrMTLCommandBuffer *d = make(4), *e = make(5), *f = make(6);
    enqueue_order::note(d);
    enqueue_order::note(e);
    commit(e);
    enqueue_order::forget(d);
    objc::release_object(d);
    commit(f);
    CHECK((take_order() == std::vector<int>{5, 6}));
}

// An enqueued buffer that is never committed: one pause, and nothing is held for it afterwards.
void test_abandoned() {
    const uint64_t forced0 = forced();
    MlrMTLCommandBuffer *lost = make(1), *other = make(2, &g_queue_b), *b = make(3), *c = make(4);
    for (MlrMTLCommandBuffer* cb : {lost, other, b, c}) enqueue_order::note(cb);
    const int64_t t0 = mono_now_ns();
    commit(b);
    sleep_us(300'000);
    CHECK(take_order().empty());  // a long frame is not a lost buffer
    CHECK(settled(1));
    const double waited = ms_since(t0);
    CHECK(waited > 950 && waited < 1500);
    CHECK((take_order() == std::vector<int>{3}));
    const int64_t t1 = mono_now_ns();
    commit(c);
    CHECK((take_order() == std::vector<int>{4}));
    CHECK(ms_since(t1) < 50);
    CHECK(enqueue_order::g_given_up.load() == 1);  // not the other queue's
    commit(lost);  // it comes after all
    commit(other);
    CHECK((take_order() == std::vector<int>{1, 2}));
    CHECK(forced() == forced0);
    // One after the other: no longer a second for each.
    for (int i = 0; i < 4; ++i) {
        MlrMTLCommandBuffer *gone = make(10 + 2 * i), *next = make(11 + 2 * i);
        enqueue_order::note(gone);
        enqueue_order::note(next);
        if (i < 3) {  // these three are given up without the wait
            enqueue_order::g_given_up.fetch_add(1);
            commit(gone);
            commit(next);
            take_order();
            continue;
        }
        const int64_t t2 = mono_now_ns();
        commit(next);
        CHECK(settled(1));
        CHECK(ms_since(t2) > 90 && ms_since(t2) < 400);
        commit(gone);
        take_order();
    }
}
}  // namespace
}  // namespace machlator::gfx::metal

void machlator::objc::release_object(ObjcObject* o) {
    using machlator::gfx::metal::MlrMTLCommandBuffer;
    if (o->refs.fetch_sub(1) != 1) return;
    --machlator::gfx::metal::g_alive;
    delete static_cast<MlrMTLCommandBuffer*>(o);
}

int main() {
    using namespace machlator::gfx::metal;
    test_unused();
    test_frames();
    g_submit_us = 300;
    test_frames();
    g_submit_us = 0;
    test_next_drawable();
    test_wait();
    test_queues();
    test_abandoned();
    sleep_us(20'000);
    CHECK(g_alive.load() == 0);
    if (g_failed) std::printf("%s", g_log.c_str());
    std::printf("%s\n", g_failed ? "FAILED" : "enqueue_order: all checks passed");
    std::fflush(stdout);
    _exit(g_failed ? 1 : 0);  // the watchdog's thread has no end
}
