// What a C++ program calls for std::atomic's wait and notify and for the mutexes with a time limit. There are no headers here:
// the functions are declared by their names in libc++, and the loops around them are written as its inline code has them.
#include "bench.h"

extern "C" {
int pthread_create(void**, const void*, void* (*)(void*), void*);
int pthread_join(void*, void**);
void* pthread_self(void);
int usleep(unsigned);

long long monitor(const volatile void*) __asm__("__ZNSt3__123__libcpp_atomic_monitorEPVKv");
void wait_for(const volatile void*, long long) __asm__("__ZNSt3__120__libcpp_atomic_waitEPVKvx");
void notify_one(const volatile void*) __asm__("__ZNSt3__123__cxx_atomic_notify_oneEPVKv");
void notify_all(const volatile void*) __asm__("__ZNSt3__123__cxx_atomic_notify_allEPVKv");
#define OWN "KNS_17__cxx_atomic_implIxNS_22__cxx_atomic_base_implIxEEEE"
long long monitor_own(const volatile long long*) __asm__("__ZNSt3__123__libcpp_atomic_monitorEPV" OWN);
void wait_own(const volatile long long*, long long) __asm__("__ZNSt3__120__libcpp_atomic_waitEPV" OWN "x");
void notify_own(const volatile long long*) __asm__("__ZNSt3__123__cxx_atomic_notify_allEPV" OWN);

struct Recursive {
    struct { long sig; char opaque[56]; } mutex;
    struct { long sig; char opaque[40]; } cv;
    size_t count;
    void* owner;
};
struct Timed {
    struct { long sig; char opaque[56]; } mutex;
    struct { long sig; char opaque[40]; } cv;
    bool locked;
};
void* recursive_made(Recursive*) __asm__("__ZNSt3__121recursive_timed_mutexC1Ev");
void* recursive_gone(Recursive*) __asm__("__ZNSt3__121recursive_timed_mutexD1Ev");
void recursive_lock(Recursive*) __asm__("__ZNSt3__121recursive_timed_mutex4lockEv");
bool recursive_try(Recursive*) __asm__("__ZNSt3__121recursive_timed_mutex8try_lockEv");
void recursive_unlock(Recursive*) __asm__("__ZNSt3__121recursive_timed_mutex6unlockEv");
void* timed_made(Timed*) __asm__("__ZNSt3__111timed_mutexC1Ev");
void* timed_gone(Timed*) __asm__("__ZNSt3__111timed_mutexD1Ev");
void timed_lock(Timed*) __asm__("__ZNSt3__111timed_mutex4lockEv");
bool timed_try(Timed*) __asm__("__ZNSt3__111timed_mutex8try_lockEv");
void timed_unlock(Timed*) __asm__("__ZNSt3__111timed_mutex6unlockEv");
}

constexpr int kThreads = 4, kTurns = 2000;

template <typename T> static T load(const volatile T* p) { return __atomic_load_n(p, __ATOMIC_SEQ_CST); }

// The number goes round: each thread waits for its own and passes the next one on.
static int g_turn;
static long long g_own_turn;
static int g_sum;
static void* passes_on(void* arg)
{
    const long me = reinterpret_cast<long>(arg);
    for (int i = 0; i < kTurns; i++) {
        const int mine = i * kThreads + static_cast<int>(me);
        for (int seen; (seen = load(&g_turn)) != mine;) {
            const long long at = monitor(&g_turn);
            if (load(&g_turn) == seen) wait_for(&g_turn, at);
        }
        g_sum++;
        __atomic_store_n(&g_turn, mine + 1, __ATOMIC_SEQ_CST);
        if (i & 1) notify_all(&g_turn);
        else notify_one(&g_turn);
    }
    for (int i = 0; i < kTurns; i++) {
        const long long mine = static_cast<long long>(i) * kThreads + me;
        for (long long seen; (seen = monitor_own(&g_own_turn)) != mine;) wait_own(&g_own_turn, seen);
        g_sum++;
        __atomic_store_n(&g_own_turn, mine + 1, __ATOMIC_SEQ_CST);
        notify_own(&g_own_turn);
    }
    return nullptr;
}

static Recursive g_recursive;
static Timed g_timed;
static int g_inside, g_inside_timed, g_wrong;
static long g_count, g_count_timed;
static void* takes_both(void*)
{
    for (int i = 0; i < kTurns; i++) {
        recursive_lock(&g_recursive);
        recursive_lock(&g_recursive);
        if (!recursive_try(&g_recursive)) g_wrong++;
        if (__atomic_add_fetch(&g_inside, 1, __ATOMIC_SEQ_CST) != 1) g_wrong++;
        g_count++;
        __atomic_sub_fetch(&g_inside, 1, __ATOMIC_SEQ_CST);
        for (int n = 0; n < 3; n++) recursive_unlock(&g_recursive);
        if ((i & 3) || !timed_try(&g_timed)) timed_lock(&g_timed);
        if (__atomic_add_fetch(&g_inside_timed, 1, __ATOMIC_SEQ_CST) != 1) g_wrong++;
        g_count_timed++;
        __atomic_sub_fetch(&g_inside_timed, 1, __ATOMIC_SEQ_CST);
        timed_unlock(&g_timed);
    }
    return nullptr;
}
static void* tries(void* arg)
{
    *static_cast<int*>(arg) = recursive_try(&g_recursive) || timed_try(&g_timed);
    return nullptr;
}

static void in_threads(void* (*fn)(void*))
{
    void* t[kThreads];
    for (long i = 0; i < kThreads; i++) pthread_create(&t[i], nullptr, fn, reinterpret_cast<void*>(i));
    for (void* one : t) pthread_join(one, nullptr);
}

extern "C" int main()
{
    in_threads(passes_on);
    check(g_turn == kThreads * kTurns && g_own_turn == kThreads * kTurns && g_sum == 2 * kThreads * kTurns,
          "atomics: every thread was woken for its turn");
    int never = 1;
    const long long at = monitor(&never);
    notify_all(&never);
    wait_for(&never, at);
    check(true, "a notify before the wait is not slept through");

    recursive_made(&g_recursive);
    timed_made(&g_timed);
    recursive_lock(&g_recursive);
    recursive_lock(&g_recursive);
    timed_lock(&g_timed);
    check(g_recursive.count == 2 && g_recursive.owner == pthread_self() && g_timed.locked, "their fields as libc++'s own code reads them");
    int got = 1;
    void* t = nullptr;
    pthread_create(&t, nullptr, tries, &got);
    pthread_join(t, nullptr);
    check(!got, "another thread does not get them");
    recursive_unlock(&g_recursive);
    pthread_create(&t, nullptr, tries, &got);
    pthread_join(t, nullptr);
    check(!got, "nor after one unlock of two");
    recursive_unlock(&g_recursive);
    timed_unlock(&g_timed);
    check(!g_recursive.count && !g_recursive.owner && !g_timed.locked, "free again");
    in_threads(takes_both);
    check(!g_wrong && g_count == kThreads * kTurns && g_count_timed == kThreads * kTurns, "one thread at a time");
    recursive_gone(&g_recursive);
    timed_gone(&g_timed);
    return finish();
}
