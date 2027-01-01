// Values that lie across the borders of 16 bytes, read and written by several threads at the same moment through code none of them
// has run before. A translated access is made for the usual case, and the place is changed when the first such value comes: a
// thread that comes by while another one changes it must find either the old code or the whole new one.
#include "bench.h"

int pthread_create(void**, const void*, void* (*)(void*), void*);
int pthread_join(void*, void**);

enum { kThreads = 4, kPlaces = 64, kRounds = 40 };
typedef unsigned short uint16;
typedef struct { unsigned char bytes[128] __attribute__((aligned(64))); } Block;

// Each of them has instructions of its own.
#define PLACE(n)                                                                                       \
    __attribute__((noinline)) static uint64_t place_##n(volatile unsigned char* p)                     \
    {                                                                                                  \
        uint64_t a = *(volatile uint64_t*)p;                                                           \
        uint32_t b = *(volatile uint32_t*)(p + 32);                                                    \
        uint16 c = *(volatile uint16*)(p + 48);                                                        \
        *(volatile uint64_t*)(p + 64) = a + n;                                                         \
        *(volatile uint32_t*)(p + 80) = b ^ n;                                                         \
        *(volatile uint16*)(p + 96) = (uint16)(c + n);                                                 \
        return a * 3 + b + c + n;                                                                      \
    }
#define FOUR(n) PLACE(n##0) PLACE(n##1) PLACE(n##2) PLACE(n##3)
#define NAMES(n) place_##n##0, place_##n##1, place_##n##2, place_##n##3
FOUR(1) FOUR(2) FOUR(3) FOUR(4) FOUR(5) FOUR(6) FOUR(7) FOUR(8)
FOUR(11) FOUR(12) FOUR(13) FOUR(14) FOUR(15) FOUR(16) FOUR(17) FOUR(18)
static uint64_t (*const g_places[kPlaces])(volatile unsigned char*) = {
    NAMES(1), NAMES(2), NAMES(3), NAMES(4), NAMES(5), NAMES(6), NAMES(7), NAMES(8),
    NAMES(11), NAMES(12), NAMES(13), NAMES(14), NAMES(15), NAMES(16), NAMES(17), NAMES(18)};
static const int g_added[8] = {10, 20, 30, 40, 50, 60, 70, 80};

static volatile int g_here[kPlaces];
static int g_wrong[kThreads];

static int added(int place) { return (place < 32 ? g_added[place / 4] : g_added[place / 4 - 8] + 100) + place % 4; }

static void* worker(void* arg)
{
    const int me = (int)(long)arg;
    Block b;
    for (int place = 0; place < kPlaces; ++place) {
        const uint64_t n = (uint64_t)added(place);
        __sync_fetch_and_add(&g_here[place], 1);
        while (g_here[place] < kThreads) {}
        for (int round = 0; round < kRounds; ++round) {
            const int at = (round + 9 + me) % 16;  // the first ones lie across a border
            for (int i = 0; i < 128; ++i) b.bytes[i] = (unsigned char)(i * 7 + round + me);
            uint64_t a, a2;
            uint32_t c, c2;
            uint16 d, d2;
            memcpy(&a, b.bytes + at, 8);
            memcpy(&c, b.bytes + at + 32, 4);
            memcpy(&d, b.bytes + at + 48, 2);
            const uint64_t got = g_places[place](b.bytes + at);
            memcpy(&a2, b.bytes + at + 64, 8);
            memcpy(&c2, b.bytes + at + 80, 4);
            memcpy(&d2, b.bytes + at + 96, 2);
            if (got != a * 3 + c + d + n || a2 != a + n || c2 != (c ^ (uint32_t)n) || d2 != (uint16)(d + n)) g_wrong[me]++;
        }
    }
    return NULL;
}

int main(void)
{
    void* threads[kThreads];
    for (long i = 0; i < kThreads; ++i) check(pthread_create(&threads[i], NULL, worker, (void*)i) == 0, "a thread");
    int wrong = 0;
    for (int i = 0; i < kThreads; ++i) pthread_join(threads[i], NULL), wrong += g_wrong[i];
    check(wrong == 0, "values across a border of 16 bytes, through new code on every thread at once");
    return finish();
}
