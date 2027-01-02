// Objects owed to a pool (objc::autorelease_owed / vouch_unkept / keep_owed, 0.3.65), on the ObjC runtime alone.
// Builds for the PC as well (tests/test_objc/run_objc_owed_test.py): the runtime's message stubs are arm64 only, so
// this test sends no messages.
#include <atomic>
#include <cstdio>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include "../../runtime/core/logger.hpp"
#include "../../runtime/objc/objc_runtime.hpp"

namespace objc = machlator::objc;

static std::atomic<int> g_dtors{0};
static int g_failed = 0;
static int g_checks = 0;

static void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::fprintf(stderr, "FAIL: %s\n", what);
    }
}

static objc::ObjcObject* make(objc::ObjcClass* cls, bool owed = true) {
    objc::ObjcObject* o = objc::alloc_object(cls, cls->instance_size);
    objc::set_object_dtor(o, +[](objc::ObjcObject*) { ++g_dtors; });
    return owed ? objc::autorelease_owed(o) : o;
}

// An encoder as the runtime hands it out: the command buffer's reference, and the pool's.
static objc::ObjcObject* make_encoder(objc::ObjcClass* cls) {
    objc::ObjcObject* const o = make(cls, false);
    objc::retain_object(o);
    return objc::autorelease_transient(o);
}
// The GPU has finished its command buffer.
static void finish(objc::ObjcObject* o) {
    objc::mark_spent(o);
    objc::release_object(o);
}

int main() {
    machlator::set_min_log_level(machlator::LogLevel::Warn);
    objc::ObjcClass* text = objc::register_class("OwedTestText", nullptr, sizeof(objc::ObjcObject) + 24);
    objc::ObjcClass* managed = objc::register_class("OwedTestManaged", nullptr, sizeof(objc::ObjcObject) + 8);
    objc::set_pool_managed(managed, true);

    // 1. Only a vouched-for object goes with its pool.
    void* pool = objc::autorelease_pool_push();
    objc::ObjcObject* used = make(text);
    objc::ObjcObject* unused = make(text);
    objc::ObjcObject* stored = make(text);
    objc::ObjcObject* held = make(text);
    objc::ObjcObject* plain = make(text, false);  // alloc + init of the game: never owed
    objc::vouch_unkept(used);
    objc::vouch_unkept(used);
    objc::vouch_unkept(stored);
    objc::keep_owed(stored);
    objc::vouch_unkept(held);
    objc::retain_object(held);
    objc::vouch_unkept(plain);
    objc::vouch_unkept(nullptr);
    objc::keep_owed(nullptr);
    check(g_dtors == 0, "nothing is released before the pool closes");
    objc::autorelease_pool_pop(pool);
    check(g_dtors == 1, "the object used where nothing keeps it is released with its pool");
    check(objc::retain_count(unused) == 1, "an object nobody vouched for stays");
    check(objc::retain_count(stored) == 1, "an object a container keeps by pointer stays");
    check(objc::retain_count(held) == 1, "an object the game retained keeps the game's reference");
    check(objc::retain_count(plain) == 1, "an object that was not owed is not released by a vouch");

    // 2. Nesting: an inner pool takes only what was made inside it.
    g_dtors = 0;
    pool = objc::autorelease_pool_push();
    objc::ObjcObject* outer = make(text);
    void* inner = objc::autorelease_pool_push();
    objc::ObjcObject* in1 = make(text);
    objc::vouch_unkept(in1);
    objc::vouch_unkept(outer);  // vouched for inside the inner pool, made in the outer one
    objc::autorelease_pool_pop(inner);
    check(g_dtors == 1, "the inner pool releases its own object only");
    check(objc::retain_count(outer) == 1, "an object of the outer pool outlives the inner pool");
    objc::autorelease_pool_pop(pool);
    check(g_dtors == 2, "the outer pool releases its object");

    // 3. Mixed with ordinary autoreleased objects of a pool-managed class, in any order.
    g_dtors = 0;
    pool = objc::autorelease_pool_push();
    std::vector<objc::ObjcObject*> kept;
    for (int i = 0; i < 1000; ++i) {
        objc::ObjcObject* m = make(managed, false);
        objc::autorelease_object(m);
        objc::ObjcObject* t = make(text);
        if (i % 2 == 0) objc::vouch_unkept(t); else kept.push_back(t);
    }
    objc::autorelease_pool_pop(pool);
    check(g_dtors == 1500, "1000 managed objects and the 500 vouched-for strings are released");
    bool all_one = true;
    for (objc::ObjcObject* t : kept) all_one = all_one && objc::retain_count(t) == 1;
    check(all_one, "the 500 strings nobody vouched for stay with one reference");

    // 4. No pool open: nothing is owed, a later vouch changes nothing.
    g_dtors = 0;
    objc::ObjcObject* no_pool = make(text);
    objc::vouch_unkept(no_pool);
    pool = objc::autorelease_pool_push();
    objc::autorelease_pool_pop(pool);
    check(g_dtors == 0 && objc::retain_count(no_pool) == 1, "an object made with no pool open stays");

    // 5. A vouch after the pool closed changes nothing; the object is never released twice.
    g_dtors = 0;
    pool = objc::autorelease_pool_push();
    objc::ObjcObject* late = make(text);
    objc::autorelease_pool_pop(pool);
    objc::vouch_unkept(late);
    pool = objc::autorelease_pool_push();
    objc::autorelease_pool_pop(pool);
    check(g_dtors == 0 && objc::retain_count(late) == 1, "a vouch after the pool closed releases nothing");

    // 6. Vouched for on another thread while the making thread still has its pool open.
    g_dtors = 0;
    pool = objc::autorelease_pool_push();
    objc::ObjcObject* cross = make(text);
    std::thread([&] { objc::vouch_unkept(cross); }).join();
    objc::autorelease_pool_pop(pool);
    check(g_dtors == 1, "a vouch from another thread counts");

    // 7. A thread's pool at thread exit.
    g_dtors = 0;
    std::thread([&] {
        void* p = objc::autorelease_pool_push();
        objc::ObjcObject* a = make(text);
        objc::vouch_unkept(a);
        make(text);
        (void)p;  // the pool is left open: the thread's exit closes it
    }).join();
    check(g_dtors == 1, "a pool left open at thread exit releases its vouched-for object only");

    // 8. With autorelease switched off nothing is owed.
    g_dtors = 0;
    objc::set_autorelease_enabled(false);
    pool = objc::autorelease_pool_push();
    objc::ObjcObject* off = make(text);
    objc::vouch_unkept(off);
    objc::autorelease_pool_pop(pool);
    objc::set_autorelease_enabled(true);
    check(g_dtors == 0 && objc::retain_count(off) == 1, "nothing is owed with autorelease off");

    // 9. The statistics lines (with the callers of ignored autoreleases) are built from this state: read them in
    // the output; the runner's AddressSanitizer build checks that nothing freed is touched.
    for (int i = 0; i < 3; ++i) objc::autorelease_object(make(text, false));
    machlator::set_min_log_level(machlator::LogLevel::Info);
    objc::log_object_stats(10.0, 600);
    objc::log_object_stats(10.0, 600);

    // 10. An object the game autoreleases itself is owed the same way when its class says so (0.3.68: one call
    // site of Unity's player autoreleased 50-90 strings a frame, and they stayed).
    objc::set_owed_on_autorelease(text, true);
    g_dtors = 0;
    pool = objc::autorelease_pool_push();
    objc::ObjcObject* own = make(text, false);     // alloc + init, autoreleased, used as a label
    objc::autorelease_object(own);
    objc::vouch_unkept(own);
    objc::ObjcObject* quiet = make(text, false);   // autoreleased, never used where nothing keeps it
    objc::autorelease_object(quiet);
    objc::ObjcObject* getter = make(text, false);  // a stored object: retain + autorelease by the game, then a label
    objc::retain_object(getter);
    objc::autorelease_object(getter);
    objc::vouch_unkept(getter);
    objc::ObjcObject* twice = make(text);          // owed by its constructor, then retain + autorelease on top
    objc::retain_object(twice);
    objc::autorelease_object(twice);               // one entry per object: this one is not taken
    objc::vouch_unkept(twice);
    objc::autorelease_pool_pop(pool);
    check(g_dtors == 1, "an autoreleased object used where nothing keeps it is released with its pool");
    check(objc::retain_count(quiet) == 1, "an autoreleased object nobody vouched for stays");
    check(objc::retain_count(getter) == 1, "retain + autorelease of a stored object leaves the owner's reference");
    check(objc::retain_count(twice) == 1, "a second autorelease of an owed object releases nothing more");
    objc::ObjcObject* bare = make(text, false);    // no pool open: as before
    objc::autorelease_object(bare);
    objc::vouch_unkept(bare);
    pool = objc::autorelease_pool_push();
    objc::autorelease_pool_pop(pool);
    check(g_dtors == 1 && objc::retain_count(bare) == 1, "an object autoreleased with no pool open stays");

    // 11. objc_retainAutorelease: the pool takes back the reference it added and no other one (0.3.75: Unity 6 does it
    // before every -UTF8String, 4400 strings a second stayed).
    g_dtors = 0;
    objc::ObjcObject* name = make(text, false);    // the game's own object, held by it all the time
    for (int i = 0; i < 100; ++i) {
        pool = objc::autorelease_pool_push();
        objc::retain_autorelease(name, nullptr);
        objc::retain_autorelease(name, nullptr);
        check(objc::retain_count(name) == 3, "the pool holds its references until it closes");
        objc::autorelease_pool_pop(pool);
    }
    check(g_dtors == 0 && objc::retain_count(name) == 1, "the owner's reference is the only one left");
    pool = objc::autorelease_pool_push();
    objc::retain_autorelease(name, nullptr);
    objc::release_object(name);                    // the owner lets go inside the pool: alive until the pool closes
    check(g_dtors == 0 && objc::retain_count(name) == 1, "the object outlives its owner until the pool closes");
    objc::autorelease_pool_pop(pool);
    check(g_dtors == 1, "and goes with the pool");
    g_dtors = 0;
    pool = objc::autorelease_pool_push();
    objc::ObjcObject* made = make(text);           // owed by its constructor, its text read, then used as a label
    objc::retain_autorelease(made, nullptr);
    objc::vouch_unkept(made);
    objc::ObjcObject* read = make(text);           // the same without the label: stays, as before
    objc::retain_autorelease(read, nullptr);
    objc::autorelease_pool_pop(pool);
    check(g_dtors == 1, "an owed object whose text was read goes with the pool once");
    check(objc::retain_count(read) == 1, "an owed object nobody vouched for keeps its one reference");
    objc::ObjcObject* poolless = make(text, false);
    objc::retain_autorelease(poolless, nullptr);
    check(objc::retain_count(poolless) == 2, "with no pool open the reference stays, as before");
    objc::set_owed_on_autorelease(text, false);

    // 12. drop_factory_ref (0.3.98): an object a constructor of ours returned with one reference of nobody's. It is given
    // back once, only while somebody else holds the object, and only for an object marked so (Control: a dictionary of
    // numbers for every rumble, 821 thousand objects in 35 minutes).
    g_dtors = 0;
    objc::ObjcObject* number = make(text, false);
    objc::mark_factory_ref(number);
    objc::drop_factory_ref(number);
    check(g_dtors == 0 && objc::retain_count(number) == 1, "the only reference is never taken");
    objc::retain_object(number);  // a dictionary holds it
    objc::drop_factory_ref(number);
    check(g_dtors == 0 && objc::retain_count(number) == 1, "held by a container: the constructor's reference goes");
    objc::retain_object(number);  // and a second holder
    objc::drop_factory_ref(number);
    check(g_dtors == 0 && objc::retain_count(number) == 2, "it goes once only");
    objc::release_object(number);
    objc::release_object(number);
    check(g_dtors == 1, "the object goes with its last holder");
    g_dtors = 0;
    objc::ObjcObject* games = make(text, false);  // the game's alloc + init: not marked
    objc::retain_object(games);
    objc::drop_factory_ref(games);
    objc::drop_factory_ref(nullptr);
    check(g_dtors == 0 && objc::retain_count(games) == 2, "an object that was not marked keeps all its references");

    // 13. Both together (Control's rumble, 0.5.23): a literal dictionary that its maker returns autoreleased, read by
    // CoreHaptics and let go by the caller. It goes with the pool, and once only if it is read twice.
    objc::set_owed_on_autorelease(text, true);
    for (const int reads : {1, 2}) {
        g_dtors = 0;
        pool = objc::autorelease_pool_push();
        objc::ObjcObject* dict = make(text, false);
        objc::mark_factory_ref(dict);
        objc::retain_object(dict);      // the maker keeps what the literal returned ...
        objc::autorelease_object(dict); // ... and returns it
        objc::retain_object(dict);      // the caller
        for (int i = 0; i < reads; ++i) {
            objc::drop_factory_ref(dict);
            objc::vouch_unkept(dict);
        }
        check(g_dtors == 0 && objc::retain_count(dict) == 2, "while it is read the caller and the pool hold it");
        objc::release_object(dict);
        check(g_dtors == 0, "the pool still holds it");
        objc::autorelease_pool_pop(pool);
        check(g_dtors == 1, "a pattern dictionary goes with its pool");
    }
    objc::set_owed_on_autorelease(text, false);

    // 14. The pool's rules for strings, data and containers (0.6.75, MACHLATOR_POOL_OBJECTS): what a method hands out at +0
    // goes with its pool unless somebody retained it, vouched for or not; the runtime names the classes, and only classes
    // registered after the rules were set follow them.
    objc::set_pool_rules(true);
    objc::ObjcClass* array = objc::register_class("NSArray", nullptr, sizeof(objc::ObjcObject) + 24);
    objc::ObjcClass* child = objc::register_class("NSMutableArray", array, sizeof(objc::ObjcObject) + 24);
    objc::ObjcClass* other = objc::register_class("OwedTestOther", nullptr, sizeof(objc::ObjcObject) + 24);
    for (objc::ObjcClass* cls : {array, child}) {
        g_dtors = 0;
        pool = objc::autorelease_pool_push();
        make(cls);                                               // handed out, used by nobody
        objc::autorelease_object(make(cls, false));              // the program's own autorelease
        objc::ObjcObject* mine = make(cls);                      // the program keeps this one
        objc::retain_object(mine);
        objc::ObjcObject* owned = make(cls, false);              // alloc + init: the program's
        objc::vouch_unkept(owned);
        check(g_dtors == 0, "rules: nothing goes before the pool closes");
        objc::autorelease_pool_pop(pool);
        check(g_dtors == 2, "rules: both go with the pool");
        check(objc::retain_count(mine) == 1 && objc::retain_count(owned) == 1, "rules: what the program keeps stays");
        objc::release_object(mine);
        objc::release_object(owned);
        check(g_dtors == 4, "rules: and goes with its last release");
    }
    g_dtors = 0;
    pool = objc::autorelease_pool_push();
    objc::ObjcObject* immortal = make(array, false);
    objc::make_immortal(immortal);
    for (int i = 0; i < 5; ++i) objc::autorelease_object(immortal), objc::release_object(immortal);
    objc::ObjcObject* unruled = make(other, false);
    objc::autorelease_object(unruled);
    objc::autorelease_pool_pop(pool);
    check(g_dtors == 0, "rules: constants stay whatever they are sent, and so do objects of other classes");

    // 15. The diagnosis (MACHLATOR_FREED_OBJECTS): a freed object is kept aside and a later use is told, not carried out.
    objc::set_watch_freed(true);
    g_dtors = 0;
    objc::ObjcObject* gone = make(array, false);
    objc::release_object(gone);
    check(g_dtors == 1, "watch: the destructor ran");
    objc::retain_object(gone);
    objc::release_object(gone);
    objc::release_object(gone);
    check(g_dtors == 1, "watch: a use after the last release does not free it again");
    objc::set_watch_freed(false);
    objc::set_pool_rules(false);

    // 16. Encoders leave a pool that does not close once the GPU has finished them (0.7.3, MACHLATOR_SPENT_ENCODERS).
    // Twenty a frame, three frames in flight, in an outermost pool that stays open, or on a thread that has none.
    for (const bool with_pool : {true, false}) {
        g_dtors = 0;
        std::thread([&] {
            void* const whole = with_pool ? objc::autorelease_pool_push() : nullptr;
            objc::ObjcObject* const first = objc::autorelease_object(make(managed, false));  // something else, below
            std::deque<objc::ObjcObject*> in_flight;
            int most = 0;
            for (int i = 0; i < 20000; ++i) {
                in_flight.push_back(make_encoder(managed));
                if (i % 100 == 0) objc::autorelease_object(make(managed, false));  // and between: waits for the pool
                if (in_flight.size() > 60) {
                    finish(in_flight.front());
                    in_flight.pop_front();
                }
                most = std::max(most, i + 1 - g_dtors.load());
            }
            check(most < 1400, "spent: a pool that stays open does not gather encoders");
            check(objc::retain_count(first) == 1, "spent: an object that is no encoder stays");
            for (objc::ObjcObject* o : in_flight) check(objc::retain_count(o) == 2, "spent: one the GPU works on stays");
            check(g_dtors <= 20000 - 60, "spent: nothing else was released");
            for (objc::ObjcObject* o : in_flight) finish(o);
            if (whole) {
                objc::autorelease_pool_pop(whole);
                check(g_dtors == 20201, "spent: the pool releases the rest, each once");
            }
        }).join();
        check(g_dtors == 20201, "spent: and so does the end of a thread without a pool");
    }

    // Pools inside each other: only the innermost is looked at, and the tokens of all stay good.
    g_dtors = 0;
    pool = objc::autorelease_pool_push();
    std::vector<objc::ObjcObject*> below;
    for (int i = 0; i < 900; ++i) below.push_back(make_encoder(managed));
    for (objc::ObjcObject* o : below) finish(o);
    void* const middle = objc::autorelease_pool_push();
    objc::ObjcObject* const in_middle = objc::autorelease_object(make(managed, false));
    void* const innermost = objc::autorelease_pool_push();
    objc::ObjcObject* const in_innermost = objc::autorelease_object(make(managed, false));
    for (int i = 0; i < 5000; ++i) finish(make_encoder(managed));
    check(g_dtors >= 3900 && g_dtors <= 5000, "spent: the innermost pool lets its encoders go");
    bool all_there = true;
    for (objc::ObjcObject* o : below) all_there = all_there && objc::retain_count(o) == 1;
    check(all_there, "spent: an outer pool keeps its own");
    check(objc::retain_count(in_middle) == 1 && objc::retain_count(in_innermost) == 1, "spent: other objects stay in both");
    objc::autorelease_pool_pop(innermost);
    check(g_dtors == 5001 && objc::retain_count(in_middle) == 1, "spent: the innermost pool closes, and nothing below it");
    objc::autorelease_pool_pop(middle);
    check(g_dtors == 5002 && objc::retain_count(below[0]) == 1, "spent: then the middle one");
    for (int i = 0; i < 1000; ++i) finish(make_encoder(managed));
    check(g_dtors > 5900, "spent: the outer pool is the innermost again");
    objc::autorelease_pool_pop(pool);
    check(g_dtors == 6902, "spent: then the outer one");

    // What the program retained is the program's; what the GPU has not finished stays; an outer pool closed first.
    g_dtors = 0;
    pool = objc::autorelease_pool_push();
    objc::ObjcObject* const theirs = make_encoder(managed);
    objc::retain_object(theirs);
    finish(theirs);
    for (int i = 0; i < 3000; ++i) finish(make_encoder(managed));
    check(objc::retain_count(theirs) == 1, "spent: an encoder the program retained keeps the program's reference");
    objc::release_object(theirs);
    std::vector<objc::ObjcObject*> busy;
    const int before = g_dtors;
    for (int i = 0; i < 5000; ++i) busy.push_back(make_encoder(managed));
    check(g_dtors - before <= 1400, "spent: none of those the GPU works on was released");
    all_there = true;
    for (objc::ObjcObject* o : busy) all_there = all_there && objc::retain_count(o) == 2;
    check(all_there, "spent: and they have both references");
    (void)objc::autorelease_pool_push();  // never closed by itself
    for (int i = 0; i < 50; ++i) make_encoder(managed);
    objc::autorelease_pool_pop(pool);
    for (objc::ObjcObject* o : busy) finish(o);
    check(g_dtors == 3001 + 5000, "spent: an outer pool closes the one inside it");
    pool = objc::autorelease_pool_push();
    for (int i = 0; i < 3000; ++i) finish(make_encoder(managed));
    check(g_dtors > 8001 + 1900, "spent: and the next pool works as before");
    objc::autorelease_pool_pop(pool);
    check(g_dtors == 8001 + 3000, "spent: to its end");

    // Encoders made in the outer pool between inner ones that open and close.
    g_dtors = 0;
    pool = objc::autorelease_pool_push();
    for (int i = 0; i < 10000; ++i) {
        finish(make_encoder(managed));
        void* const inside = objc::autorelease_pool_push();
        objc::autorelease_pool_pop(inside);
    }
    check(g_dtors > 8900, "spent: inner pools do not put it off");
    objc::autorelease_pool_pop(pool);
    check(g_dtors == 10000, "spent: and the outer one releases the rest");

    // The runtime's own frame pool inside an outermost pool.
    g_dtors = 0;
    objc::set_frame_pools(true);
    std::thread([&] {
        void* const whole = objc::autorelease_pool_push();
        for (int i = 0; i < 500; ++i) finish(make_encoder(managed));
        objc::autorelease_frame_presented();
        objc::autorelease_pool_pop(objc::autorelease_pool_push());  // opens it
        for (int i = 0; i < 3000; ++i) finish(make_encoder(managed));
        check(g_dtors >= 1900 && g_dtors <= 3000, "spent: the frame pool lets encoders go, what lies below it stays");
        objc::autorelease_frame_presented();
        objc::autorelease_pool_pop(objc::autorelease_pool_push());
        check(g_dtors == 3000, "spent: the frame pool is renewed");
        objc::autorelease_pool_pop(whole);
        check(g_dtors == 3500, "spent: the thread's pool closes");
    }).join();
    objc::set_frame_pools(false);

    // Finished on another thread while the first one goes on.
    g_dtors = 0;
    {
        std::mutex mtx;
        std::deque<objc::ObjcObject*> submitted;
        std::atomic<bool> done{false};
        std::thread gpu([&] {
            for (;;) {
                objc::ObjcObject* o = nullptr;
                const bool last = done.load();
                {
                    std::lock_guard lock(mtx);
                    if (!submitted.empty()) {
                        o = submitted.front();
                        submitted.pop_front();
                    }
                }
                if (o) finish(o);
                else if (last) return;
                else std::this_thread::yield();
            }
        });
        std::thread([&] {
            void* const whole = objc::autorelease_pool_push();
            for (int i = 0; i < 50000; ++i) {
                objc::ObjcObject* const o = make_encoder(managed);
                std::lock_guard lock(mtx);
                submitted.push_back(o);
            }
            objc::autorelease_pool_pop(whole);
        }).join();
        done.store(true);
        gpu.join();
        check(g_dtors == 50000, "spent: each goes once, whoever is last");
    }

    // Switched off: they wait for the pool.
    g_dtors = 0;
    objc::set_spent_leave_pools(false);
    pool = objc::autorelease_pool_push();
    for (int i = 0; i < 5000; ++i) finish(make_encoder(managed));
    check(g_dtors == 0, "spent: switched off, nothing leaves the pool");
    objc::autorelease_pool_pop(pool);
    check(g_dtors == 5000, "spent: until it closes");
    objc::set_spent_leave_pools(true);
    objc::log_object_stats(10.0, 600);

    std::printf("owed objects: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
