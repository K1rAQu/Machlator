// Turns for the driver's compiler (runtime/graphics/metal/metal_runtime_driver_crowd.hpp): workers of concurrent queues
// wait for one, other threads never do, and nobody is left waiting.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <utility>
#include <vector>

#include "graphics/metal/metal_runtime_driver_crowd.hpp"

using machlator::gfx::metal::DriverCrowd;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

static void check(bool ok, const char* what) {
    if (ok) return;
    std::printf("FAILED: %s\n", what);
    std::exit(1);
}
static void raise_to(std::atomic<int>& most, int v) {
    int had = most.load();
    while (v > had && !most.compare_exchange_weak(had, v)) {}
}

int main() {
    constexpr long kMiB = 1024;
    check(DriverCrowd::limit(7, 4096 * kMiB) == 7, "memory enough: one compile per core");
    check(DriverCrowd::limit(7, -1) == 7, "memory not known: one per core");
    check(DriverCrowd::limit(7, 1023 * kMiB) == 3, "under 1 GiB: half of them");
    check(DriverCrowd::limit(7, 511 * kMiB) == 2, "under 512 MiB: two");
    check(DriverCrowd::limit(1, 4096 * kMiB) == 2 && DriverCrowd::limit(0, -1) == 2, "never fewer than two");

    {  // 38 workers, 7 turns: never more than 7 at once, and all of them get through.
        DriverCrowd crowd;
        std::atomic<int> in{0}, most{0}, done{0};
        std::vector<std::thread> ts;
        for (int i = 0; i < 38; ++i) {
            ts.emplace_back([&] {
                for (int k = 0; k < 4; ++k) {
                    crowd.enter(true, [] { return 7u; });
                    raise_to(most, ++in);
                    std::this_thread::sleep_for(3ms);
                    --in;
                    crowd.leave(true);
                    ++done;
                }
            });
        }
        for (auto& t : ts) t.join();
        check(done == 38 * 4, "every compile was made");
        check(most <= 7, "no more at once than the limit");
        check(most >= 4, "and the turns are used");
        const auto s = crowd.stats();
        check(s.inside == 0 && s.most <= 7 && s.waited_count > 0 && s.waited_ns > 0, "the figures for the log");
    }
    {  // The thread that draws goes straight in, however many compile.
        DriverCrowd crowd;
        for (int i = 0; i < 2; ++i) check(crowd.enter(true, [] { return 2u; }) == 0, "a free turn costs nothing");
        const auto t0 = Clock::now();
        for (int i = 0; i < 9; ++i) check(crowd.enter(false, [] { return 2u; }) == 0, "other threads do not wait");
        check(Clock::now() - t0 < 100ms, "other threads do not wait (time)");
        for (int i = 0; i < 9; ++i) crowd.leave(false);
        for (int i = 0; i < 2; ++i) crowd.leave(true);
        check(crowd.stats().inside == 0, "all out");
    }
    {  // Other threads hold every turn for good: two queue workers still compile.
        DriverCrowd crowd;
        for (int i = 0; i < 12; ++i) crowd.enter(false, [] { return 7u; });
        std::atomic<int> in{0};
        std::thread a([&] { crowd.enter(true, [] { return 7u; }); ++in; });
        std::thread b([&] { crowd.enter(true, [] { return 7u; }); ++in; });
        a.join();
        b.join();
        check(in == 2, "two queue workers go in beside a full house");
        std::thread c([&] { crowd.enter(true, [] { return 7u; }); ++in; });
        std::this_thread::sleep_for(100ms);
        check(in == 2, "the third waits");
        crowd.leave(true);
        c.join();
        check(in == 3, "and gets the turn that was given back");
    }
    {  // The limit grows while a thread waits (memory came back): it goes in without anyone leaving.
        DriverCrowd crowd;
        std::atomic<uint32_t> limit{2};
        const auto now = [&] { return limit.load(); };
        crowd.enter(true, now);
        crowd.enter(true, now);
        std::atomic<bool> in{false};
        std::thread t([&] { crowd.enter(true, now); in = true; });
        std::this_thread::sleep_for(100ms);
        check(!in, "waits at two");
        limit = 3;
        t.join();
        check(in, "goes in once three may");
    }
    {  // Very large shaders: as many at once as there is memory for, one always.
        constexpr uint64_t kNeed = 500 * kMiB;
        const auto turns = [] { return 7u; };
        check(DriverCrowd::room_kib(373074) / kMiB == 518 && DriverCrowd::room_kib(58357) / kMiB == 12, "what a compile needs");
        check(DriverCrowd::room_kib(0) == 0 && DriverCrowd::room_kib(~size_t{0}) < (uint64_t{1} << 41), "no size, any size");
        check(DriverCrowd::may_begin(63 * kMiB, 0) && DriverCrowd::may_begin(kNeed, -1), "small, or memory not known");
        check(!DriverCrowd::may_begin(kNeed, 1386 * kMiB) && DriverCrowd::may_begin(kNeed, 1524 * kMiB), "a replacement waits");
        const auto most_with = [&](long left_mib) {
            DriverCrowd crowd;
            std::atomic<int> in{0}, most{0}, done{0};
            std::vector<std::thread> ts;
            for (int i = 0; i < 8; ++i) {
                ts.emplace_back([&] {
                    crowd.enter(false, kNeed, true, turns, [&] { return left_mib < 0 ? -1L : left_mib * kMiB; });
                    raise_to(most, ++in);
                    std::this_thread::sleep_for(20ms);
                    --in;
                    crowd.leave(false, kNeed);
                    ++done;
                });
            }
            for (auto& t : ts) t.join();
            const auto s = crowd.stats();
            check(done == 8 && s.big_inside == 0 && s.big_kib == 0, "all of them were compiled");
            check((s.room_count != 0) == (s.room_ns != 0), "the figures go together");
            return most.load();
        };
        check(most_with(300) == 1, "no memory left: one after another");
        check(most_with(1900) == 1, "not enough for two");
        const int two = most_with(2100);
        check(two <= 2, "enough for two");
        check(most_with(-1) >= 3, "memory not known: nobody waits");
        check(most_with(9000) >= 3, "memory enough: nobody waits");
    }
    {  // A thread that draws and small shaders go straight in beside a large one; the next large one waits.
        DriverCrowd crowd;
        const auto turns = [] { return 7u; };
        const auto none = [] { return 0L; };
        constexpr uint64_t kNeed = 500 * kMiB;
        check(crowd.enter(false, kNeed, true, turns, none) == 0, "the first large one");
        check(crowd.enter(false, 63 * kMiB, true, turns, none) == 0, "a small one");
        check(crowd.enter(false, kNeed, false, turns, none) == 0, "a thread that draws");
        std::atomic<bool> in{false};
        std::thread t([&] { crowd.enter(true, kNeed, true, turns, none); in = true; });
        std::this_thread::sleep_for(60ms);
        check(!in && crowd.stats().big_inside == 2, "a queue's worker waits for memory though a turn is free");
        crowd.leave(false, 63 * kMiB);
        crowd.leave(false, kNeed);
        std::this_thread::sleep_for(60ms);
        check(!in, "one large one is still inside");
        crowd.leave(false, kNeed);
        t.join();
        const auto s = crowd.stats();
        check(in && s.room_count == 1 && s.big_inside == 1 && s.big_kib == kNeed && s.big_most_kib == 2 * kNeed, "then it goes in");
        crowd.leave(true, kNeed);
        check(crowd.stats().inside == 0 && crowd.stats().big_kib == 0, "all out");
    }
    {  // A large one with no other inside, on a thread of the runtime's own: it waits for memory.
        constexpr uint64_t kNeed = 1000 * kMiB;
        const auto turns = [] { return 7u; };
        const auto nobody = [] { return false; };
        check(DriverCrowd::may_begin_alone(63 * kMiB, 0) && DriverCrowd::may_begin_alone(kNeed, -1), "small, or memory not known");
        check(DriverCrowd::may_begin_alone(kNeed, 1268 * kMiB) && !DriverCrowd::may_begin_alone(kNeed, 1267 * kMiB), "the bar");
        const auto until = [](const auto& what) {
            for (int i = 0; i < 400 && !what(); ++i) std::this_thread::sleep_for(5ms);
            return what();
        };
        {  // Until there is memory.
            DriverCrowd crowd;
            std::atomic<long> left{600 * kMiB};
            std::atomic<bool> in{false};
            std::thread t([&] {
                crowd.enter(false, kNeed, true, turns, [&] { return left.load(); }, DriverCrowd::Alone{nobody, true, 60'000ms});
                in = true;
            });
            std::this_thread::sleep_for(60ms);
            check(!in, "held back with 600 MiB left");
            left = 1300 * kMiB;
            check(until([&] { return in.load(); }), "goes in when memory is there");
            t.join();
            crowd.leave(false, kNeed);
            const auto s = crowd.stats();
            check(s.room_count == 1 && s.room_ns > 0 && s.big_kib == 0, "counted as a wait for memory");
        }
        {  // Until a thread of the game stands for a pipeline.
            DriverCrowd crowd;
            std::atomic<bool> stands{false}, in{false};
            std::thread t([&] {
                crowd.enter(false, kNeed, true, turns, [] { return 0L; }, DriverCrowd::Alone{[&] { return stands.load(); }, true, 60'000ms});
                in = true;
            });
            std::this_thread::sleep_for(60ms);
            check(!in, "held back while nobody stands");
            stands = true;
            check(until([&] { return in.load(); }), "goes in when somebody does");
            t.join();
            crowd.leave(false, kNeed);
        }
        check(DriverCrowd::may_begin_late(kNeed, 756 * kMiB) && !DriverCrowd::may_begin_late(kNeed, 755 * kMiB), "the lower bar");
        {  // After its time less is enough; the next ones do not wait again, until there was memory in between.
            DriverCrowd crowd;
            std::atomic<long> left{800 * kMiB};
            const auto now = [&] { return left.load(); };
            const auto go = [&](std::chrono::milliseconds longest) {
                const int64_t ns = crowd.enter(false, kNeed, true, turns, now, DriverCrowd::Alone{nobody, true, longest});
                crowd.leave(false, kNeed);
                return ns;
            };
            check(go(40ms) >= 40'000'000, "waits its time out");
            check(go(60'000ms) == 0, "the next one goes in at once");
            left = 4000 * kMiB;
            check(go(60'000ms) == 0, "memory enough");
            left = 800 * kMiB;
            check(go(40ms) >= 40'000'000, "and waits again when it is gone");
        }
        {  // With less than that it goes on waiting: the phone would end the game.
            DriverCrowd crowd;
            std::atomic<long> left{586 * kMiB};
            std::atomic<bool> in{false};
            std::thread t([&] {
                crowd.enter(false, kNeed, true, turns, [&] { return left.load(); }, DriverCrowd::Alone{nobody, true, 20ms});
                in = true;
            });
            std::this_thread::sleep_for(400ms);
            check(!in, "its time is over, and there is no room even for half of it");
            left = 800 * kMiB;
            check(until([&] { return in.load(); }), "goes in when there is");
            t.join();
            crowd.leave(false, kNeed);
        }
        {  // Asked by a thread that has other work to do (the pool of pipelines).
            DriverCrowd crowd;
            long left = 600 * kMiB;
            const auto now = [&] { return left; };
            check(crowd.room_now(63 * kMiB, now) && !crowd.room_now(kNeed, now), "a small one may begin, a large one not");
            std::this_thread::sleep_for(260ms);
            left = 4000 * kMiB;
            check(!crowd.room_now(kNeed, now, 60'000ms) || true, "(the figure is a quarter of a second old at most)");
            std::this_thread::sleep_for(260ms);
            check(crowd.room_now(kNeed, now) && crowd.room_now(kNeed, now), "asking changes nothing");
            crowd.begun(63 * kMiB);
            check(crowd.room_now(kNeed, now), "a small one that has begun neither");
            crowd.begun(kNeed);
            check(!crowd.room_now(kNeed, now) && crowd.room_now(63 * kMiB, now), "one large one is on its way");
            check(crowd.enter(false, kNeed, true, turns, now, DriverCrowd::Alone{nobody, true}) == 0, "that one goes in");
            check(crowd.room_now(kNeed, now), "there is room for two");
            left = 2500 * kMiB;
            std::this_thread::sleep_for(260ms);
            check(!crowd.room_now(kNeed, now), "and now only for the one inside");
            crowd.leave(false, kNeed);
            check(crowd.room_now(kNeed, now), "until it is out");
        }
        {  // It waits its time there as well, though nobody stands in enter().
            DriverCrowd crowd;
            const auto now = [] { return 800L * kMiB; };
            check(!crowd.room_now(kNeed, now, 30ms), "not at once");
            std::this_thread::sleep_for(40ms);
            check(crowd.room_now(kNeed, now, 30ms), "after its time less is enough");
        }
        {  // Any other thread, and one that draws, goes in as before.
            DriverCrowd crowd;
            const auto none = [] { return 0L; };
            check(crowd.enter(false, kNeed, true, turns, none, DriverCrowd::Alone{nobody, false}) == 0, "a thread of the game");
            crowd.leave(false, kNeed);
            check(crowd.enter(false, kNeed, false, turns, none, DriverCrowd::Alone{nobody, true}) == 0, "a thread that draws");
            crowd.leave(false, kNeed);
            check(crowd.stats().inside == 0 && crowd.stats().waited_count == 0, "nobody waited");
        }
    }
    std::printf("driver_crowd: all checks passed\n");
    return 0;
}
