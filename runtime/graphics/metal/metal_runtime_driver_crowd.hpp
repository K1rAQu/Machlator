// How many threads the driver's compiler works for at once. No Vulkan here: tests/test_metal_logic runs it on a PC.
#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace machlator::gfx::metal {

// A game that hands its pipelines to a concurrent dispatch queue counts on GCD, which runs about as many blocks at once
// as there are cores. Our queues start a worker for every block that finds the others busy (blocks that sleep must not
// hold up the rest), so 38 pipelines were compiled at the same moment on 8 cores (Zelda, 2026-12-23): none was ready
// sooner, and the compiler's working memory grew from 374 to 954 MiB within four seconds, on a phone with 0.6 GB left.
//
// Only workers of a concurrent queue wait for a turn. A thread that draws, the runtime's own compile threads (they have
// limits of their own, pso_wait.hpp and compile_governor.hpp) and every other thread go straight in, but are counted.
// The turn covers the driver's call alone: whoever has one waits for nobody.
//
// Very large shaders wait for memory as well (room_kib), whoever compiles them, except a thread that draws. Resident Evil Requiem
// (nxnative, 0.6.83, 2026-12-31) was ended by the phone three times: malloc's heap grew by 1.5 - 2.4 GB within five seconds
// while the runtime's own threads had several shaders of up to 373000 words in the driver together.
//
// One alone waits too, when it is a thread of the runtime's own (`Alone`) and hardly any memory is left: the draws that lack
// its pipeline are left out for as long. Until 0.6.87 one always went in, and the same game was ended with 0.6 GB free while
// a single fragment shader of 556000 words was compiled for 20 s, 0.9 GB of the compiler's (2026-12-31, log 224037).
// In 0.6.88 it waited 30 s and then went in whatever was left: the game was ended again, with 0.6 GB free and such a compile
// inside (log 234544). Since then it goes in after that time only where there is room for what it most likely takes, and
// waits on otherwise: an object that is missing is better than a game that is gone. The pool of pipelines does not even begin
// such a build (room_now), or its threads would all stand here.
class DriverCrowd {
public:
    static constexpr uint32_t kLeast = 2;  // so many of the queue workers compile whatever the other threads do
    static constexpr uint64_t kBigKib = 64 * 1024;     // a compile that needs less is not asked about memory
    static constexpr int64_t kKeepKib = 1024 * 1024;   // stays free for everything else
    static constexpr int64_t kAloneKeepKib = 768 * 1024;   // the same for one with no other large one inside
    static constexpr std::chrono::milliseconds kAloneLongest{30'000};  // so long it waits for that much, then for less:
    static constexpr int64_t kLateKeepKib = 256 * 1024;

    // What the driver's compiler needs for a module of so many SPIR-V words, at most. Turnip keeps two numbers for every value
    // in every block while it chooses what goes to memory (ir3_spill.c), so it grows with the square. Measured on a PC with
    // Mesa 26.3.2: 58000 words 13 MiB, 373000 words 505 MiB, 439000 words 680 MiB, 646000 words 1195 MiB; those that
    // fit into the registers need far less, which nobody knows before.
    static constexpr uint64_t room_kib(size_t words) {
        const uint64_t w = words < (size_t{1} << 24) ? words : size_t{1} << 24;
        return w * w / 256 / 1024;
    }
    // Is there memory now for a compile nobody waits for? A small one always goes, a large one waits for as long as it takes.
    static constexpr bool may_begin(uint64_t need_kib, int64_t left_kib) {
        return need_kib < kBigKib || left_kib < 0 || static_cast<int64_t>(need_kib) <= left_kib - kKeepKib;
    }
    // And for a large one with no other inside. Half of room_kib: most need less than that, a fragment shader far less.
    static constexpr bool may_begin_alone(uint64_t need_kib, int64_t left_kib) {
        return need_kib < kBigKib || left_kib < 0 || static_cast<int64_t>(need_kib / 2) <= left_kib - kAloneKeepKib;
    }
    static constexpr bool may_begin_late(uint64_t need_kib, int64_t left_kib) {
        return need_kib < kBigKib || left_kib < 0 || static_cast<int64_t>(need_kib / 2) <= left_kib - kLateKeepKib;
    }

    // A thread of the runtime's own, whose compile can wait for memory with no other large one inside. `stands()`: does a
    // thread of the game stand still for a pipeline? Then nothing is held back.
    struct Never {
        static constexpr bool kMayWait = false;
        bool operator()() const { return true; }
    };
    template <typename Stands>
    struct Alone {
        static constexpr bool kMayWait = true;
        Stands stands;
        bool may_wait = true;
        std::chrono::milliseconds longest = kAloneLongest;
        bool operator()() const { return stands(); }
    };
    template <typename Stands>
    Alone(Stands, bool, std::chrono::milliseconds) -> Alone<Stands>;
    template <typename Stands>
    Alone(Stands, bool) -> Alone<Stands>;

    // Compiles at once with `cores` cores for them and `left_kib` of memory left in the system (negative: not known).
    static uint32_t limit(int cores, long left_kib) {
        const uint32_t all = std::max(kLeast, static_cast<uint32_t>(std::max(cores, 0)));
        if (left_kib < 0 || left_kib >= 1024 * 1024) return all;
        return left_kib >= 512 * 1024 ? std::max(kLeast, all / 2) : kLeast;
    }

    // `may_wait`: a worker of a concurrent queue. `limit_now()` is asked again a few times a second while threads wait.
    // Returns the nanoseconds waited.
    template <typename LimitNow>
    int64_t enter(bool may_wait, LimitNow&& limit_now) {
        return enter(may_wait, 0, false, limit_now, [] { return -1L; });
    }

    // The same with the memory the compile needs (room_kib). `room_may_wait`: not a thread that draws. `left_now()`: KiB of
    // memory left in the system, negative = not known. `alone`: may it wait with no other large one inside (Alone), Never by
    // default. After `longest` less memory is enough (may_begin_late), for the next ones too, until a large compile has found
    // the whole of it again: a phone that never has it loses that time once, not with every shader.
    template <typename LimitNow, typename LeftNow, typename AloneRule = Never>
    int64_t enter(bool may_wait, uint64_t need_kib, bool room_may_wait, LimitNow&& limit_now, LeftNow&& left_now,
                  const AloneRule& alone = {}) {
        const bool big = need_kib >= kBigKib;
        bool alone_waits = false;
        std::chrono::milliseconds longest{0};
        if constexpr (AloneRule::kMayWait) {
            alone_waits = big && room_may_wait && alone.may_wait;
            longest = alone.longest;
        }
        std::unique_lock lk(mtx_);
        int64_t waited = 0;
        if (may_wait || (big && room_may_wait)) {
            bool had_to = false, for_room = false;
            const auto t0 = std::chrono::steady_clock::now();
            for (;;) {
                const auto now = std::chrono::steady_clock::now();
                bool turn = true, room = true;
                if (may_wait) {
                    if (limit_ == 0 || now - asked_ >= kAskAgain) {
                        limit_ = std::max(kLeast, static_cast<uint32_t>(limit_now()));
                        asked_ = now;
                    }
                    turn = queue_workers_ < kLeast || inside_ < limit_;
                }
                if (big && room_may_wait && (big_inside_ != 0 || alone_waits)) {
                    room = has_room(need_kib, longest, left_now, now) || (big_inside_ == 0 && alone());
                }
                if (turn && room) break;
                had_to = true;
                for_room = for_room || !room;
                ++waiting_;
                cv_.wait_for(lk, kAskAgain);
                --waiting_;
            }
            if (had_to) {
                waited = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
            }
            if (may_wait) ++queue_workers_;
            if (for_room) {
                ++room_count_;
                room_ns_ += waited;
            }
        }
        ++inside_;
        most_ = std::max(most_, inside_);
        if (big) {
            ++big_entered_;
            ++big_inside_;
            big_kib_ += need_kib;
            big_most_kib_ = std::max(big_most_kib_, big_kib_);
        }
        if (waited > 0) {
            ++waited_count_;
            waited_ns_ += waited;
        }
        return waited;
    }

    // Would a thread of the runtime's own go in now with a compile of that size? For one that has other work to do. Whoever
    // begins it then says so (begun): until it is inside, or two seconds are over, the next large one hears no.
    template <typename LeftNow>
    bool room_now(uint64_t need_kib, LeftNow&& left_now, std::chrono::milliseconds longest = kAloneLongest) {
        if (need_kib < kBigKib) return true;
        std::lock_guard lk(mtx_);
        const auto now = std::chrono::steady_clock::now();
        if (big_begun_ == big_entered_ + 1 && now - begun_at_ < std::chrono::seconds(2)) return false;
        return has_room(need_kib, longest, left_now, now);
    }
    void begun(uint64_t need_kib) {
        if (need_kib < kBigKib) return;
        std::lock_guard lk(mtx_);
        big_begun_ = big_entered_ + 1;
        begun_at_ = std::chrono::steady_clock::now();
    }

    void leave(bool may_wait, uint64_t need_kib = 0) {
        bool all;
        {
            std::lock_guard lk(mtx_);
            --inside_;
            if (may_wait) --queue_workers_;
            if (need_kib >= kBigKib) {
                --big_inside_;
                big_kib_ -= need_kib;
                left_known_ = false;  // it gave its memory back
            }
            all = waiting_ > 1;  // they wait for different things: the one told might not be the one that can go
        }
        if (all) cv_.notify_all();
        else cv_.notify_one();
    }

    struct Stats {
        uint32_t inside, most, limit;
        uint64_t waited_count;
        int64_t waited_ns;
        uint32_t big_inside;
        uint64_t big_kib, big_most_kib;  // what the large ones inside need at most: now, and the most at one time
        uint64_t room_count;             // of those that waited: for memory
        int64_t room_ns;
    };
    Stats stats() {
        std::lock_guard lk(mtx_);
        return {inside_, most_, limit_, waited_count_, waited_ns_, big_inside_, big_kib_, big_most_kib_, room_count_, room_ns_};
    }

private:
    static constexpr std::chrono::milliseconds kAskAgain{250};
    using Clock = std::chrono::steady_clock;
    // Is there memory for a large one now? mtx_ held.
    template <typename LeftNow>
    bool has_room(uint64_t need_kib, std::chrono::milliseconds longest, LeftNow&& left_now, Clock::time_point now) {
        if (!left_known_ || now - left_asked_ >= kAskAgain) {
            left_kib_ = left_now();
            left_asked_ = now;
            left_known_ = true;
        }
        // Those inside may not have taken theirs yet: all of it counts as still to come.
        if (big_inside_ != 0) return left_kib_ < 0 || static_cast<int64_t>(big_kib_ + need_kib) <= left_kib_ - kKeepKib;
        if (may_begin_alone(need_kib, left_kib_)) {
            gave_up_ = false;
            short_since_ = {};
            return true;
        }
        // Nobody has asked for some time: whoever does now begins to wait.
        if (short_since_ == Clock::time_point{} || now - short_asked_ > 20 * kAskAgain) short_since_ = now;
        short_asked_ = now;
        if (now - short_since_ >= longest) gave_up_ = true;
        return gave_up_ && may_begin_late(need_kib, left_kib_);
    }
    std::mutex mtx_;
    std::condition_variable cv_;
    // All guarded by mtx_.
    uint32_t inside_ = 0, queue_workers_ = 0, most_ = 0, limit_ = 0;
    std::chrono::steady_clock::time_point asked_{};
    uint64_t waited_count_ = 0;
    int64_t waited_ns_ = 0;
    uint32_t big_inside_ = 0, waiting_ = 0;
    uint64_t big_kib_ = 0, big_most_kib_ = 0, room_count_ = 0;
    int64_t room_ns_ = 0;
    int64_t left_kib_ = -1;
    bool left_known_ = false;
    bool gave_up_ = false;  // a large one with no other inside waited its whole time for memory that did not come
    Clock::time_point short_since_{}, short_asked_{};  // since when there is too little for one alone; when that was seen last
    uint64_t big_entered_ = 0, big_begun_ = 0;         // how many went in; the number the one that was begun will have
    Clock::time_point begun_at_{};
    std::chrono::steady_clock::time_point left_asked_{};
};

}  // namespace machlator::gfx::metal
