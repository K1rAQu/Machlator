// A framebuffer object that one thread makes and binds and another draws into, with one context on both, as Macs allow it: Unity 4
// in full screen with a resolution other than the screen's. The program has one binding, whoever asks.
#if defined(__i386__)
#include "../programs32/mac32.h"
#define finish done
#else
#include "bench.h"
#endif
typedef struct Context* CGLContextObj;
typedef struct Format* CGLPixelFormatObj;
int CGLChoosePixelFormat(const int*, CGLPixelFormatObj*, int*);
int CGLCreateContext(CGLPixelFormatObj, CGLContextObj, CGLContextObj*);
int CGLDestroyContext(CGLContextObj);
int CGLSetCurrentContext(CGLContextObj);
int CGLFlushDrawable(CGLContextObj);
int CGLLockContext(CGLContextObj);
int CGLUnlockContext(CGLContextObj);
int CGLSetFullScreen(CGLContextObj);
void glGetIntegerv(uint32_t, int*);
void glGenFramebuffersEXT(int, uint32_t*);
void glBindFramebufferEXT(uint32_t, uint32_t);
void glDeleteFramebuffersEXT(int, const uint32_t*);
void glBindFramebuffer(uint32_t, uint32_t);
void glClear(uint32_t);
void* dispatch_semaphore_create(long);
long dispatch_semaphore_signal(void*);
long dispatch_semaphore_wait(void*, unsigned long long);
int pthread_create(void**, const void*, void* (*)(void*), void*);
int pthread_join(void*, void**);

enum { kBoth = 0x8D40, kRead = 0x8CA8, kDraw = 0x8CA9, kDrawBinding = 0x8CA6, kReadBinding = 0x8CAA, kAsItIs = 0xBE73 };
static CGLContextObj g_context;
static uint32_t g_canvas[2];
static void *g_mine, *g_yours;

static int asked(uint32_t what)
{
    int id = -1;
    glGetIntegerv(what, &id);
    return id;
}
static void turn(void* give, void* take)
{
    dispatch_semaphore_signal(give);
    dispatch_semaphore_wait(take, ~0ull);
}
static void* painter(void* p)
{
    check(CGLSetCurrentContext(g_context) == 0, "the thread that draws has the first one's context");
    check(asked(kAsItIs) == (int)g_canvas[0], "the framebuffer object the first thread has bound is bound here");
    check(asked(kDrawBinding) == (int)g_canvas[0] && asked(kReadBinding) == (int)g_canvas[0], "and named when asked for");
    glBindFramebufferEXT(kBoth, 0);
    check(asked(kDrawBinding) == 0, "the screen is bound in its place");
    CGLFlushDrawable(g_context);
    check(asked(kDrawBinding) == 0, "and stays it after the frame");
    turn(g_mine, g_yours);  // 1
    check(asked(kDrawBinding) == (int)g_canvas[1] && asked(kReadBinding) == 0, "one bound meanwhile for drawing only");
    glBindFramebuffer(kRead, g_canvas[0]);
    turn(g_mine, g_yours);  // 2
    glClear(0x4000);
    check(asked(kAsItIs) == (int)g_canvas[0], "a clear finds what the other thread has bound");
    CGLFlushDrawable(g_context);
    turn(g_mine, g_yours);  // 3
    CGLLockContext(g_context);
    check(asked(kAsItIs) == 0, "one deleted over there is bound no more, with the lock on the context");
    CGLUnlockContext(g_context);
    glBindFramebufferEXT(kBoth, g_canvas[1]);
    dispatch_semaphore_signal(g_mine);
    return NULL;  // ends with the context and a binding
}

int main(void)
{
    const int want[] = {8 /* color */, 24, 12 /* depth */, 24, 5 /* double buffer */, 0};
    CGLPixelFormatObj format = NULL;
    int count = 0;
    check(CGLChoosePixelFormat(want, &format, &count) == 0 && CGLCreateContext(format, NULL, &g_context) == 0, "a context");
    CGLSetFullScreen(g_context);
    check(CGLSetCurrentContext(g_context) == 0 && asked(kDrawBinding) == 0, "nothing but the screen is bound");
    glGenFramebuffersEXT(2, g_canvas);
    check(g_canvas[0] && g_canvas[1] && g_canvas[0] != g_canvas[1], "two framebuffer objects");
    glBindFramebufferEXT(kBoth, g_canvas[0]);
    g_mine = dispatch_semaphore_create(0), g_yours = dispatch_semaphore_create(0);
    void* thread;
    pthread_create(&thread, NULL, painter, NULL);

    dispatch_semaphore_wait(g_mine, ~0ull);
    check(asked(kDrawBinding) == 0, "what the other thread has bound is bound here");
    glBindFramebufferEXT(kDraw, g_canvas[1]);
    turn(g_yours, g_mine);  // 1
    check(asked(kDrawBinding) == (int)g_canvas[1] && asked(kReadBinding) == (int)g_canvas[0], "one for drawing, one for reading, each from its thread");
    glBindFramebufferEXT(kBoth, g_canvas[0]);
    turn(g_yours, g_mine);  // 2
    glDeleteFramebuffersEXT(1, &g_canvas[0]);
    check(asked(kDrawBinding) == 0, "a deleted one is not bound");
    turn(g_yours, g_mine);  // 3
    pthread_join(thread, NULL);
    check(asked(kDrawBinding) == (int)g_canvas[1], "what a thread has bound outlives it");
    glBindFramebufferEXT(kBoth, 0);
    check(asked(kDrawBinding) == 0 && CGLFlushDrawable(g_context) == 0, "the first thread draws on alone");
    CGLSetCurrentContext(NULL);
    check(CGLDestroyContext(g_context) == 0, "the end of the context");
    return finish();
}
