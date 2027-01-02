// One OpenGL context current on two threads, as Macs allow it, and the OpenGL functions asked for by name the old way.
#include "bench.h"
typedef struct Context* CGLContextObj;
typedef struct Format* CGLPixelFormatObj;
int CGLChoosePixelFormat(const int*, CGLPixelFormatObj*, int*);
int CGLDestroyPixelFormat(CGLPixelFormatObj);
int CGLCreateContext(CGLPixelFormatObj, CGLContextObj, CGLContextObj*);
int CGLDestroyContext(CGLContextObj);
int CGLSetCurrentContext(CGLContextObj);
CGLContextObj CGLGetCurrentContext(void);
int CGLFlushDrawable(CGLContextObj);
int CGLLockContext(CGLContextObj);
int CGLUnlockContext(CGLContextObj);
int CGLSetFullScreen(CGLContextObj);
int CGLQueryRendererInfo(unsigned, void**, int*);
int CGLDescribeRenderer(void*, int, int, int*);
int CGLDestroyRendererInfo(void*);
int CGLSetParameter(CGLContextObj, int, const int*);
int CGLGetParameter(CGLContextObj, int, int*);
int CGLEnable(CGLContextObj, int);
int CGLDisable(CGLContextObj, int);
int CGLIsEnabled(CGLContextObj, int, int*);
void glGenBuffers(int, uint32_t*);
void glBindBuffer(uint32_t, uint32_t);
void glBufferData(uint32_t, long, const void*, uint32_t);
void* glMapBuffer(uint32_t, uint32_t);
unsigned char glUnmapBuffer(uint32_t);
void glGetIntegerv(uint32_t, int*);
uint32_t glCreateShader(uint32_t);
void glShaderSource(uint32_t, int, const char* const*, const int*);
void glCompileShader(uint32_t);
void glGetShaderiv(uint32_t, uint32_t, int*);
void glFlush(void);
void glClearColor(float, float, float, float);
void glGenVertexArrays(int, uint32_t*);
void glBindVertexArray(uint32_t);
void glDeleteVertexArrays(int, const uint32_t*);
unsigned char glIsVertexArray(uint32_t);
void glGenQueries(int, uint32_t*);
void glBeginQueryARB(uint32_t, uint32_t);
void glEndQueryARB(uint32_t);
void glGetQueryObjectuivARB(uint32_t, uint32_t, uint32_t*);
void glGenFramebuffers(int, uint32_t*);
void glBindFramebuffer(uint32_t, uint32_t);
void glVertexAttribPointer(uint32_t, int, uint32_t, unsigned char, int, const void*);
void glPixelStorei(uint32_t, int);
uint32_t glGetError(void);
void glClear(uint32_t);
void glReadPixels(int, int, int, int, uint32_t, uint32_t, void*);
uint32_t glCheckFramebufferStatus(uint32_t);
void* dispatch_semaphore_create(long);
long dispatch_semaphore_signal(void*);
long dispatch_semaphore_wait(void*, unsigned long long);
int NSIsSymbolNameDefined(const char*);
void* NSLookupAndBindSymbol(const char*);
void* NSAddressOfSymbol(void*);
int pthread_create(void**, const void*, void* (*)(void*), void*);
int pthread_join(void*, void**);
int usleep(uint32_t);
int sched_yield(void);
typedef struct { long sig; char rest[56]; } Mutex;
int pthread_mutex_lock(Mutex*);
int pthread_mutex_unlock(Mutex*);
int pthread_mutex_trylock(Mutex*);
unsigned long long clock_gettime_nsec_np(int);

enum { kArray = 0x8892, kArrayBinding = 0x8894, kWriteOnly = 0x88B9 };
static CGLContextObj g_context, g_other;
static uint32_t g_buffer;

static int bound(void)
{
    int id = -1;
    glGetIntegerv(kArrayBinding, &id);
    return id;
}
static int compiles(void)
{
    const char* const text = "#version 150\nvoid main() { gl_Position = vec4(0.0); }\n";
    const uint32_t shader = glCreateShader(0x8B31);
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    int done = 0;
    glGetShaderiv(shader, 0x8B81, &done);
    return shader && done;
}
static void* second_thread(void* p)
{
    check(CGLGetCurrentContext() == NULL, "a new thread has no context");
    check(CGLSetCurrentContext(g_context) == 0, "the context of another thread becomes current here too");
    check(CGLSetCurrentContext(g_context) == 0 && CGLGetCurrentContext() == g_context, "asked for twice, it is the one told");
    CGLLockContext(g_context);
    check(compiles(), "a shader is compiled through it");
    check(bound() == 0, "the first thread's bindings are its own");
    glBindBuffer(kArray, g_buffer);
    char* const at = glMapBuffer(kArray, kWriteOnly);
    check(at && at[0] == 7, "the first thread's buffer is here");
    if (at) at[1] = 9;
    glUnmapBuffer(kArray);
    CGLUnlockContext(g_context);
    check(CGLSetCurrentContext(g_other) == 0 && CGLGetCurrentContext() == g_other && bound() == 0, "another context follows");
    if (p) CGLSetCurrentContext(g_context);  // the thread ends with it
    return NULL;
}
// The thread that draws while the first one keeps the context, as Unity's does: it has a screen of its own to draw into, and
// what it shows is the context's picture.
static void* g_ready[2];
static uint32_t g_shader;
static int painted(float red, float green)
{
    unsigned char p[4] = {9, 9, 9, 9};
    glClearColor(red, green, 0, 1);
    glClear(0x4000);
    glReadPixels(3, 3, 1, 1, 0x1908, 0x1401, p);
    if (p[0] == 9 && p[2] == 9) return 1;  // an OpenGL that draws nothing
    return p[0] == (red > 0 ? 255 : 0) && p[1] == (green > 0 ? 255 : 0) && p[2] == 0;
}
static uint32_t compile(const char* text)
{
    const uint32_t shader = glCreateShader(0x8B31);
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    return shader;
}
static void* painter(void* p)
{
    check(CGLSetCurrentContext(g_context) == 0, "a thread that draws makes the first thread's context current");
    check(glCheckFramebufferStatus(0x8D40) == 0x8CD5, "it has a framebuffer 0");
    check(painted(1, 0), "it draws");
    CGLFlushDrawable(g_context);
    check(painted(0, 1) && glCheckFramebufferStatus(0x8D40) == 0x8CD5, "and goes on after its first frame");
    glBindBuffer(kArray, g_buffer);
    CGLFlushDrawable(g_context);
    check(CGLGetCurrentContext() == g_context && bound() == (int)g_buffer, "with the state it had");
    // Nothing here asks for an answer: the other thread does, and what this one asked for has been done by then.
    g_shader = compile("#version 150\nvoid main() { gl_Position = vec4(0.0); }\n");
    dispatch_semaphore_signal(g_ready[0]);
    dispatch_semaphore_wait(g_ready[1], ~0ull);
    check(painted(1, 1), "it draws while the first thread uses the context too");
    CGLFlushDrawable(g_context);
    return NULL;  // ends with it
}
static void frames_of_another_thread(void)
{
    g_ready[0] = dispatch_semaphore_create(0), g_ready[1] = dispatch_semaphore_create(0);
    CGLSetFullScreen(g_context);
    CGLSetCurrentContext(g_context);
    check(glCheckFramebufferStatus(0x8D40) == 0x8CD5 && painted(0, 0), "a context with a screen has a framebuffer 0");
    glBindBuffer(kArray, 0);
    void* thread;
    pthread_create(&thread, NULL, painter, NULL);
    dispatch_semaphore_wait(g_ready[0], ~0ull);
    int done = 0;
    glGetShaderiv(g_shader, 0x8B81, &done);
    check(done, "a shader the other thread has just asked to compile is compiled");
    check(CGLGetCurrentContext() == g_context && bound() == 0, "the first thread's own state stays with it");
    dispatch_semaphore_signal(g_ready[1]);
    pthread_join(thread, NULL);
    check(CGLSetCurrentContext(g_context) == 0 && painted(1, 0), "the first thread draws after the other has ended");
    CGLFlushDrawable(g_context);
    CGLSetCurrentContext(NULL);
    check(CGLSetCurrentContext(g_context) == 0 && glCheckFramebufferStatus(0x8D40) == 0x8CD5 && painted(0, 1), "and takes it again");
}
// A number of pixels of the program's own for framebuffer 0, which the system shows over the whole view.
static void surface_size(void)
{
    enum { kSize = 304, kOn = 305 };
    const int want[2] = {1024, 768}, other[2] = {1280, 720}, none[2] = {0, 0};
    int before[2] = {-1, -1}, now[2] = {-1, -1}, told[2] = {0, 0}, on = -1;
    glGetIntegerv(0xBE72, before);  // the bench's own question
    if (before[0] < 0) return;
    check(before[0] >= 320 && CGLIsEnabled(g_context, kOn, &on) == 0 && on == 0, "framebuffer 0 has the view's size");
    check(CGLSetParameter(g_context, kSize, want) == 0, "a size of its own is set");
    glGetIntegerv(0xBE72, now);
    check(now[0] == before[0] && now[1] == before[1], "which does not count yet");
    check(CGLEnable(g_context, kOn) == 0 && CGLIsEnabled(g_context, kOn, &on) == 0 && on == 1, "it is enabled");
    glGetIntegerv(0xBE72, now);
    check(now[0] == 1024 && now[1] == 768 && CGLGetParameter(g_context, kSize, told) == 0 && told[0] == 1024 && told[1] == 768, "and framebuffer 0 has it");
    check(CGLGetCurrentContext() == g_context && bound() == (int)g_buffer, "in the same context");
    CGLFlushDrawable(g_context);
    CGLSetParameter(g_context, kSize, other);
    CGLFlushDrawable(g_context);
    glGetIntegerv(0xBE72, now);
    check(now[0] == 1280 && now[1] == 720 && CGLSetParameter(g_context, kSize, none) != 0, "another size follows, none is no size");
    CGLDisable(g_context, kOn);
    glGetIntegerv(0xBE72, now);
    check(now[0] == before[0] && now[1] == before[1] && CGLIsEnabled(g_context, kOn, &on) == 0 && on == 0, "without it the view's size is back");
}
static void* third_thread(void* p)
{
    check(CGLSetCurrentContext(g_context) == 0 && bound() == (int)g_buffer, "a context the first thread has left is the real one");
    CGLFlushDrawable(g_context);
    return NULL;
}

// Two threads that take turns with one context: the lock, the context, the work, the lock left and only then the context.
// Each finds what the other left bound.
enum { kTurns = 400 };
static uint32_t g_turn_buffers[2];
static int g_expected, g_lost, g_turns;
static void* take_turns(void* p)
{
    for (int i = 0; i < kTurns; i++) {
        CGLLockContext(g_context);
        CGLLockContext(g_context);  // it may be taken twice by one thread
        CGLSetCurrentContext(g_context);
        if (bound() != g_expected) g_lost++;
        g_expected = (int)g_turn_buffers[g_turns++ & 1];
        glBindBuffer(kArray, (uint32_t)g_expected);
        CGLUnlockContext(g_context);
        if (bound() != g_expected) g_lost++;
        CGLUnlockContext(g_context);
        CGLSetCurrentContext(NULL);
    }
    return NULL;
}
// How often the context's commands were sent off so far; -1: this OpenGL does not say (the bench's own question).
static int flushes(void)
{
    int n = -1;
    CGLSetCurrentContext(g_context);
    glGetIntegerv(0xBE70, &n);
    CGLSetCurrentContext(NULL);
    return n;
}
// A turn does not send them: that is done now and then only, and each time while another context of the group is in use.
static void turns_without_a_flush(void)
{
    char what[128];
    usleep(1200000);  // no other context for a while
    int from = flushes();
    if (from < 0) return;
    const unsigned long long began = clock_gettime_nsec_np(4);
    take_turns(NULL);
    const int most = (int)((clock_gettime_nsec_np(4) - began) / 5000000) + 3;
    int n = flushes() - from;
    snprintf(what, sizeof what, "%d turns send the commands off now and then (%d times, %d at most)", kTurns, n, most);
    check(n > 0 && n <= most && most < kTurns, what);
    check(g_lost == 0, "and nothing is lost");
    CGLSetCurrentContext(g_other);
    CGLSetCurrentContext(NULL);
    from = flushes();
    take_turns(NULL);
    n = flushes() - from;
    snprintf(what, sizeof what, "each time after another context was in use (%d of %d)", n, kTurns);
    check(n >= kTurns, what);
}
// A thread that has had many turns in a row stays with the context (EGL is not asked each time), and whoever wants it gets it
// as soon as that thread does anything that may take long.
enum { kSleeps, kWaits, kMutex, kYields, kPolls, kTries, kAsks, kLock, kTurnsOn, kOther, kShows, kHasShown, kEnds, kBusy, kWays };
static const char* const kWayNames[kWays] = {"sleeps", "waits for a semaphore", "waits for a mutex", "yields",
    "looks again and again under a lock", "tries a lock again and again", "asks a semaphore again and again", "wants the lock",
    "goes on with its turns", "takes another context", "shows a frame", "has just shown a frame", "ends", "works for long"};
static Mutex g_mutex = {0x32AAABA7, {0}};
static volatile int g_ready_to_ask, g_go, g_has_lock, g_done, g_found;
static volatile unsigned long long g_took;
static void* g_over;
static unsigned long long now(void) { return clock_gettime_nsec_np(4); }
static void* asker(void* p)
{
    const int way = (int)(long)p;
    if (way == kMutex) pthread_mutex_lock(&g_mutex);
    g_ready_to_ask = 1;
    while (!g_go) sched_yield();
    CGLLockContext(g_context);
    g_has_lock = 1;
    const unsigned long long from = now();
    CGLSetCurrentContext(g_context);
    g_took = now() - from;
    g_found = bound();
    CGLUnlockContext(g_context);
    CGLSetCurrentContext(NULL);
    if (way == kMutex) pthread_mutex_unlock(&g_mutex);
    g_done = 1;
    dispatch_semaphore_signal(g_over);
    return NULL;
}
static int changes(void)
{
    int n = -1;
    CGLSetCurrentContext(g_context);
    glGetIntegerv(0xBE71, &n);
    CGLSetCurrentContext(NULL);
    return n;
}
static void* leaves_it_and(void* p)
{
    const int way = (int)(long)p;
    take_turns(NULL);
    check(CGLGetCurrentContext() == NULL, "after its turn a thread has no context");
    if (way == kHasShown) CGLFlushDrawable(g_context);  // the other one comes only now, and this one makes no further call
    g_go = 1;
    if (way == kHasShown) {
        while (!g_done) {}
    }
    if (way == kSleeps) usleep(300000);
    if (way == kWaits) dispatch_semaphore_wait(g_over, ~0ull);
    if (way == kMutex) pthread_mutex_lock(&g_mutex), pthread_mutex_unlock(&g_mutex);
    if (way == kYields) while (!g_done) sched_yield();
    if (way == kPolls) {
        for (int done = 0; !done;) {
            pthread_mutex_lock(&g_mutex);
            done = g_done;
            pthread_mutex_unlock(&g_mutex);
        }
    }
    if (way == kTries) {
        while (!g_done) if (pthread_mutex_trylock(&g_mutex) == 0) pthread_mutex_unlock(&g_mutex);
    }
    if (way == kAsks) while (dispatch_semaphore_wait(g_over, 0) != 0) {}
    if (way == kLock) {
        while (!g_has_lock) {}
        CGLLockContext(g_context);
        CGLUnlockContext(g_context);
    }
    if (way == kTurnsOn) {
        while (!g_has_lock) {}
        CGLLockContext(g_context);
        CGLSetCurrentContext(g_context);
        check(bound() == g_expected, "its next turn finds the state too");
        CGLUnlockContext(g_context);
        CGLSetCurrentContext(NULL);
    }
    if (way == kOther) {
        CGLSetCurrentContext(g_other);
        check(CGLGetCurrentContext() == g_other && bound() == 0, "another context after it is the other one");
        CGLSetCurrentContext(NULL);
        while (!g_done) {}
    }
    if (way == kShows) {
        CGLFlushDrawable(g_context);
        while (!g_done) {}
    }
    if (way == kBusy) {
        const unsigned long long from = now();
        while (now() - from < 100000000) {}
        usleep(1);
        while (!g_done) {}
    }
    return NULL;
}
static void turns_alone(void)
{
    char what[128];
    usleep(1200000);
    take_turns(NULL);
    int from = changes();
    take_turns(NULL);
    int n = changes() - from;
    snprintf(what, sizeof what, "%d turns of one thread alone ask EGL %d times", kTurns, n);
    check(from < 0 || n < 5, what);
    for (long way = 0; way < kWays; way++) {
        void* thread[2];
        g_ready_to_ask = g_go = g_has_lock = g_done = 0;
        g_over = dispatch_semaphore_create(0);
        pthread_create(&thread[0], NULL, asker, (void*)way);
        while (!g_ready_to_ask) usleep(1000);
        pthread_create(&thread[1], NULL, leaves_it_and, (void*)way);
        for (int i = 0; i < 2; i++) pthread_join(thread[i], NULL);
        snprintf(what, sizeof what, "a context is had from a thread that %s (after %.1f ms)", kWayNames[way], g_took / 1e6);
        check(g_found == g_expected && g_took < 1000000000, what);
    }
    from = changes();
    take_turns(NULL);
    n = changes() - from;
    snprintf(what, sizeof what, "after a long wait it is given back each time for a while (%d for %d turns)", n, kTurns);
    check(from < 0 || n >= kTurns, what);
    check(g_lost == 0, "no turn has lost anything");
}
static void* g_asks;
static void* wants_it(void* p)
{
    CGLLockContext(g_context);
    dispatch_semaphore_signal(g_asks);
    check(CGLSetCurrentContext(g_context) == 0 && CGLGetCurrentContext() == g_context, "a context its thread keeps is had all the same");
    CGLUnlockContext(g_context);
    CGLSetCurrentContext(NULL);
    return NULL;
}
static void turns(void)
{
    CGLSetCurrentContext(g_context);
    glGenBuffers(2, g_turn_buffers);
    g_expected = bound();
    CGLSetCurrentContext(NULL);
    void* thread[2];
    for (int i = 0; i < 2; i++) pthread_create(&thread[i], NULL, take_turns, NULL);
    for (int i = 0; i < 2; i++) pthread_join(thread[i], NULL);
    char what[96];
    snprintf(what, sizeof what, "threads that take turns with a context find its state (%d of %d lost)", g_lost, g_turns);
    check(g_turns == 2 * kTurns && g_lost == 0, what);
    turns_without_a_flush();
    turns_alone();
    // One that keeps it, and wants the lock itself while the other waits for the context.
    g_asks = dispatch_semaphore_create(0);
    CGLSetCurrentContext(g_context);
    pthread_create(&thread[0], NULL, wants_it, NULL);
    dispatch_semaphore_wait(g_asks, ~0ull);
    CGLLockContext(g_context);
    CGLUnlockContext(g_context);
    pthread_join(thread[0], NULL);
    glBindBuffer(kArray, g_buffer);
}

// What one thread draws in its turn the other finds in the next one, although nobody sent it off.
static int g_shade = -1, g_wrong, g_seen;
static void* paint_in_turns(void* p)
{
    for (int i = 0; i < 60; i++) {
        CGLLockContext(g_context);
        CGLSetCurrentContext(g_context);
        unsigned char at[4] = {9, 9, 9, 9};
        glReadPixels(3, 3, 1, 1, 0x1908, 0x1401, at);
        const int drawn = !(at[0] == 9 && at[2] == 9);  // else an OpenGL that draws nothing
        if (g_shade >= 0 && drawn) g_seen++, g_wrong += at[0] != g_shade;
        g_shade = g_shade == 255 ? 0 : 255;
        glClearColor(g_shade / 255.0f, 0, 0, 1);
        glClear(0x4000);
        CGLUnlockContext(g_context);
        CGLSetCurrentContext(NULL);
    }
    return NULL;
}
static void pictures_in_turns(void)
{
    CGLSetCurrentContext(NULL);
    usleep(1100000);
    void* thread[2];
    for (int i = 0; i < 2; i++) pthread_create(&thread[i], NULL, paint_in_turns, NULL);
    for (int i = 0; i < 2; i++) pthread_join(thread[i], NULL);
    char what[96];
    snprintf(what, sizeof what, "a picture drawn in one turn is there in the next (%d of %d wrong)", g_wrong, g_seen);
    check(g_wrong == 0, what);
}

// BioShock Infinite: a vertex array bound once as the program starts, and a thread of its own that draws with it.
static uint32_t g_array, g_of_thread;
static int array(void)
{
    int id = -1;
    glGetIntegerv(0x85B5 /* vertex array binding */, &id);
    return id;
}
static void* draws_with_it(void* p)
{
    int rows = 0;
    check(CGLSetCurrentContext(g_context) == 0, "a thread that draws has the context too");
    while (glGetError()) {}
    check(array() == (int)g_array && glIsVertexArray(g_array), "the program's vertex array is bound there");
    glGetIntegerv(0x0CF5 /* unpack alignment */, &rows);
    check(rows == 1, "and rows lie as they were set");
    glBindBuffer(kArray, g_buffer);
    glVertexAttribPointer(0, 4, 0x1406 /* float */, 0, 16, NULL);
    check(glGetError() == 0, "vertices are set in it");
    glGenVertexArrays(1, &g_of_thread);
    check(g_of_thread && g_of_thread != g_array && glIsVertexArray(g_of_thread), "a new one has a name of its own");
    glBindVertexArray(g_of_thread);
    check(array() == (int)g_of_thread && glGetError() == 0, "which is bound");
    glBindVertexArray(g_array);
    check(array() == (int)g_array && glGetError() == 0, "and the first one again");
    glBindVertexArray(12345);
    check(glGetError() == 0x0502, "one nobody has made is an error");
    CGLSetCurrentContext(NULL);
    return p;
}
static void vertex_arrays(void)
{
    void* thread;
    check(CGLSetCurrentContext(g_context) == 0, "the context is current again");
    while (glGetError()) {}
    glGenVertexArrays(1, &g_array);
    glBindVertexArray(g_array);
    glPixelStorei(0x0CF5, 1);
    pthread_create(&thread, NULL, draws_with_it, NULL);
    pthread_join(thread, NULL);
    while (glGetError()) {}
    check(array() == (int)g_array, "the first thread has its own still");
    glBindVertexArray(g_of_thread);
    check(array() == (int)g_of_thread && glGetError() == 0, "one the other thread has made is bound here");
    glDeleteVertexArrays(1, &g_of_thread);
    check(array() == 0 && !glIsVertexArray(g_of_thread) && glIsVertexArray(g_array), "deleted it is no more");
    glBindVertexArray(g_array);
    glDeleteVertexArrays(1, &g_array);
    check(array() == 0 && glGetError() == 0, "nor the first");
    glPixelStorei(0x0CF5, 4);
}

// An engine that reads at the beginning of a frame what the last one's queries have seen. The bench's OpenGL is slow with the answer
// where the drawing was submitted no earlier than at the frame's end, and says how often that was.
static int slow_answers(int frames)
{
    enum { kSamplesPassed = 0x8914, kResult = 0x8866, kSlow = 0xBE75 };
    static uint32_t query, target;
    int before = -1, after = -1;
    if (!query) glGenQueries(1, &query), glGenFramebuffers(1, &target);
    glGetIntegerv(kSlow, &before);
    for (int i = 0; i < frames; i++) {
        uint32_t seen = 0;
        glBeginQueryARB(kSamplesPassed, query);
        glEndQueryARB(kSamplesPassed);
        glBindFramebuffer(0x8D40, target);
        glBindFramebuffer(0x8D40, 0);
        CGLFlushDrawable(g_context);
        glGetQueryObjectuivARB(query, kResult, &seen);
    }
    glGetIntegerv(kSlow, &after);
    return after - before;
}
static void waits_for_queries(void)
{
    int known = 0;
    CGLSetCurrentContext(g_context);
    glGetIntegerv(0xBE75, &known);
    if (glGetError()) return;  // a real OpenGL, which has no such number
    const int first = slow_answers(130), then = slow_answers(260);
    char what[120];
    snprintf(what, sizeof what, "answers that are waited for are asked for in time (%d of the first 130 slow, %d of 260 more)", first, then);
    check(first >= 100 && then < 30, what);
    check(slow_answers(60) == 0, "and stay so");
}

// What the card has, by the properties of Mac OS X 10.6 (bytes) and by those of later ones (megabytes).
static void renderer(void)
{
    void* info = NULL;
    int count = 0, bytes = 0, textures = 0, megabytes = 0, programs = 0, depth = 0;
    check(CGLQueryRendererInfo(1, &info, &count) == 0 && info && count == 1, "one renderer");
    CGLDescribeRenderer(info, 0, 120, &bytes), CGLDescribeRenderer(info, 0, 121, &textures), CGLDescribeRenderer(info, 0, 131, &megabytes);
    CGLDescribeRenderer(info, 0, 123, &programs), CGLDescribeRenderer(info, 0, 105, &depth);
    check(bytes >= 128 << 20 && textures >= 128 << 20 && megabytes >= 1024, "with memory");
    check(programs == 1 && (depth & 0x0800), "that runs shaders and has depth of 24 bits");
    CGLDestroyRendererInfo(info);
}

int main(void)
{
    renderer();
    const int want[] = {99 /* profile */, 0x3200, 8 /* color */, 24, 12 /* depth */, 24, 5 /* double buffer */, 0};
    CGLPixelFormatObj format = NULL;
    int count = 0;
    check(CGLChoosePixelFormat(want, &format, &count) == 0 && format, "a pixel format");
    check(CGLCreateContext(format, NULL, &g_context) == 0 && CGLCreateContext(format, g_context, &g_other) == 0, "two contexts that share");
    CGLDestroyPixelFormat(format);
    check(CGLSetCurrentContext(g_context) == 0, "the first is current");
    glGenBuffers(1, &g_buffer);
    glBindBuffer(kArray, g_buffer);
    const char bytes[4] = {7, 0, 0, 0};
    glBufferData(kArray, sizeof bytes, bytes, 0x88E4);
    void* thread;
    for (int i = 0; i < 2; i++) {
        pthread_create(&thread, NULL, second_thread, (void*)(long)i);
        pthread_join(thread, NULL);
    }
    check(CGLGetCurrentContext() == g_context && bound() == (int)g_buffer, "the first thread's state is as it was");
    const char* const at = glMapBuffer(kArray, kWriteOnly);
    check(at && at[1] == 9, "and it sees what the other wrote");
    glUnmapBuffer(kArray);
    CGLSetCurrentContext(NULL);
    pthread_create(&thread, NULL, third_thread, NULL);
    pthread_join(thread, NULL);
    check(CGLSetCurrentContext(g_context) == 0 && bound() == (int)g_buffer, "a thread that ended has left it");

    check(NSIsSymbolNameDefined("_glGenTextures") && NSIsSymbolNameDefined("_glGetStringi"), "OpenGL functions are defined names");
    check(!NSIsSymbolNameDefined("_glNoFunctionOfThisName") && !NSLookupAndBindSymbol("_glNoFunctionOfThisName"), "a name nobody has is not");
    void (*const integer)(uint32_t, int*) = (void (*)(uint32_t, int*))NSAddressOfSymbol(NSLookupAndBindSymbol("_glGetIntegerv"));
    int id = 0;
    if (integer) integer(kArrayBinding, &id);
    check(id == (int)g_buffer, "one found by name works");
    turns();
    vertex_arrays();
    frames_of_another_thread();
    glBindBuffer(kArray, g_buffer);
    surface_size();
    pictures_in_turns();
    waits_for_queries();

    CGLSetCurrentContext(NULL);
    CGLDestroyContext(g_context);
    CGLDestroyContext(g_other);
    return finish();
}