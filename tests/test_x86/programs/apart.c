// A program whose main thread makes the context and keeps it, while a thread of its own does all the drawing with it (Unreal Engine 3 on
// a Mac; gfx::gl::set_drawn_apart). That thread has what the main one has left bound, and the main one gets it back the same way.
#include "bench.h"
typedef struct Context* CGLContextObj;
typedef struct Format* CGLPixelFormatObj;
int CGLChoosePixelFormat(const int*, CGLPixelFormatObj*, int*);
int CGLCreateContext(CGLPixelFormatObj, CGLContextObj, CGLContextObj*);
int CGLSetCurrentContext(CGLContextObj);
CGLContextObj CGLGetCurrentContext(void);
int CGLFlushDrawable(CGLContextObj);
int CGLSetFullScreen(CGLContextObj);
void glGenBuffers(int, uint32_t*);
void glBindBuffer(uint32_t, uint32_t);
void glBufferData(uint32_t, long, const void*, uint32_t);
void* glMapBuffer(uint32_t, uint32_t);
unsigned char glUnmapBuffer(uint32_t);
void glGetIntegerv(uint32_t, int*);
void* dispatch_semaphore_create(long);
long dispatch_semaphore_signal(void*);
long dispatch_semaphore_wait(void*, unsigned long long);
int pthread_create(void**, const void*, void* (*)(void*), void*);
int pthread_join(void*, void**);
int usleep(uint32_t);
typedef struct { long sig; char rest[56]; } Mutex;
typedef struct { long sig; char rest[40]; } Cond;
int pthread_mutex_lock(Mutex*);
int pthread_mutex_unlock(Mutex*);
int pthread_cond_signal(Cond*);
int pthread_cond_wait(Cond*, Mutex*);
unsigned long long clock_gettime_nsec_np(int);
void bench_drawn_apart(int);  // what a game's profile reads in the program

enum { kArray = 0x8892, kArrayBinding = 0x8894, kWriteOnly = 0x88B9, kRounds = 6 };
static CGLContextObj g_context;
static uint32_t g_buffers[2];
static void *g_has_it, *g_may_end;
static Mutex g_mutex = {0x32AAABA7, {0}};
static Cond g_cond = {0x3CB0B1BB, {0}};
static volatile int g_ended, g_asks;
static int bound(void)
{
    int id = -1;
    glGetIntegerv(kArrayBinding, &id);
    return id;
}
static int maps(void)
{
    glBindBuffer(kArray, g_buffers[0]);
    char* const at = glMapBuffer(kArray, kWriteOnly);
    glUnmapBuffer(kArray);
    return at != NULL;
}
static void* loader(void* p)
{
    check(CGLSetCurrentContext(g_context) == 0 && CGLGetCurrentContext() == g_context && bound() == 0, (const char*)p);
    check(maps(), "and the objects are there");
    return NULL;
}
static void* leaver(void* p)
{
    check(CGLSetCurrentContext(g_context) == 0 && bound() == (int)g_buffers[0], "a context the main thread has left is any thread's");
    return NULL;
}
static void on_a_thread(void* (*what)(void*), const char* text)
{
    void* thread;
    pthread_create(&thread, NULL, what, (void*)text);
    pthread_join(thread, NULL);
}
static void* painter(void* p)
{
    const int round = (int)(long)p, left = (int)g_buffers[round & 1], mine = (int)g_buffers[!(round & 1)];
    char what[120];
    g_asks = 1;
    const unsigned long long from = clock_gettime_nsec_np(4);
    const int r = CGLSetCurrentContext(g_context);
    const unsigned long long took = clock_gettime_nsec_np(4) - from;
    snprintf(what, sizeof what, "round %d: the thread that draws has what the main one left bound (after %.1f ms)", round, took / 1e6);
    check(r == 0 && bound() == left && took < 1000000000, what);
    for (int i = 0; i < 3; i++) CGLFlushDrawable(g_context);
    glBindBuffer(kArray, (uint32_t)mine);
    dispatch_semaphore_signal(g_has_it);
    dispatch_semaphore_wait(g_may_end, ~0ull);
    check(bound() == mine, "its state stays while the main thread works");
    CGLFlushDrawable(g_context);
    CGLSetCurrentContext(NULL);
    pthread_mutex_lock(&g_mutex);
    g_ended = 1;
    pthread_cond_signal(&g_cond);
    pthread_mutex_unlock(&g_mutex);
    return NULL;
}

int main(void)
{
    bench_drawn_apart(0);
    g_has_it = dispatch_semaphore_create(0), g_may_end = dispatch_semaphore_create(0);
    const int want[] = {99 /* profile */, 0x3200, 8 /* color */, 24, 5 /* double buffer */, 0};
    CGLPixelFormatObj format = NULL;
    int count = 0;
    check(CGLChoosePixelFormat(want, &format, &count) == 0 && CGLCreateContext(format, NULL, &g_context) == 0, "a context");
    CGLSetCurrentContext(g_context);
    CGLSetFullScreen(g_context);
    glGenBuffers(2, g_buffers);
    for (int i = 1; i >= 0; i--) {
        glBindBuffer(kArray, g_buffers[i]);
        glBufferData(kArray, 64, NULL, 0x88E4);
    }
    CGLFlushDrawable(g_context);
    on_a_thread(loader, "a thread that loads has a state of its own");
    usleep(2000);
    check(bound() == (int)g_buffers[0], "the main thread keeps the context through a sleep");
    for (int round = 0; round < kRounds; round++) {
        const int after = (int)g_buffers[!(round & 1)];
        void* thread;
        g_ended = g_asks = 0;
        bench_drawn_apart(1);
        pthread_create(&thread, NULL, painter, (void*)(long)round);
        // The main thread sleeps, mostly before the other one asks; looks again and again under a lock; or works for a while.
        if (round % 3 == 1) while (!g_asks) pthread_mutex_lock(&g_mutex), pthread_mutex_unlock(&g_mutex);
        if (round % 3 == 2) for (const unsigned long long from = clock_gettime_nsec_np(4); clock_gettime_nsec_np(4) - from < 30000000;) {}
        dispatch_semaphore_wait(g_has_it, ~0ull);
        check(CGLGetCurrentContext() == g_context && bound() != after, "the main thread is not told that it has left it");
        check(maps(), "and reaches the objects");
        if (round == 2) on_a_thread(loader, "a thread that loads meanwhile has a state of its own too");
        bench_drawn_apart(0);
        dispatch_semaphore_signal(g_may_end);
        if (round & 1) {
            pthread_mutex_lock(&g_mutex);
            while (!g_ended) pthread_cond_wait(&g_cond, &g_mutex);
            check(bound() == after, "woken by its end, the main thread has the context again");
            pthread_mutex_unlock(&g_mutex);
            pthread_join(thread, NULL);
        } else {
            pthread_join(thread, NULL);
            check(bound() == after, "after its end the main thread has the context again");
        }
        CGLFlushDrawable(g_context);
    }
    on_a_thread(loader, "a thread that loads after all that has a state of its own");
    CGLSetCurrentContext(NULL);
    on_a_thread(leaver, NULL);
    return finish();
}
