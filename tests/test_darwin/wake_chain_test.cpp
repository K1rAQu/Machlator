// Who wakes the sleepers of a FutexSemaphore (runtime/darwin/darwin_sync.cpp, set_wake_chain): no wake-up is lost and no
// count is taken twice when a signal leaves the waking to threads already on the way, and the signaller makes fewer
// system calls. A lost wake-up shows as a hang: the watchdog ends the test.
//   g++ -std=c++20 -O2 -pthread tests/test_darwin/wake_chain_test.cpp && ./a.out
// darwin_sync_test.cpp has the semaphore's other tests (GoogleTest, on the phone).

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>
#include <vector>

#include "../../runtime/darwin/darwin_sync.cpp"

namespace machlator {
void log_msg(LogLevel, const char*, const char*, ...) {}
}  // namespace machlator

using machlator::darwin::FutexSemaphore;
using machlator::darwin::SemKind;
using machlator::darwin::SemStats;
using machlator::darwin::sync_stats;
using namespace std::chrono_literals;

static int g_failed = 0;
static std::atomic<int64_t> g_alive_ms{0};
static std::atomic<const char*> g_part{"start"};

static int64_t now_us() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
static void part(const char* name) {
    g_part = name;
    g_alive_ms = now_us() / 1000;
}
static void alive() { g_alive_ms.store(now_us() / 1000, std::memory_order_relaxed); }

#define CHECK(cond)                                                                             \
    do {                                                                                        \
        if (!(cond)) {                                                                          \
            ++g_failed;                                                                         \
            std::printf("FAILED %s:%d (%s): %s\n", __FILE__, __LINE__, g_part.load(), #cond);   \
        }                                                                                       \
    } while (0)

static SemStats stats() { return sync_stats().sem[static_cast<unsigned>(SemKind::Other)]; }

// Unity's job pool: the main thread signals every worker for a batch, waits until the batch is done, goes on with its
// own work; the workers take the jobs and wait again. `jobs` of the signals carry work.
static void batches(bool chain, int workers, int rounds, int pause_us) {
    machlator::darwin::set_wake_chain(chain);
    FutexSemaphore work(0), done(0);
    std::atomic<int> todo{0}, left{0};
    std::atomic<long> ran{0};
    std::atomic<bool> quit{false};
    std::vector<std::thread> pool;
    for (int w = 0; w < workers; ++w) {
        pool.emplace_back([&] {
            for (;;) {
                work.wait();
                if (quit.load()) return;
                while (todo.load() > 0 && todo.fetch_sub(1) > 0) {
                    for (int i = 0; i < 2000; ++i) asm volatile("" ::: "memory");
                    ran.fetch_add(1);
                    if (left.fetch_sub(1) == 1) done.signal();
                }
            }
        });
    }
    std::this_thread::sleep_for(10ms);
    const SemStats a = stats();
    std::minstd_rand rng(7);
    int64_t signal_us = 0;
    for (int r = 0; r < rounds; ++r) {
        const int jobs = 1 + static_cast<int>(rng() % static_cast<unsigned>(workers));
        left = jobs;
        todo = jobs;
        const int64_t t0 = now_us();
        for (int i = 0; i < workers; ++i) work.signal();
        signal_us += now_us() - t0;
        done.wait();
        alive();
        if (pause_us > 0) std::this_thread::sleep_for(std::chrono::microseconds(rng() % static_cast<unsigned>(pause_us)));
    }
    const SemStats b = stats();
    CHECK(left.load() == 0);
    quit = true;
    for (int w = 0; w < workers; ++w) work.signal();
    for (auto& t : pool) t.join();
    std::printf("  %s, %d workers, %d batches: %.2f us a batch in signal(), %.2f wakes by signals and %.2f by woken "
                "threads a batch, %ld jobs\n", chain ? "chain" : "each ", workers, rounds,
                static_cast<double>(signal_us) / rounds, static_cast<double>(b.wake_calls - a.wake_calls) / rounds,
                static_cast<double>(b.chain_wakes - a.chain_wakes) / rounds, ran.load());
    if (!chain) CHECK(b.chain_wakes == a.chain_wakes);
}

// Counts are conserved and every waiter is served, with signallers, plain waiters and timed waiters mixed.
static void conserve(unsigned seed) {
    constexpr int kSignallers = 4, kWaiters = 6, kPer = 30000;
    FutexSemaphore sem(0);
    std::atomic<long> got{0};
    std::atomic<bool> over{false};
    std::vector<std::thread> waiters, signallers;
    for (int w = 0; w < kWaiters; ++w) {
        waiters.emplace_back([&, w] {
            std::minstd_rand rng(seed + static_cast<unsigned>(w));
            while (!over.load()) {
                if (w & 1) {
                    if (sem.wait_for_ns(static_cast<int64_t>(rng() % 120000))) got.fetch_add(1);
                } else {
                    sem.wait();
                    if (over.load()) return;
                    got.fetch_add(1);
                }
            }
        });
    }
    for (int s = 0; s < kSignallers; ++s) {
        signallers.emplace_back([&, s] {
            std::minstd_rand rng(seed * 31 + static_cast<unsigned>(s));
            for (int i = 0; i < kPer; ++i) {
                sem.signal();
                const unsigned r = rng() & 127u;
                if (r < 4) std::this_thread::sleep_for(std::chrono::microseconds(rng() % 200));
                if (r == 5) alive();
            }
        });
    }
    for (auto& t : signallers) t.join();
    // Every count must arrive by itself: no further signal is made until it has.
    while (got.load() < static_cast<long>(kSignallers) * kPer) std::this_thread::sleep_for(100us);
    CHECK(got.load() == static_cast<long>(kSignallers) * kPer);
    over = true;
    for (int w = 0; w < kWaiters; ++w) sem.signal();
    for (auto& t : waiters) t.join();
}

// Bursts for a full house of sleepers: each burst must release exactly that many, with no later signal to help.
static void bursts() {
    constexpr int kWaiters = 12;
    FutexSemaphore sem(0);
    std::atomic<int> served{0};
    std::atomic<bool> quit{false};
    std::vector<std::thread> ts;
    for (int i = 0; i < kWaiters; ++i) {
        ts.emplace_back([&] {
            for (;;) {
                sem.wait();
                if (quit.load()) return;
                served.fetch_add(1);
            }
        });
    }
    std::minstd_rand rng(3);
    int expect = 0;
    for (int r = 0; r < 20000; ++r) {
        const int n = 1 + static_cast<int>(rng() % kWaiters);
        expect += n;
        for (int i = 0; i < n; ++i) sem.signal();
        while (served.load() < expect) std::this_thread::yield();
        alive();
        if ((r & 15) == 0) std::this_thread::sleep_for(50us);
    }
    std::this_thread::sleep_for(5ms);
    CHECK(served.load() == expect);
    CHECK(sem.count() == -kWaiters);
    quit = true;
    for (int i = 0; i < kWaiters; ++i) sem.signal();
    for (auto& t : ts) t.join();
    CHECK(sem.idle());
}

// signal_all among signals: every registered waiter goes on, nothing is left behind.
static void all_at_once() {
    FutexSemaphore sem(0);
    for (int r = 0; r < 800; ++r) {
        std::vector<std::thread> ts;
        for (int i = 0; i < 6; ++i) ts.emplace_back([&] { sem.wait(); });
        while (sem.count() != -6) std::this_thread::yield();
        if (r & 1) std::this_thread::sleep_for(30us);
        sem.signal();
        sem.signal();
        sem.signal_all();
        for (auto& t : ts) t.join();
        alive();
        CHECK(sem.count() == 0 && sem.idle());
        if (g_failed) return;
    }
}

// A semaphore released as soon as its wait returns, while the signaller may still be inside signal(): the memory is
// used again for semaphores only (FutexSemaphore::take).
static void pooled() {
    constexpr int kPairs = 6, kRounds = 4000;
    std::vector<std::thread> ts;
    for (int p = 0; p < kPairs; ++p) {
        ts.emplace_back([p] {
            std::atomic<FutexSemaphore*> box{nullptr};
            FutexSemaphore ready(0);
            std::atomic<bool> quit{false};
            std::thread other([&] {
                for (;;) {
                    ready.wait();
                    if (quit.load()) return;
                    box.exchange(nullptr)->signal();
                }
            });
            std::minstd_rand rng(static_cast<unsigned>(p + 1));
            for (int r = 0; r < kRounds; ++r) {
                FutexSemaphore* s = FutexSemaphore::take(0, SemKind::Other);
                CHECK(s->count() == 0 && s->idle());
                box = s;
                ready.signal();
                if ((rng() & 7) == 0) std::this_thread::sleep_for(5us);
                s->wait();
                FutexSemaphore::give_back(s);
                alive();
            }
            quit = true;
            ready.signal();
            other.join();
        });
    }
    for (auto& t : ts) t.join();
}

// Unity's newer job system: a semaphore per worker, a job every `gap_us`. Where waits are short the worker stays awake
// for the next one, where they are long it sleeps after the fixed spin, and the first long ones end the staying awake.
// `long_every` > 0: each so many-th job comes after 1.5 ms instead, the pause between two frames.
static SemStats own_semaphore(bool chain, int gap_us, int rounds, int long_every = 0) {
    machlator::darwin::set_wake_chain(chain);
    FutexSemaphore work(0);
    std::atomic<int> served{0};
    const SemStats a = stats();  // before the worker's first wait, which is counted when it begins
    std::thread worker([&] {
        for (int i = 0; i < rounds; ++i) {
            work.wait();
            served.fetch_add(1);
        }
    });
    for (int i = 0; i < rounds; ++i) {
        const int gap = long_every > 0 && i % long_every == 0 ? 1500 : gap_us;
        const int64_t until = now_us() + gap;
        if (gap >= 1000) {
            std::this_thread::sleep_for(std::chrono::microseconds(gap));
        } else {
            while (now_us() < until) {
            }
        }
        work.signal();
        alive();
    }
    worker.join();
    SemStats d = stats();
    CHECK(served.load() == rounds);
    CHECK(work.idle() && work.count() == 0);
    uint64_t by_length = 0;
    for (int k = 0; k < SemStats::kLengths; ++k) by_length += d.length[k] - a.length[k];
    CHECK(by_length == d.slow_waits - a.slow_waits);
    d.slow_waits -= a.slow_waits;
    d.spin_hits -= a.spin_hits;
    d.wake_calls -= a.wake_calls;
    d.long_spins -= a.long_spins;
    d.long_spin_ns -= a.long_spin_ns;
    d.long_spin_hits -= a.long_spin_hits;
    std::printf("  own semaphore, %s, a job every %d us%s: %llu waits, %llu caught awake, %llu wakes, %llu long spins of "
                "%.1f us\n", chain ? "new" : "old", gap_us, long_every > 0 ? " and pauses" : "", static_cast<unsigned long long>(d.slow_waits),
                static_cast<unsigned long long>(d.spin_hits), static_cast<unsigned long long>(d.wake_calls),
                static_cast<unsigned long long>(d.long_spins),
                d.long_spins ? static_cast<double>(d.long_spin_ns) * 1e-3 / static_cast<double>(d.long_spins) : 0.0);
    return d;
}

// A lock many threads take all the time for a moment each (the critical sections of a game's Windows layer): `hold` and
// `apart` turns of an empty loop inside it and between two uses. What the lock protects stays whole, and staying awake for it
// saves nearly all of the sleeps.
static machlator::darwin::SyncStats short_lock(bool stay, int threads, int rounds, int hold, int apart, int hold_us = 0) {
    machlator::darwin::set_wake_chain(stay);
    alignas(64) static uint32_t word;
    word = 0;
    long plain = 0;
    std::atomic<int> inside{0}, overlaps{0};
    std::vector<std::thread> ts;
    const machlator::darwin::SyncStats a = sync_stats();
    const int64_t t0 = now_us();
    for (int t = 0; t < threads; ++t) {
        ts.emplace_back([&] {
            for (int r = 0; r < rounds; ++r) {
                machlator::darwin::unfair_lock_lock(&word, 0, nullptr);
                if (inside.fetch_add(1) != 0) overlaps.fetch_add(1);
                ++plain;
                for (int i = 0; i < hold; ++i) asm volatile("" ::: "memory");
                if (hold_us) std::this_thread::sleep_for(std::chrono::microseconds(hold_us));
                inside.fetch_sub(1);
                machlator::darwin::unfair_lock_unlock(&word);
                for (int i = 0; i < apart; ++i) asm volatile("" ::: "memory");
                if ((r & 255) == 0) alive();
            }
        });
    }
    for (auto& t : ts) t.join();
    machlator::darwin::SyncStats b = sync_stats();
    CHECK(overlaps.load() == 0);
    CHECK(plain == static_cast<long>(threads) * rounds);
    CHECK(word == 0);
    b.lock_contended -= a.lock_contended;
    b.lock_sleeps -= a.lock_sleeps;
    b.lock_stayed -= a.lock_stayed;
    b.lock_stay_hits -= a.lock_stay_hits;
    std::printf("  lock %s, %d threads, held for %d + %d us: %.1f ms, %llu contended, %llu stayed (%llu got it), %llu sleeps\n",
                stay ? "stay " : "sleep", threads, hold, hold_us, static_cast<double>(now_us() - t0) * 1e-3,
                static_cast<unsigned long long>(b.lock_contended), static_cast<unsigned long long>(b.lock_stayed),
                static_cast<unsigned long long>(b.lock_stay_hits), static_cast<unsigned long long>(b.lock_sleeps));
    return b;
}

int main() {
    alive();
    std::thread([] {
        for (;;) {
            std::this_thread::sleep_for(500ms);
            if (now_us() / 1000 - g_alive_ms.load() > 20000) {
                std::printf("WATCHDOG: nothing moves in '%s' (lost wake-up or deadlock)\n", g_part.load());
                std::fflush(stdout);
                std::_Exit(3);
            }
        }
    }).detach();
    part("batches");
    for (const int workers : {3, 7, 12}) {
        batches(false, workers, 4000, 300);
        batches(true, workers, 4000, 300);
        batches(true, workers, 20000, 0);
    }
    machlator::darwin::set_wake_chain(true);
    for (unsigned seed = 1; seed <= 6; ++seed) part("conserve"), conserve(seed);
    part("bursts"), bursts();
    part("signal_all"), all_at_once();
    part("pool"), pooled();
    part("own semaphore");
    const SemStats old_short = own_semaphore(false, 20, 20000);
    const SemStats new_short = own_semaphore(true, 20, 20000);
    CHECK(old_short.long_spins == 0);
    CHECK(new_short.spin_hits > new_short.slow_waits * 8 / 10);
    CHECK(new_short.wake_calls * 4 < old_short.wake_calls);
    const SemStats new_long = own_semaphore(true, 2000, 400);
    CHECK(new_long.long_spins == 0);
    // A worker's real mixture: jobs close together, a pause between frames. The pauses decide the average (about 130 us
    // here: asleep every time until 0.3.74), not the account of what staying gains.
    const SemStats old_mixed = own_semaphore(false, 40, 8000, 4);
    const SemStats new_mixed = own_semaphore(true, 40, 8000, 4);
    CHECK(new_mixed.long_spin_hits > new_mixed.slow_waits / 2);
    CHECK(new_mixed.wake_calls * 2 < old_mixed.wake_calls);
    // Waits of which nearly all are longer than standing still pays for: asleep again.
    const SemStats new_apart = own_semaphore(true, 250, 4000);
    CHECK(new_apart.long_spins * 10 < new_apart.slow_waits);
    part("locks");
    const auto old_lock = short_lock(false, 6, 20000, 6000, 20000);
    const auto new_lock = short_lock(true, 6, 20000, 6000, 20000);
    CHECK(old_lock.lock_stayed == 0);
    CHECK(new_lock.lock_stay_hits * 10 > new_lock.lock_stayed * 8);
    CHECK(new_lock.lock_sleeps * 4 < old_lock.lock_sleeps);
    // Held for longer than staying pays: most waiters sleep at once again.
    const auto long_lock = short_lock(true, 4, 600, 0, 0, 400);
    CHECK(long_lock.lock_stayed * 3 < long_lock.lock_contended + long_lock.lock_sleeps);
    machlator::darwin::set_wake_chain(true);
    std::printf("wake_chain_test: %s\n", g_failed ? "FAILED" : "OK");
    std::fflush(stdout);
    std::_Exit(g_failed ? 1 : 0);
}
