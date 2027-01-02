// Threads on memory the program has brought (pthread_attr_setstack): Tomb Raider starts its main thread so, and the call was missing.
#include "bench.h"
typedef struct { long sig; char opaque[56]; } Attr;
typedef void* Thread;
int pthread_attr_init(Attr*);
int pthread_attr_destroy(Attr*);
int pthread_attr_setstacksize(Attr*, size_t);
int pthread_attr_setstack(Attr*, void*, size_t);
int pthread_attr_getstack(const Attr*, void**, size_t*);
int pthread_create(Thread*, const Attr*, void* (*)(void*), void*);
int pthread_join(Thread, void**);
Thread pthread_self(void);
void* pthread_get_stackaddr_np(Thread);
size_t pthread_get_stacksize_np(Thread);
void* mmap(void*, size_t, int, int, int, long);
int munmap(void*, size_t);

static char *g_lo, *g_hi;
static int g_on_it, g_says_so;
static int deep(int n)
{
    volatile char room[512];
    room[0] = (char)n;
    return n ? deep(n - 1) + room[0] - (char)n : (int)((char*)&room[0] >= g_lo && (char*)&room[0] < g_hi);
}
static void* body(void* p)
{
    char here = 0;
    char* const top = (char*)pthread_get_stackaddr_np(pthread_self());
    g_on_it = &here >= g_lo && &here < g_hi && deep(60) == 1;
    g_says_so = top <= g_hi && top > &here && top - pthread_get_stacksize_np(pthread_self()) <= &here;
    return p;
}
// whether the thread ran at all and joined; where it ran is in g_on_it
static int run_on(size_t size)
{
    Attr a;
    Thread t = 0;
    void *value = 0, *base = 0;
    size_t has = 0;
    g_lo = (char*)mmap(0, size, 3, 0x1002, -1, 0);
    g_hi = g_lo + size;
    g_on_it = g_says_so = 0;
    int good = pthread_attr_init(&a) == 0 && pthread_attr_setstack(&a, g_lo, size) == 0;
    good &= pthread_attr_getstack(&a, &base, &has) == 0 && base == g_lo && has == size;
    good &= pthread_create(&t, &a, body, &good) == 0 && pthread_join(t, &value) == 0 && value == &good;
    good &= pthread_attr_destroy(&a) == 0;
    return munmap(g_lo, size) == 0 && good;
}

// A thread that names only how much it needs. The least macOS takes is 8 KB for an Intel program and 16 KB for an arm64 one;
// FMOD Ex asks for the former, and without that thread no stream of Tomb Raider's opening ever opened.
static int run_with(size_t size)
{
    Attr a;
    Thread t = 0;
    void* value = 0;
    int good = pthread_attr_init(&a) == 0 && pthread_attr_setstacksize(&a, size) == 0;
    good &= pthread_create(&t, &a, body, &good) == 0 && pthread_join(t, &value) == 0 && value == &good;
    return pthread_attr_destroy(&a) == 0 && good;
}

int main(void)
{
#if defined(__x86_64__)
    const size_t least = 8192;
#else
    const size_t least = 16384;
#endif
    Attr a;
    for (int i = 0; i < 3; i++) {
        check(run_on(4u << 20), "a thread with a stack of the program's own");
        check(g_on_it, "runs on it");
        check(g_says_so, "and says so");
    }
    check(run_on(128u << 10), "one with a small stack runs as well");
#if defined(__x86_64__)
    check(g_on_it && g_says_so, "on it: nothing of the system's is there");
#endif
    check(run_with(least) && run_with(2 * least) && run_with(1u << 20), "the smallest stack macOS allows is enough for a thread");
    pthread_attr_init(&a);
    check(pthread_attr_setstacksize(&a, least / 2) == 22 && pthread_attr_setstacksize(&a, 0) == 22, "a smaller one is refused");
    check(pthread_attr_setstack(&a, 0, 1u << 20) == 22 && pthread_attr_setstack(&a, (void*)0x100000001, 1u << 20) == 22 &&
              pthread_attr_setstack(&a, (void*)0x100000000, 100) == 22,
          "what is no stack is refused");
    pthread_attr_destroy(&a);
    return finish();
}
