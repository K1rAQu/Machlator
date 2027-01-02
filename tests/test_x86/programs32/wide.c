// Values of 64 bits between the arguments and among the answers, where `long` has 32: DiRT 3 gave the date of a file to
// UCConvertLongDateTimeToCFAbsoluteTime, its second word was taken for the place of the answer, and the answer written over its code.
#include "mac32.h"

typedef long long int64_t;
typedef struct { int64_t value; int timescale; unsigned flags; int64_t epoch; } CMTime;
_Static_assert(sizeof(CMTime) == 24, "CMTime of an i386 program");
typedef struct { unsigned version; int scale; int64_t time; uint64_t host; double rate; int64_t period; char smpte[24]; uint64_t flags, reserved; } Stamp;
_Static_assert(sizeof(Stamp) == 80, "CVTimeStamp of an i386 program");

int UCConvertLongDateTimeToCFAbsoluteTime(int64_t, double*);
int UCConvertCFAbsoluteTimeToLongDateTime(double, int64_t*);
uint64_t AudioGetCurrentHostTime(void);
uint64_t AudioConvertHostTimeToNanos(uint64_t);
uint64_t mach_absolute_time(void);
CMTime CMTimeMake(int64_t, int);
double CMTimeGetSeconds(CMTime);
int CMTimeCompare(CMTime, CMTime);
CMTime CMTimeAdd(CMTime, CMTime);
uint64_t CGEventSourceFlagsState(int);
int64_t OSAtomicIncrement64(volatile int64_t*);
int CVDisplayLinkCreateWithActiveCGDisplays(void**);
int CVDisplayLinkSetOutputCallback(void*, int (*)(void*, const Stamp*, const Stamp*, uint64_t, uint64_t*, void*), void*);
int CVDisplayLinkStart(void*);
int CVDisplayLinkStop(void*);
void* dispatch_get_global_queue(long, unsigned long);
void* dispatch_source_create(const void*, unsigned long, unsigned long, void*);
void dispatch_source_set_timer(void*, uint64_t, uint64_t, uint64_t);
void dispatch_source_set_event_handler_f(void*, void (*)(void*));
void dispatch_set_context(void*, void*);
void dispatch_resume(void*);
void dispatch_source_cancel(void*);
uint64_t dispatch_time(uint64_t, int64_t);
extern char _dispatch_source_type_timer;
int usleep(unsigned);

static volatile int g_links, g_wrong, g_ticks;
static int link(void* l, const Stamp* now, const Stamp* out, uint64_t flags, uint64_t* answer, void* info)
{
    if (info != &g_links || !l || !now || !out || flags != 0 || out->host < now->host || now->host == 0) g_wrong++;
    g_links++;
    return 0;
}
static void tick(void* info)
{
    if (info == &g_ticks) g_ticks++;
}

int main(void)
{
    struct { double at; unsigned behind; } date = {-1, 0x12345678};
    struct { int64_t at; unsigned behind; } back = {-1, 0x12345678};
    const int64_t when = 3061152000ll + 500000000;  // in 2016, more than a signed word holds
    check(UCConvertLongDateTimeToCFAbsoluteTime(when, &date.at) == 0 && date.at > 499900000 && date.at < 500100000 && date.behind == 0x12345678,
          "a date in seconds since 1904");
    check(UCConvertCFAbsoluteTimeToLongDateTime(date.at, &back.at) == 0 && back.at == when && back.behind == 0x12345678, "and back");

    const uint64_t a = mach_absolute_time(), b = AudioGetCurrentHostTime();
    check(b >= a && b - a < 5000000000ull && AudioConvertHostTimeToNanos(0x123456789abcull) == 0x123456789abcull, "the clock of the sound");

    const CMTime one = CMTimeMake(0x500000000ll, 0x1000000), two = CMTimeMake(1, 2), sum = CMTimeAdd(one, two);
    check(one.value == 0x500000000ll && one.timescale == 0x1000000 && one.flags == 1 && one.epoch == 0, "a time of a movie");
    check(CMTimeGetSeconds(one) == 1280.0 && CMTimeGetSeconds(sum) == 1280.5 && CMTimeCompare(one, two) == 1 && CMTimeCompare(two, one) == -1, "counted with");

    volatile int64_t many = 0xffffffffll;
    check(OSAtomicIncrement64(&many) == 0x100000000ll && many == 0x100000000ll, "a counter past 32 bits");
    check(CGEventSourceFlagsState(0) >> 32 == 0, "the modifier keys");

    void* l = NULL;
    check(CVDisplayLinkCreateWithActiveCGDisplays(&l) == 0 && l && CVDisplayLinkSetOutputCallback(l, link, (void*)&g_links) == 0 && CVDisplayLinkStart(l) == 0,
          "a display link");
    for (int i = 0; i < 200 && g_links < 3; i++) usleep(10000);
    CVDisplayLinkStop(l);
    printf("     %d calls, %d of them wrong\n", g_links, g_wrong);
    check(g_links >= 3 && g_wrong == 0, "called with its times, its flags and its own word");

    void* const timer = dispatch_source_create(&_dispatch_source_type_timer, 0, 0, dispatch_get_global_queue(0, 0));
    dispatch_set_context(timer, (void*)&g_ticks);
    dispatch_source_set_event_handler_f(timer, tick);
    dispatch_source_set_timer(timer, dispatch_time(0, 1000000), 5000000ull, 0);
    dispatch_resume(timer);
    for (int i = 0; i < 300 && g_ticks < 4; i++) usleep(10000);
    dispatch_source_cancel(timer);
    check(g_ticks >= 4, "a timer every 5 ms");
    return done();
}
