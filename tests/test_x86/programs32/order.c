// Which accesses of 32-bit code are kept in order (the bench counts them in the emitted code: run_32bit_test.py, order_check).
//
#include "mac32.h"
int pthread_create(void**, const void*, void* (*)(void*), void*);
int pthread_join(void*, void**);

int g_GIsThreadedRendering __asm__("_GIsThreadedRendering") = 0;  // what the Unreal 3 module looks for
static volatile unsigned g_shared[64];

// Arguments and locals in the frame alone.
__attribute__((noinline)) unsigned frame_only(unsigned a, unsigned b)
{
    volatile unsigned local[4];
    local[0] = a, local[1] = b;
    local[2] = local[0] + local[1];
    local[3] = local[2] ^ a;
    return local[3] + local[2];
}
// The program's memory: two loads and two stores to be ordered.
__attribute__((noinline)) unsigned shared_only(volatile unsigned* p)
{
    p[0] = p[1] + 1;
    p[2] = p[3] + 1;
    return 0;
}
// ebp for something else than the frame.
__attribute__((noinline)) unsigned other_base(volatile unsigned* p)
{
    unsigned r;
    __asm__ volatile("pushl %%ebp\n\tmovl %1, %%ebp\n\tmovl (%%ebp), %%eax\n\tmovl %%eax, 4(%%ebp)\n\tpopl %%ebp" : "=&a"(r) : "r"(p) : "memory");
    return r;
}
// The same accesses as shared_only's, in a function whose order is kept.
__attribute__((noinline)) unsigned kept_one(volatile unsigned* p) __asm__("__ZN11FRingBuffer8kept_oneEv");
__attribute__((noinline)) unsigned kept_one(volatile unsigned* p)
{
    p[0] = p[1] + 1;
    p[2] = p[3] + 1;
    return 0;
}
__attribute__((noinline)) unsigned after_kept(volatile unsigned* p)
{
    p[4] = p[5] + 1;
    return 0;
}

static void* turn(void* p)
{
    unsigned sum = 0;
    for (unsigned i = 0; i < 200; i++) {
        sum += frame_only(i, 3) + shared_only(g_shared) + other_base(g_shared + 8) + kept_one(g_shared + 16) + after_kept(g_shared + 24);
    }
    return (void*)(unsigned long)(sum | 1);
}

int main(int argc, char** argv)
{
    void* thread;
    void* got = 0;
    printf("AT frame_only %#lx\nAT shared_only %#lx\nAT other_base %#lx\nAT kept_one %#lx\nAT after_kept %#lx\n", (unsigned long)frame_only,
            (unsigned long)shared_only, (unsigned long)other_base, (unsigned long)kept_one, (unsigned long)after_kept);
    shared_only(g_shared), kept_one(g_shared + 16);  // once while there is no second thread: made anew when there is
    check(frame_only(5, 3) == ((8u ^ 5u) + 8u), "locals and arguments in the frame");
    pthread_create(&thread, 0, turn, 0);
    pthread_join(thread, &got);
    void* const here = turn(0);
    check(got && here, "both threads are through");
    check(g_shared[0] == g_shared[1] + 1 && g_shared[16] == g_shared[17] + 1 && g_shared[28] == g_shared[29] + 1, "what they wrote is there");
    return done();
}
