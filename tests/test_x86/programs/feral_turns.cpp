// A Direct3D over OpenGL that takes its context for each call and leaves it again, as Feral Interactive's ports do
// (runtime/engines/feral/feral_turns.hpp): the class is known by its name, its two functions by the fields they use. All of it
// is written for this test, in Intel's assembly (%%rax: run_runtime_test.py makes no arm64 program of it). Without the runtime's own two functions (MACHLATOR_FERAL_TURNS=0) the same has to come out.
#include "bench.h"
extern "C" {
typedef struct Context* CGLContextObj;
typedef struct Format* CGLPixelFormatObj;
int CGLChoosePixelFormat(const int*, CGLPixelFormatObj*, int*);
int CGLCreateContext(CGLPixelFormatObj, CGLContextObj, CGLContextObj*);
int CGLSetCurrentContext(CGLContextObj);
CGLContextObj CGLGetCurrentContext(void);
int CGLSetFullScreen(CGLContextObj);
int CGLLockContext(CGLContextObj);
int CGLUnlockContext(CGLContextObj);
int CGLFlushDrawable(CGLContextObj);
void glGenBuffers(int, uint32_t*);
void glBindBuffer(uint32_t, uint32_t);
void glGetIntegerv(uint32_t, int*);
int pthread_key_create(unsigned long*, void (*)(void*));
void* pthread_getspecific(unsigned long);
int pthread_setspecific(unsigned long, const void*);
int pthread_create(void**, const void*, void* (*)(void*), void*);
int pthread_join(void*, void**);
int sched_yield(void);
int usleep(uint32_t);
unsigned long long clock_gettime_nsec_np(int);
char* getenv(const char*);
int atoi(const char*);

// The object: a table, and three fields far behind it.
struct Device {
    void* const* table;
    char room[0x11f8];
    void* ready;           // 0x1200
    void* unused;
    CGLContextObj context;  // 0x1210
    int depth;              // 0x1218
};
bool own_take(Device*);
bool own_leave(Device*);
int g_own_takes, g_own_leaves;

unsigned long g_context_key, g_object_key;
static bool g_keys_made;
// the program makes its keys in the first turn
void first_time(Device* d, CGLContextObj c)
{
    if (!g_keys_made) {
        pthread_key_create(&g_context_key, nullptr);
        pthread_key_create(&g_object_key, nullptr);
        g_keys_made = true;
    }
    g_own_takes++;
    CGLSetCurrentContext(c);
    pthread_setspecific(g_context_key, c);
    if (pthread_getspecific(g_object_key) != d) pthread_setspecific(g_object_key, d);
}
bool last_time(Device*)
{
    g_own_leaves++;
    const int r = CGLSetCurrentContext(nullptr);
    pthread_setspecific(g_context_key, nullptr);
    if (pthread_getspecific(g_object_key)) pthread_setspecific(g_object_key, nullptr);
    return r == 0;
}
}
__asm__(R"(
.intel_syntax noprefix
.globl _own_take
.p2align 4
_own_take:
    push rbp
    mov rbp, rsp
    push r14
    push rbx
    mov rbx, rdi
    cmp qword ptr [rbx + 0x1200], 0
    je 2f
    mov rdi, qword ptr [rbx + 0x1210]
    call _CGLLockContext
    mov r14d, eax
    mov ecx, dword ptr [rbx + 0x1218]
    inc ecx
    mov dword ptr [rbx + 0x1218], ecx
    mov eax, 1
    cmp ecx, 1
    ja 3f
    mov rdi, rbx
    mov rsi, qword ptr [rbx + 0x1210]
    call _first_time
    xor eax, eax
    test r14d, r14d
    sete al
    jmp 3f
2:  xor eax, eax
3:  pop rbx
    pop r14
    pop rbp
    ret
.globl _own_leave
.p2align 4
_own_leave:
    push rbp
    mov rbp, rsp
    push r14
    push rbx
    mov rbx, rdi
    cmp qword ptr [rbx + 0x1200], 0
    je 2f
    dec dword ptr [rbx + 0x1218]
    setne r14b
    mov rdi, qword ptr [rbx + 0x1210]
    call _CGLUnlockContext
    test eax, eax
    sete al
    movzx eax, al
    test r14b, r14b
    jne 3f
    test eax, eax
    je 3f
    mov rdi, rbx
    call _last_time
    movzx eax, al
    jmp 3f
2:  xor eax, eax
3:  pop rbx
    pop r14
    pop rbp
    ret
.att_syntax prefix
)");

static int other(Device*) { return 7; }
extern const char kName[] = "17CMacOpenGLContext";
extern const void* const g_description[2] = {nullptr, kName};
typedef void (*Any)();
struct Table { const void* top; const void* description; const void* functions[6]; };
extern const Table g_table = {nullptr, g_description, {(const void*)&other, (const void*)&other, (const void*)&own_take, (const void*)&own_leave, (const void*)&other, (const void*)&other}};

static Device g_device;
__attribute__((noinline)) static bool take(Device* d) { return ((bool (*)(Device*))d->table[2])(d); }
__attribute__((noinline)) static bool leave(Device* d) { return ((bool (*)(Device*))d->table[3])(d); }

enum { kArray = 0x8892, kArrayBinding = 0x8894 };
static uint32_t g_buffers[2];
static int g_bound, g_wrong, g_shared, g_long;
static int bound() { int id = -1; glGetIntegerv(kArrayBinding, &id); return id; }
static bool values(void* context, void* object)
{
    return pthread_getspecific(g_context_key) == context && pthread_getspecific(g_object_key) == object && CGLGetCurrentContext() == context;
}
static void* turns(void* p)
{
    const int which = (int)(long)p;
    for (int i = 0; i < 3000; i++) {
        const int inner = i % 7 == 0;
        g_wrong += !take(&g_device);
        for (int k = 0; k < inner; k++) g_wrong += !take(&g_device);
        g_wrong += !values(g_device.context, &g_device);
        g_wrong += bound() != g_bound;  // what the thread before has bound
        glBindBuffer(kArray, g_bound = (int)g_buffers[(i + which) & 1]);
        g_shared++;                     // the lock keeps it right
        for (int k = 0; k < inner; k++) g_wrong += !leave(&g_device);
        g_wrong += g_device.depth != 1;
        g_wrong += !leave(&g_device);
        g_wrong += !values(nullptr, nullptr);
        if (i % 97 == 0) sched_yield();
        if (i % 501 == 0) usleep(300);
    }
    return nullptr;
}
extern "C" int main(int argc, char** argv)
{
    const int want[] = {99, 0x3200, 5, 0};
    CGLPixelFormatObj format = nullptr;
    int n = 0;
    CGLChoosePixelFormat(want, &format, &n);
    g_device.table = (void* const*)g_table.functions;
    check(((int (*)(Device*))g_device.table[1])(&g_device) == 7, "the rest of the table is as it was");
    check(!take(&g_device) && !leave(&g_device) && g_device.depth == 0, "without a context there are no turns");
    CGLCreateContext(format, nullptr, &g_device.context);
    CGLSetFullScreen(g_device.context);
    g_device.ready = &g_device;
    check(take(&g_device) && values(g_device.context, &g_device) && g_device.depth == 1, "the first turn");
    glGenBuffers(2, g_buffers);
    CGLFlushDrawable(g_device.context);
    check(leave(&g_device) && values(nullptr, nullptr) && g_device.depth == 0, "and its end");
    if (argc > 1) {  // for a measurement
        const int left = atoi(argv[1]);
        const unsigned long long from = clock_gettime_nsec_np(4);
        int sum = 0;
        for (int i = 0; i < left; i++) { sum += take(&g_device); sum += leave(&g_device); }
        printf("%d turns, sum %d, %llu ns each\n", left, sum, (clock_gettime_nsec_np(4) - from) / left);
        return finish();
    }
    check(take(&g_device) && take(&g_device) && take(&g_device) && g_device.depth == 3, "a turn in a turn in a turn");
    check(leave(&g_device) && leave(&g_device) && values(g_device.context, &g_device), "the outer one goes on");
    check(leave(&g_device) && values(nullptr, nullptr), "until it ends");
    void* threads[3];
    for (long i = 0; i < 3; i++) pthread_create(&threads[i], nullptr, turns, (void*)i);
    turns((void*)3);
    for (int i = 0; i < 3; i++) pthread_join(threads[i], nullptr);
    check(g_wrong == 0, "four threads in turn, 3000 times each: the context, its state and the thread's values");
    check(g_shared == 12000, "one at a time");
    const char* const v = getenv("MACHLATOR_FERAL_TURNS");
    const bool own = v && *v == '0';
    char what[160];
    snprintf(what, sizeof what, "%s (%d and %d of 12002)", own ? "all by the program's own functions" : "nearly all by the runtime's two", g_own_takes, g_own_leaves);
    check(own ? g_own_takes == 12002 && g_own_leaves == 12002 : g_own_takes < 50 && g_own_leaves < 50, what);
    return finish();
}
