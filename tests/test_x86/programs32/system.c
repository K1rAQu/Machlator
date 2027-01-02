// A 32-bit program and libSystem: every kind of argument and result that crosses the border.
#include "mac32.h"

typedef struct { int quot, rem; } div_t;
typedef struct { long opaque[15]; } pthread_attr_t;  // larger than needed
typedef struct { long sig; char opaque[40]; } pthread_mutex_t;
typedef struct { long sig; char opaque[24]; } pthread_cond_t;
typedef struct _opaque* pthread_t;
struct timespec { long tv_sec, tv_nsec; };
struct tm { int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst; long tm_gmtoff; char* tm_zone; };
void qsort(void*, size_t, size_t, int (*)(const void*, const void*));
void* bsearch(const void*, const void*, size_t, size_t, int (*)(const void*, const void*));
long strtol(const char*, char**, int);
long long strtoll(const char*, char**, int);
unsigned long long strtoull(const char*, char**, int);
double strtod(const char*, char**);
float strtof(const char*, char**);
long long atoll(const char*);
char* strchr(const char*, int);
char* strrchr(const char*, int);
char* strstr(const char*, const char*);
char* strdup(const char*);
char* getenv(const char*);
int setenv(const char*, const char*, int);
double sin(double);
double pow(double, double);
float sqrtf(float);
double floor(double);
double modf(double, double*);
double ldexp(double, int);
int* __error(void);
#define errno (*__error())
int open(const char*, int, ...);
int close(int);
ssize_t read(int, void*, size_t);
off_t lseek(int, off_t, int);
int ftruncate(int, off_t);
int unlink(const char*);
void* fopen(const char*, const char*);
int fclose(void*);
size_t fread(void*, size_t, size_t, void*);
size_t fwrite(const void*, size_t, size_t, void*);
int fseek(void*, long, int);
long ftell(void*);
int fprintf(void*, const char*, ...);
int pthread_create(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);
int pthread_join(pthread_t, void**);
int pthread_mutex_init(pthread_mutex_t*, const void*);
int pthread_mutex_lock(pthread_mutex_t*);
int pthread_mutex_unlock(pthread_mutex_t*);
int pthread_cond_init(pthread_cond_t*, const void*);
int pthread_cond_wait(pthread_cond_t*, pthread_mutex_t*);
int pthread_cond_signal(pthread_cond_t*);
int sysctlbyname(const char*, void*, size_t*, const void*, size_t);
int pthread_key_create(unsigned long*, void (*)(void*));
int pthread_setspecific(unsigned long, const void*);
void* pthread_getspecific(unsigned long);
pthread_t pthread_self(void);
long time(long*);
struct tm* gmtime(const long*);
size_t strftime(char*, size_t, const char*, const struct tm*);
int nanosleep(const struct timespec*, struct timespec*);
void pthread_exit(void*);
int i386_set_ldt(int, const void*, int);
int i386_get_ldt(int, void*, int);
extern int errno_of_before __asm__("_errno");
uint64_t mach_absolute_time(void);
int setjmp(int*);
void longjmp(int*, int);
void* mmap(void*, size_t, int, int, int, off_t);
int munmap(void*, size_t);
int KLGetCurrentKeyboardLayout(void**);
int KLGetKeyboardLayoutProperty(void*, uint32_t, const void**);
int KLGetKeyboardLayoutCount(long*);
long GetScriptManagerVariable(short);
long GetScriptVariable(short, short);
int UCKeyTranslate(const void*, unsigned short, unsigned short, uint32_t, uint32_t, uint32_t, uint32_t*, unsigned long, unsigned long*,
                   unsigned short*);

// The keyboard as programs of before Mac OS X 10.5 look at it, Unity's among them.
static void keyboard(void)
{
    void* layout = (void*)0xdda00182;  // nobody writes an unknown function's answer
    const void *data = layout, *kind = layout, *name = layout, *old = layout;
    long count = 0;
    check(GetScriptVariable((short)GetScriptManagerVariable(22), 32) == 0 && KLGetKeyboardLayoutCount(&count) == 0 && count == 1, "the U.S. layout alone");
    check(KLGetCurrentKeyboardLayout(&layout) == 0 && layout && layout != (void*)0xdda00182, "the keyboard's layout");
    check(KLGetKeyboardLayoutProperty(layout, 1, &data) == 0 && data && *(const unsigned short*)data != 0, "its 'uchr' data");
    check(KLGetKeyboardLayoutProperty(layout, 7, &kind) == 0 && kind == (void*)2 && KLGetKeyboardLayoutProperty(layout, 5, &name) == 0 && name,
          "its kind and name");
    check(KLGetKeyboardLayoutProperty(layout, 0, &old) != 0 && old == NULL, "no 'KCHR' data, and that is said");
    uint32_t dead = 0;
    unsigned long n = 0;
    unsigned short c[4] = {0};
    check(data && UCKeyTranslate(data, 13, 0, 0, 40, 1, &dead, 4, &n, c) == 0 && n == 1 && c[0] == 'w', "the key W from that data");
}

static int less(const void* a, const void* b)
{
    const int x = *(const int*)a, y = *(const int*)b;
    return x < y ? -1 : x > y;
}

// pthread_cleanup_push and _pop are macros that write into pthread_self() itself
struct cleanup { void (*routine)(void*); void* arg; struct cleanup* next; };
#define CLEANUPS (((struct cleanup**)pthread_self())[1])
static char g_order[8];
static void tidies(void* p) { g_order[strlen(g_order)] = (char)(long)p; }
static void* leaves_early(void* p)
{
    struct cleanup first = {tidies, (void*)'a', CLEANUPS};
    CLEANUPS = &first;
    struct cleanup second = {tidies, (void*)'b', CLEANUPS};
    CLEANUPS = &second;
    struct cleanup third = {tidies, (void*)'c', CLEANUPS};
    CLEANUPS = &third;
    CLEANUPS = third.next;  // popped
    if (p) pthread_exit(p);
    CLEANUPS = first.next;
    return first.next;  // of a new thread: nothing
}
static void ends(void)
{
    pthread_t t;
    void* value = NULL;
    for (int i = 0; i < 3; i++) {
        g_order[0] = g_order[1] = g_order[2] = 0;
        check(pthread_create(&t, NULL, leaves_early, (void*)0x1234) == 0 && pthread_join(t, &value) == 0 && value == (void*)0x1234 && !strcmp(g_order, "ba"),
              "pthread_exit does what pthread_cleanup_push noted, the last one first");
        value = &t;
        g_order[0] = 0;
        check(pthread_create(&t, NULL, leaves_early, NULL) == 0 && pthread_join(t, &value) == 0 && !value && !g_order[0], "an end without it does not");
    }
}

// A segment for each thread, as games made with eON have for what Windows keeps at %fs.
static unsigned segment_at(const void* p, unsigned size)
{
    const unsigned at = (unsigned)p;
    const unsigned d[2] = {(size - 1) | at << 16, (at >> 16 & 0xff) | 0xf2 << 8 | 0x4 << 20 | (at & 0xff000000u)};
    return (unsigned)i386_set_ldt(-1, d, 1);
}
static int from_segment(unsigned at)
{
    int v;
    __asm__ volatile("movl %%fs:(%1), %0" : "=r"(v) : "r"(at));
    return v;
}
static void* with_segment(void* p)
{
    int own[4] = {0, (int)p, 0, 0};
    const unsigned n = segment_at(own, sizeof own);
    if ((int)n < 0) return NULL;
    __asm__ volatile("movw %w0, %%fs" : : "r"(n << 3 | 7));
    int good = 1;
    for (int i = 0; i < 2000; i++) {
        good &= from_segment(4) == (int)p + i;
        __asm__ volatile("incl %fs:4");
    }
    unsigned back[2] = {0};
    good &= own[1] == (int)p + 2000 && i386_get_ldt((int)n, back, 1) > (int)n && back[0] >> 16 == ((unsigned)own & 0xffff);
    __asm__ volatile("movw %w0, %%fs" : : "r"(0));
    return good && i386_set_ldt((int)n, NULL, 1) == (int)n ? p : NULL;
}
static void segments(void)
{
    pthread_t t[3];
    int good = 1;
    for (int i = 0; i < 3; i++) good &= pthread_create(&t[i], NULL, with_segment, (void*)(1000 * (i + 1))) == 0;
    for (int i = 0; i < 3; i++) {
        void* v = NULL;
        good &= pthread_join(t[i], &v) == 0 && v == (void*)(1000 * (i + 1));
    }
    check(good, "a segment of its own for each thread, read through %fs");
    check(i386_set_ldt(20000, NULL, 1) == -1 && errno == 22, "none past the table's end");
    errno_of_before = 5;
    check(errno_of_before == 5 && errno == 22, "errno as a variable is another one");
}

static int format(char* to, size_t n, const char* f, ...)
{
    va_list l;
    __builtin_va_start(l, f);
    const int r = vsnprintf(to, n, f, l);
    __builtin_va_end(l);
    return r;
}

static pthread_mutex_t g_lock;
static pthread_cond_t g_said;
static int g_turn;
static unsigned long g_key;
static int g_gone;
static volatile int g_sum;
static void key_gone(void* p) { __sync_fetch_and_add(&g_gone, *(int*)p); }
static void* runs(void* p)
{
    static int own[4] = {10, 20, 30, 40};
    const int i = (int)(long)p;
    pthread_setspecific(g_key, &own[i]);
    for (int k = 0; k < 20000; k++) __sync_fetch_and_add(&g_sum, 1);
    pthread_mutex_lock(&g_lock);
    g_turn++;
    pthread_cond_signal(&g_said);
    pthread_mutex_unlock(&g_lock);
    return pthread_getspecific(g_key) == &own[i] ? (void*)(long)(i + 100) : NULL;
}

static long long g_wide = 0x123456789abcll;
static double g_double = 2.5;
static int g_jumps;
static int g_buf[64];
static __attribute__((noinline)) void deep(int n)
{
    if (n == 0) longjmp(g_buf, 7);
    deep(n - 1);
    g_jumps++;
}

static int leaves(const void* a, const void* b)
{
    longjmp(g_buf, 1);
    return 0;
}

static const char* number(int n)
{
    switch (n) {  // a jump table
        case 0: return "none";
        case 1: return "one";
        case 2: return "two";
        case 3: return "three";
        case 4: return "four";
        case 5: return "five";
        default: return "many";
    }
}

// a section by its name, as Mono's collector asks for the static data of each image
struct section32 { char name[16], segment[16]; unsigned addr, size; };
const struct section32* getsectbynamefromheader(const void*, const char*, const char*);
const struct section32* getsectbyname(const char*, const char*);
const void* _dyld_get_image_header(unsigned);
long _dyld_get_image_vmaddr_slide(unsigned);
void tzset(void);

// a thread stopped and looked at, as a collector does
unsigned pthread_mach_thread_np(pthread_t);
int thread_suspend(unsigned);
int thread_resume(unsigned);
int thread_get_state(unsigned, int, unsigned*, unsigned*);
void* pthread_get_stackaddr_np(pthread_t);
unsigned long pthread_get_stacksize_np(pthread_t);
int usleep(unsigned);
static volatile int g_turns, g_stop;
static void* turns(void* sleeps)
{
    while (!g_stop) {
        g_turns++;
        if (sleeps) usleep(20000);
    }
    return 0;
}
// a thread stopped again and again wherever it is, while the one that stops it asks the system for memory and more
extern unsigned mach_task_self_;
int vm_allocate(unsigned, unsigned*, unsigned, int);
int vm_deallocate(unsigned, unsigned, unsigned);
static void* busy(void* unused)
{
    while (!g_stop) {
        unsigned at = 0;
        void* p = malloc(100 + g_turns % 5000);
        vm_allocate(mach_task_self_, &at, 0x4000, 1);
        *(unsigned*)at = g_turns++;
        vm_deallocate(mach_task_self_, at, 0x4000);
        pthread_self();
        free(p);
    }
    return unused;
}
static int stopped_often(void)
{
    pthread_t t;
    int good = 1;
    g_turns = g_stop = 0;
    pthread_create(&t, 0, busy, 0);
    while (!g_turns) usleep(100);
    const unsigned port = pthread_mach_thread_np(t), top = (unsigned)pthread_get_stackaddr_np(t);
    for (int i = 0; i < 300 && good; i++) {
        unsigned state[16], count = 16, at = 0;
        good = thread_suspend(port) == 0 && thread_get_state(port, 1, state, &count) == 0;
        const int before = g_turns;
        good = good && top - state[7] < 0x10000 && vm_allocate(mach_task_self_, &at, 0x4000, 1) == 0;
        good = good && pthread_mach_thread_np(t) == port && vm_deallocate(mach_task_self_, at, 0x4000) == 0 && g_turns == before;
        good &= thread_resume(port) == 0;
        for (volatile int k = 0; k < i * 7; k++) { }
    }
    g_stop = 1;
    pthread_join(t, 0);
    return good;
}
static int looked_at(void* sleeps)
{
    pthread_t t;
    unsigned state[44], count = 16, more = 44;
    g_turns = g_stop = 0;
    pthread_create(&t, 0, turns, sleeps);
    while (!g_turns) usleep(100);
    const unsigned port = pthread_mach_thread_np(t), top = (unsigned)pthread_get_stackaddr_np(t);
    int good = thread_suspend(port) == 0 && thread_get_state(port, 1, state, &count) == 0 && count == 16;
    const int before = g_turns;
    usleep(30000);
    good = good && g_turns == before && state[7] < top && state[7] >= top - pthread_get_stacksize_np(t);
    // eip is known of translated code; of interpreted code only the registers are
    if (!sleeps && !getenv("OCERZ_INTERP_LO")) good = good && state[10] - (unsigned)&turns < 0x100;
    const unsigned esp = state[7];
    good = good && thread_get_state(port, 7, state, &more) == 0 && state[0] == 1 && state[1] == 16 && state[9] == esp;
    more = 6;
    good = good && thread_get_state(port, 9, state, &more) == 0 && state[0] == 3 && state[1] == 3 && !state[2];
    if (!good) printf("esp %#x of a stack up to %#x, turns %d then %d\n", esp, top, before, g_turns);
    good &= thread_resume(port) == 0;
    g_stop = 1;
    pthread_join(t, 0);
    return good;
}
// The lists of Mach calls, which the program reads and gives back; often enough that one of them would begin a page, were they
// handles: Mono's collector asks for the threads twice each time.
int task_threads(unsigned, unsigned**, unsigned*);
unsigned mach_thread_self(void);
unsigned mach_host_self(void);
int host_processor_info(unsigned, int, unsigned*, int**, unsigned*);
static int lists(void)
{
    pthread_t t;
    int good = 1;
    g_turns = g_stop = 0;
    pthread_create(&t, 0, turns, &t);
    while (!g_turns) usleep(100);
    const unsigned me = mach_thread_self(), other = pthread_mach_thread_np(t);
    for (int i = 0; i < 3000 && good; i++) {
        unsigned *list = 0, n = 0, seen = 0;
        good = task_threads(mach_task_self_, &list, &n) == 0 && n == 2;
        for (unsigned k = 0; good && k < n; k++) seen |= list[k] == me ? 1 : list[k] == other ? 2 : 4;
        good = good && seen == 3 && vm_deallocate(mach_task_self_, (unsigned)list, n * 4) == 0;
        if (!good) printf("time %d: %u threads at %p, seen %u; this is %u, the other %u\n", i, n, (void*)list, seen, me, other);
    }
    unsigned processors = 0, words = 0;
    int* load = 0;
    good = good && host_processor_info(mach_host_self(), 2, &processors, &load, &words) == 0 && processors && words == processors * 4;
    unsigned ticks = 0;
    for (unsigned k = 0; good && k < words; k++) ticks += load[k] != 0;
    if (good && ticks < processors) printf("%u processors, %u words, %u of them not 0\n", processors, words, ticks);
    good = good && ticks >= processors && vm_deallocate(mach_task_self_, (unsigned)load, words * 4) == 0;
    g_stop = 1;
    pthread_join(t, 0);
    return good;
}
void* dlsym(void*, const char*);

// Its address space from bottom to top, as a program looks for free room in it: the walk ends, regions follow one another, and
// what the program has is in them with the right rights.
extern unsigned mach_task_self_;
int mach_vm_region(unsigned, unsigned long long*, unsigned long long*, int, int*, unsigned*, unsigned*);
int vm_region_64(unsigned, unsigned*, unsigned*, int, int*, unsigned*, unsigned*);
int vm_region_recurse_64(unsigned, unsigned*, unsigned*, unsigned*, int*, unsigned*);
int vm_read_overwrite(unsigned, unsigned, unsigned, unsigned, unsigned*);
static int region_of(const void* p, unsigned* lo, unsigned* hi)
{
    int info[9];
    unsigned n = 9, object = 77, size = 0;
    *lo = (unsigned)p;
    if (vm_region_64(mach_task_self_, lo, &size, 9, info, &n, &object) || n != 9 || object) return -1;
    *hi = *lo + size;
    return info[0];
}
static int walks(char* kept)
{
    unsigned long long at = 0, size = 0, end = 0, sum = 0;
    int info[9], regions = 0, own = 0, code = 0, good = 1;
    for (;; regions++) {
        unsigned n = 9, object;
        if (mach_vm_region(mach_task_self_, &at, &size, 9, info, &n, &object)) break;
        good &= n == 9 && size > 0 && at >= end && !((unsigned)at & 0xfff) && at + size <= 1ull << 32;
        if ((unsigned)kept >= at && (unsigned)kept < at + size) own = info[0];
        if ((unsigned)&walks >= at && (unsigned)&walks < at + size) code = info[0];
        sum += size;
        end = at + size;
        at = end;
        if (!good || regions > 100000) return 0;
    }
    unsigned lo = 0, hi = 0, depth = 9, n = 19, longer[19], small = (unsigned)kept, bytes = 0, got = 7;
    good = regions > 3 && own == 3 && (code & 1) && sum > 1 << 20 && sum < 1ull << 32;
    good &= region_of(kept, &lo, &hi) == 3 && (unsigned)kept >= lo && (unsigned)kept + 0x10000 <= hi;
    good &= vm_region_recurse_64(mach_task_self_, &small, &bytes, &depth, (int*)longer, &n) == 0 && n == 19 && !depth && longer[0] == 3 && longer[12] == 0;
    kept[0x8000] = 42;
    char there = 0;
    good &= vm_read_overwrite(mach_task_self_, (unsigned)kept + 0x8000, 1, (unsigned)&there, &got) == 0 && got == 1 && there == 42;
    munmap(kept, 0x10000);
    const unsigned old = lo;
    good &= region_of(kept, &lo, &hi) < 0 || lo > (unsigned)kept;  // gone: the next one, if there is one
    good &= vm_read_overwrite(mach_task_self_, (unsigned)kept, 1, (unsigned)&there, &got) != 0 && got == 0;
    if (!good) printf("%d regions, own %d, code %d, sum %llx, from %x, now %x..%x\n", regions, own, code, sum, old, lo, hi);
    return good;
}

#include "../programs/processor.h"
int main(int argc, char** argv, char** envp)
{
    char text[256];
    write(1, "hello from i386\n", 16);
    check(argc >= 1 && strlen(argv[0]) > 0 && argv[argc] == NULL, "argc and argv");

    snprintf(text, sizeof text, "%d %s %.3f %lld %c %x %5.1f|%-4d|%p", -5, "word", g_double, g_wide, 'z', 0xbeef, 1.25f, 7, (void*)0x1000);
    check(!strcmp(text, "-5 word 2.500 20015998343868 z beef   1.2|7   |0x1000"), text);
    format(text, sizeof text, "%s:%ld:%llu:%g", "list", 123456L, 18446744073709551615ull, 1e-3);
    check(!strcmp(text, "list:123456:18446744073709551615:0.001"), "a va_list");
    int i = 0;
    long l = 0;
    float f = 0;
    double d = 0;
    long long q = 0;
    char word[16];
    check(sscanf("12 -34 1.5 2.25 99999999999 end", "%d %ld %f %lf %lld %15s", &i, &l, &f, &d, &q, word) == 6 && i == 12 && l == -34 &&
              f == 1.5f && d == 2.25 && q == 99999999999ll && !strcmp(word, "end"),
          "sscanf");

    int* numbers = malloc(100 * sizeof(int));
    for (i = 0; i < 100; i++) numbers[i] = (i * 37) % 101;
    qsort(numbers, 100, sizeof(int), less);
    int good = 1;
    for (i = 1; i < 100; i++) good &= numbers[i - 1] <= numbers[i];
    check(good, "qsort calls the program");
    int want = numbers[42];
    check(bsearch(&want, numbers, 100, sizeof(int), less) == &numbers[42], "bsearch finds its pointer again");
    numbers = realloc(numbers, 1 << 20);
    check(numbers[42] == want, "realloc");
    free(numbers);
    char* zero = calloc(1000, 3);
    good = 1;
    for (i = 0; i < 3000; i++) good &= zero[i] == 0;
    check(good, "calloc");
    free(zero);

    char* copy = strdup("a/path/to.file");
    check(!strcmp(strrchr(copy, '/'), "/to.file") && strchr(copy, '/') == copy + 1 && strstr(copy, "to") == copy + 7 && !strchr(copy, 'q'),
          "string functions give pointers into the string");
    free(copy);
    memset(text, 'x', 100);
    check(text[0] == 'x' && text[99] == 'x', "memset");
    setenv("SMALL", "thirty-two", 1);
    check(getenv("SMALL") && !strcmp(getenv("SMALL"), "thirty-two") && !getenv("NOT_THERE"), "the environment");

    char* end;
    check(strtol("-77rest", &end, 10) == -77 && !strcmp(end, "rest"), "strtol and its end pointer");
    check(strtoll("-1234567890123", NULL, 10) == -1234567890123ll && strtoull("ffffffffffff", NULL, 16) == 0xffffffffffffull &&
              atoll("5000000000") == 5000000000ll,
          "64-bit results");
    check(strtod("2.75e2x", &end) == 275.0 && *end == 'x' && strtof("0.5", NULL) == 0.5f, "floating point results");
    double whole = 0;
    check(sin(0.0) == 0.0 && pow(2.0, 10.0) == 1024.0 && sqrtf(9.0f) == 3.0f && floor(-1.5) == -2.0 && modf(3.25, &whole) == 0.25 &&
              whole == 3.0 && ldexp(1.5, 4) == 24.0,
          "mathematics");
    check(g_wide / 1000 == 20015998343ll && g_wide % 1000 == 868 && (g_wide * 3) >> 1 == 30023997515802ll, "64-bit arithmetic");
    check((long long)(g_double * 4e9) == 10000000000ll && (double)g_wide == 20015998343868.0, "64-bit numbers and doubles");
    check(!strcmp(number(argc + 2), "three") && !strcmp(number(argc + 100), "many"), "a jump table");

    const char* file = "/tmp/m32_test_file";
    int fd = open(file, 0x0602, 0644);  // O_RDWR | O_CREAT | O_TRUNC
    good = fd >= 0 && write(fd, "0123456789", 10) == 10 && lseek(fd, -4, 2) == 6 && read(fd, text, 4) == 4 && !memcpy(text + 4, "", 1) == 0;
    text[4] = 0;
    check(good && !strcmp(text, "6789"), "a file");
    check(lseek(fd, 5000000000ll, 0) == 5000000000ll && ftruncate(fd, 12) == 0 && lseek(fd, 0, 2) == 12, "64-bit file offsets");
    close(fd);
    void* stream = fopen(file, "rb+");
    good = stream && fread(text, 1, 5, stream) == 5 && ftell(stream) == 5 && fseek(stream, 0, 0) == 0 && fprintf(stream, "%03d", 42) == 3 &&
           fseek(stream, 0, 0) == 0 && fread(text, 1, 4, stream) == 4;
    text[4] = 0;
    check(good && !strcmp(text, "0423"), "a stream");
    if (stream) fclose(stream);
    unlink(file);
    errno = 0;
    check(open("/no/such/file", 0) == -1 && errno == 2, "errno");

    long when = 86400 * 365;
    struct tm* t = gmtime(&when);
    strftime(text, sizeof text, "%Y-%m-%d", t);
    check(t->tm_year == 71 && !strcmp(text, "1971-01-01") && time(NULL) > 1700000000, "time");
    const uint64_t before = mach_absolute_time();
    const struct timespec nap = {0, 2000000};
    nanosleep(&nap, NULL);
    check(mach_absolute_time() > before, "mach_absolute_time");

    pthread_t threads[4];
    void* result;
    pthread_mutex_init(&g_lock, NULL);
    pthread_cond_init(&g_said, NULL);
    pthread_key_create(&g_key, key_gone);
    good = 1;
    for (i = 0; i < 4; i++) good &= pthread_create(&threads[i], NULL, runs, (void*)(long)i) == 0;
    pthread_mutex_lock(&g_lock);
    while (g_turn < 4) pthread_cond_wait(&g_said, &g_lock);
    pthread_mutex_unlock(&g_lock);
    for (i = 0; i < 4; i++) good &= pthread_join(threads[i], &result) == 0 && result == (void*)(long)(i + 100);
    check(good && g_sum == 80000, "threads, a condition and their results");
    check(g_gone == 100, "thread-specific data and its destructors");
    const struct section32* s = getsectbynamefromheader(_dyld_get_image_header(0), "__TEXT", "__text");
    const unsigned here = (unsigned)&number - _dyld_get_image_vmaddr_slide(0);
    check(s && !strcmp(s->name, "__text") && here >= s->addr && here < s->addr + s->size && getsectbyname("__TEXT", "__text") == s &&
              !getsectbynamefromheader(_dyld_get_image_header(0), "__TEXT", "__none"), "a section by its name");
    const unsigned top = (unsigned)pthread_get_stackaddr_np(pthread_self()), local = (unsigned)&top;
    check(local < top && local >= top - pthread_get_stacksize_np(pthread_self()), "the main thread's stack");
    check(walks(mmap(NULL, 0x10000, 3, 0x1002, -1, 0)), "a walk over the address space");
    check(looked_at((void*)0), "a thread at work, stopped and looked at");
    check(looked_at((void*)1), "a sleeping one");
    check(stopped_often(), "one stopped 300 times");
    check(lists(), "the lists of its threads and of the processors' load, asked for 3000 times and given back");
    tzset();
    void* const any = (void*)-2;  // RTLD_DEFAULT
    check(dlsym(any, "tzset") && dlsym(any, "CFRunLoopRun") && dlsym(any, "NSURLSessionTaskPriorityLow") && !dlsym(any, "NoSuchName"),
          "functions without arguments and numbers of the system by name");

    check(!strcmp((const char*)0xffff0000, "commpage 32-bit") && (*(const uint32_t*)0xffff0020 & 7) == 7, "the kernel's page of facts");

    char machine[32] = "";
    size_t machine_size = sizeof(machine);
    check(sysctlbyname("hw.machine", machine, &machine_size, NULL, 0) == 0 && !strcmp(machine, "x86_64") && machine_size == 7, "an Intel Mac");
    processor();

    const int jumped = setjmp(g_buf);
    if (jumped == 0) deep(20);
    check(jumped == 7 && g_jumps == 0, "setjmp and longjmp");
    static volatile int s_outs;
    for (i = 0; i < 100; i++) {
        volatile int in_register = i;
        if (setjmp(g_buf) == 0) qsort(numbers, 100, sizeof(int), leaves);
        if (in_register == i) s_outs++;
    }
    check(s_outs == 100, "longjmp out of a function that qsort called");

    char list[20];  // a va_list, as a caller lays it out: a long double takes sixteen bytes
    *(long double*)list = 2.75L;
    *(int*)(list + 16) = 1234;
    vsnprintf(text, sizeof text, "%.3Lf %d", (va_list)list);
    check(!strcmp(text, "2.750 1234"), "a long double among the arguments");

    // code the program makes itself: mov eax, imm32; ret, and once more over the first one
    unsigned char* code = mmap(NULL, 4096, 7, 0x1002, -1, 0);
    good = code != (void*)-1;
    for (i = 1; good && i <= 3; i++) {
        code[0] = 0xb8;
        *(int*)(code + 1) = i * 1111;
        code[5] = 0xc3;
        good = ((int (*)(void))code)() == i * 1111;
    }
    check(good && munmap(code, 4096) == 0, "code made and changed by the program");
    keyboard();
    ends();
    segments();
    return done();
}