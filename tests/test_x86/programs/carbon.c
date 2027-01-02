// What games from before about 2010 took from Carbon and its neighbours: atomic functions, tasks and queues, windows, memory behind
// handles, CoreFoundation's less used calls. Hearts of Iron III, 99 Levels To Hell and Dead Bits ended without them (2027-01-01).
#if defined(__i386__)
#include "../programs32/mac32.h"
#define finish done
typedef int int32_t;
typedef short int16_t;
#else
#include "bench.h"
typedef short int16_t;
#endif
typedef const void* CFTypeRef;
unsigned char CompareAndSwap(uint32_t, uint32_t, uint32_t*);
int32_t AddAtomic(int32_t, int32_t*);
int32_t IncrementAtomic(int32_t*);
int32_t DecrementAtomic(int32_t*);
int16_t AddAtomic16(int32_t, int16_t*);
signed char IncrementAtomic8(signed char*);
uint32_t BitAndAtomic(uint32_t, uint32_t*);
uint32_t BitOrAtomic(uint32_t, uint32_t*);
uint32_t BitXorAtomic(uint32_t, uint32_t*);
unsigned char TestAndSet(uint32_t, void*);
unsigned char TestAndClear(uint32_t, void*);
int MPCreateQueue(void**);
int MPDeleteQueue(void*);
int MPNotifyQueue(void*, void*, void*, void*);
int MPWaitOnQueue(void*, void**, void**, void**, int);
int MPCreateTask(int (*)(void*), void*, size_t, void*, void*, void*, uint32_t, void**);
int MPSetTaskWeight(void*, uint32_t);
void MPExit(int);
void* MPCurrentTaskID(void);
int32_t FixMul(int32_t, int32_t);
int32_t Long2Fix(int32_t);
void CopyPascalStringToC(const unsigned char*, char*);
short ResError(void);
short FSOpenResFile(const void*, signed char);
void* NewCWindow(void*, const short*, const unsigned char*, unsigned char, short, void*, unsigned char, long);
int CreateNewWindow(uint32_t, uint32_t, const short*, void**);
void DisposeWindow(void*);
void* GetWindowPort(void*);
void* GetWindowFromPort(void*);
int GetWindowBounds(void*, unsigned short, short*);
short* GetPortBounds(void*, short*);
void HideMenuBar(void);
void ShowMenuBar(void);
short NewTSMDocument(short, const uint32_t*, void**, long);
short ActivateTSMDocument(void*);
size_t CGDisplayPixelsWide(uint32_t);
size_t CGDisplayPixelsHigh(uint32_t);
CFTypeRef CFStringCreateWithCString(const void*, const char*, uint32_t);
void* CFArrayCreateMutable(const void*, long, const void*);
void* CFArrayCreateMutableCopy(const void*, long, CFTypeRef);
void CFArrayAppendValue(void*, CFTypeRef);
void CFArraySetValueAtIndex(void*, long, CFTypeRef);
CFTypeRef CFArrayGetValueAtIndex(CFTypeRef, long);
CFTypeRef CFStringCreateArrayBySeparatingStrings(CFTypeRef, CFTypeRef, CFTypeRef);
CFTypeRef CFStringCreateByCombiningStrings(CFTypeRef, CFTypeRef, CFTypeRef);
int CFStringGetCString(CFTypeRef, char*, long, uint32_t);
void CFRelease(CFTypeRef);
long CFArrayGetCount(CFTypeRef);
CFTypeRef CFLocaleGetSystem(void);
void sranddev(void);
extern const int kCFTypeArrayCallBacks;
#if defined(__i386__)
void** NewHandle(long);
void** NewHandleClear(long);
void DisposeHandle(void**);
long GetHandleSize(void**);
void SetHandleSize(void**, long);
void HLock(void**);
void HUnlock(void**);
#endif

static void atomics(void)
{
    uint32_t cell = 5;
    check(CompareAndSwap(5, 7, &cell) && cell == 7 && !CompareAndSwap(5, 9, &cell) && cell == 7, "a value exchanged where it is the one thought of");
    int32_t n = 10;
    check(AddAtomic(5, &n) == 10 && IncrementAtomic(&n) == 15 && DecrementAtomic(&n) == 16 && n == 15, "sums answer what was there before");
    int16_t half[2] = {-2, 77};
    signed char quarter[2] = {127, 3};
    check(AddAtomic16(3, half) == -2 && half[0] == 1 && half[1] == 77 && IncrementAtomic8(quarter) == 127 && quarter[0] == -128 && quarter[1] == 3,
          "the smaller ones leave their neighbours alone");
    uint32_t bits = 0xf0;
    check(BitAndAtomic(0x30, &bits) == 0xf0 && BitOrAtomic(3, &bits) == 0x30 && BitXorAtomic(0x11, &bits) == 0x33 && bits == 0x22, "bits");
    unsigned char row[2] = {0, 0};
    check(!TestAndSet(9, row) && TestAndSet(9, row) && row[0] == 0 && row[1] == 0x40 && TestAndClear(9, row) && !TestAndClear(9, row) && row[1] == 0,
          "one bit, counted from the highest");
}

static void* g_queue;
static int g_ran;
static void* g_id;
static int task(void* p)
{
    g_ran += p == &g_ran;
    g_id = MPCurrentTaskID();
    return 42;
}
static int leaves(void* p)
{
    MPNotifyQueue(g_queue, p, NULL, (void*)1);
    MPExit(7);
    return 8;
}
static void tasks(void)
{
    void *id = NULL, *a = NULL, *b = NULL, *c = NULL;
    check(MPCreateQueue(&g_queue) == 0 && g_queue, "a queue");
    check(MPWaitOnQueue(g_queue, &a, &b, &c, 0) != 0, "with nothing in it");
    check(MPCreateTask(task, &g_ran, 0, g_queue, &a, &b, 0, &id) == 0 && id && MPSetTaskWeight(id, 100) == 0, "a task");
    check(MPWaitOnQueue(g_queue, &a, &b, &c, 0x7fffffff) == 0 && a == &a && b == &b && (size_t)c == 42 && g_ran == 1, "which ran and said its end");
    check(g_id == id && g_id != MPCurrentTaskID(), "under its own name");
    check(MPCreateTask(leaves, &g_ran, 65536, g_queue, &b, &a, 0, &id) == 0 && MPWaitOnQueue(g_queue, &a, &b, &c, 5000) == 0 && a == &g_ran && !b && (size_t)c == 1,
          "another says something first");
    check(MPWaitOnQueue(g_queue, &a, &b, &c, 5000) == 0 && a == &b && b == &a && (size_t)c == 7, "and leaves by MPExit");
    check(MPDeleteQueue(g_queue) == 0 && MPDeleteQueue(NULL) != 0, "the queue is gone");
}

static void windows(void)
{
    const short w = (short)CGDisplayPixelsWide(1), h = (short)CGDisplayPixelsHigh(1), asked[4] = {10, 10, 90, 90};
    short r[4] = {1, 1, 1, 1}, s[4] = {1, 1, 1, 1};
    void *window = NewCWindow(NULL, asked, (const unsigned char*)"\001w", 0, 0, (void*)-1, 0, 0), *other = NULL, *text = NULL;
    void* const port = GetWindowPort(window);
    check(window && port && GetWindowFromPort(port) == window && !GetWindowPort(NULL), "a window and its port");
    check(w > 0 && h > 0 && GetWindowBounds(window, 33, r) == 0 && r[0] == 0 && r[1] == 0 && r[2] == h && r[3] == w, "it has the whole screen");
    check(GetPortBounds(port, s) == s && s[2] == h && s[3] == w, "its port as well");
    check(CreateNewWindow(6, 0, asked, &other) == 0 && other && CreateNewWindow(6, 0, asked, NULL) != 0, "the newer call for one");
    HideMenuBar();
    ShowMenuBar();
    DisposeWindow(window);
    const uint32_t kind = 0x75736964;
    check(NewTSMDocument(1, &kind, &text, 0) == 0 && text && ActivateTSMDocument(text) == 0, "a document for the keyboard");
}

static void memory(void)
{
#if defined(__i386__)
    char** const h = (char**)NewHandleClear(10);
    check(h && *h && GetHandleSize((void**)h) == 10 && (*h)[0] == 0 && (*h)[9] == 0, "memory behind a handle");
    HLock((void**)h);
    memcpy(*h, "123456789", 10);
    HUnlock((void**)h);
    SetHandleSize((void**)h, 100000);
    check(GetHandleSize((void**)h) == 100000 && !strcmp(*h, "123456789"), "which grows");
    (*h)[99999] = 1;
    DisposeHandle((void**)h);
    void** const none = NewHandle(0);
    check(none && GetHandleSize(none) == 0, "and may be empty");
    DisposeHandle(none);
#endif
    char text[8] = "xxxxxxx";
    CopyPascalStringToC((const unsigned char*)"\003abcdef", text);
    check(!strcmp(text, "abc") && FixMul(Long2Fix(3), 0x8000) == 0x18000, "a string with its length in front, a number with a point");
    check(FSOpenResFile("nothing", 1) == -1 && ResError() != 0, "no file has resources, and that is said");
}

static void lists(void)
{
    const CFTypeRef one = CFStringCreateWithCString(NULL, "one", 0x08000100), two = CFStringCreateWithCString(NULL, "two", 0x08000100);
    void* const first = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    CFArrayAppendValue(first, one);
    void* const second = CFArrayCreateMutableCopy(NULL, 0, first);
    CFArraySetValueAtIndex(second, 0, two);
    CFArraySetValueAtIndex(second, 1, one);
    CFArraySetValueAtIndex(second, 5, one);
    check(CFArrayGetCount(first) == 1 && CFArrayGetValueAtIndex(first, 0) == one, "a list stays as it is");
    {
        CFTypeRef const line = CFStringCreateWithCString(NULL, "en,fr,,de", 0x08000100), comma = CFStringCreateWithCString(NULL, ",", 0x08000100);
        CFTypeRef const dash = CFStringCreateWithCString(NULL, " - ", 0x08000100);
        CFTypeRef const parts = CFStringCreateArrayBySeparatingStrings(NULL, line, comma), joined = CFStringCreateByCombiningStrings(NULL, parts, dash);
        char text[40] = "";
        check(CFArrayGetCount(parts) == 4 && CFStringGetCString(joined, text, sizeof text, 0x08000100) && strcmp(text, "en - fr -  - de") == 0,
              "a text is taken apart and put together");
        CFRelease(joined), CFRelease(parts), CFRelease(dash), CFRelease(comma), CFRelease(line);
    }
    check(CFArrayGetCount(second) == 2 && CFArrayGetValueAtIndex(second, 0) == two && CFArrayGetValueAtIndex(second, 1) == one, "while its copy is changed");
    check(CFLocaleGetSystem() && CFLocaleGetSystem() == CFLocaleGetSystem(), "the system's language");
    sranddev();
}

// ---- Carbon's events: who hears one, in which order, and what it carries
typedef struct { uint32_t cls, kind; } Kind;
typedef struct { uint32_t signature; int32_t id; } Identity;
#if defined(__i386__)
typedef float Real;  // CGFloat
#else
typedef double Real;
#endif
typedef struct { Real x, y; } Spot;
typedef struct { Real x, y, w, h; } Box;
typedef int (*Hears)(void*, void*, void*);
int CreateEvent(const void*, uint32_t, uint32_t, double, uint32_t, void**);
void ReleaseEvent(void*);
uint32_t GetEventClass(void*);
uint32_t GetEventKind(void*);
int SetEventParameter(void*, uint32_t, uint32_t, size_t, const void*);
int GetEventParameter(void*, uint32_t, uint32_t, uint32_t*, size_t, size_t*, void*);
void* GetApplicationEventTarget(void);
void* GetEventDispatcherTarget(void);
void* GetWindowEventTarget(void*);
void* GetMainEventQueue(void);
void* GetMainEventLoop(void);
int InstallEventHandler(void*, Hears, size_t, const Kind*, void*, void**);
int RemoveEventHandler(void*);
int CallNextEventHandler(void*, void*);
int SendEventToEventTarget(void*, void*);
int PostEventToQueue(void*, void*, short);
size_t GetNumEventsInQueue(void*);
int ReceiveNextEvent(size_t, const Kind*, double, unsigned char, void**);
int InstallEventLoopTimer(void*, double, double, void (*)(void*, void*), void*, void**);
int RemoveEventLoopTimer(void*);
void RunApplicationEventLoop(void);
void QuitApplicationEventLoop(void);

enum { kOurs = 0x6f757273, kFirst = 0x66727374, kLong = 0x6c6f6e67, kShort = 0x73686f72, kWhere = 0x6d6c6f63, kSpot = 0x68697074, kOldSpot = 0x51447074,
       kNotHandled = -9874, kTimedOut = -9875 };
static char g_said[32];
static int g_now;
static int first(void* next, void* event, void* data)
{
    g_said[g_now++] = *(const char*)data;
    return GetEventKind(event) == 2 ? 0 : CallNextEventHandler(next, event);
}
static int leaves_it(void* next, void* event, void* data)
{
    g_said[g_now++] = *(const char*)data;
    return kNotHandled;
}
static int heard(const char* what)
{
    g_said[g_now] = 0;
    g_now = 0;
    return !strcmp(g_said, what);
}
static void ticks(void* timer, void* data)
{
    if (++*(int*)data == 3) QuitApplicationEventLoop();
}

static void events(void)
{
    const Kind kinds[2] = {{kOurs, 1}, {kOurs, 2}};
    void *event = NULL, *a = NULL, *b = NULL, *c = NULL, *window = NULL, *got = NULL, *timer = NULL;
    const short bounds[4] = {20, 10, 320, 410};
    check(CreateEvent(NULL, kOurs, 1, 0, 0, &event) == 0 && GetEventClass(event) == kOurs && GetEventKind(event) == 1, "an event");
    int32_t value = -5;
    short half = 0;
    uint32_t type = 0;
    size_t size = 0;
    check(SetEventParameter(event, kFirst, kLong, 4, &value) == 0 && GetEventParameter(event, kFirst, kShort, &type, 2, &size, &half) == 0 && half == -5 &&
          size == 2 && type == kShort, "a number in it, asked for as a smaller one");
    const Spot at = {12.5f, 30};
    Spot back = {0, 0};
    short old[2] = {0, 0};
    check(SetEventParameter(event, kWhere, kSpot, sizeof at, &at) == 0 && GetEventParameter(event, kWhere, kSpot, NULL, sizeof back, NULL, &back) == 0 &&
          back.x == 12.5f && back.y == 30 && GetEventParameter(event, kWhere, kOldSpot, NULL, 4, NULL, old) == 0 && old[0] == 30 && old[1] == 12, "a place, in both forms");
    check(GetEventParameter(event, kLong, kLong, NULL, 4, NULL, &value) == -9870, "what it does not carry");

    check(CreateNewWindow(6, 1u << 19, bounds, &window) == 0, "a window of its own size");
    check(InstallEventHandler(GetApplicationEventTarget(), first, 2, kinds, "a", &a) == 0 && InstallEventHandler(GetWindowEventTarget(window), first, 2, kinds, "w", &b) == 0 &&
          InstallEventHandler(GetWindowEventTarget(window), leaves_it, 1, kinds, "x", &c) == 0, "three who listen");
    check(SendEventToEventTarget(event, GetWindowEventTarget(window)) == kNotHandled && heard("xwa"), "the newest first, then the others, then the application");
    ReleaseEvent(event);
    CreateEvent(NULL, kOurs, 2, 0, 0, &event);
    check(SendEventToEventTarget(event, GetWindowEventTarget(window)) == 0 && heard("w"), "one who takes it ends the way");
    check(RemoveEventHandler(b) == 0 && SendEventToEventTarget(event, GetWindowEventTarget(window)) == 0 && heard("a"), "nobody hears after the removal");

    check(PostEventToQueue(GetMainEventQueue(), event, 1) == 0 && GetNumEventsInQueue(GetMainEventQueue()) == 1, "in the queue");
    check(ReceiveNextEvent(1, kinds, 0, 1, &got) == kTimedOut, "another kind is not there");
    check(ReceiveNextEvent(2, kinds, 1, 1, &got) == 0 && got == event && GetNumEventsInQueue(GetMainEventQueue()) == 0, "this one is, and is taken out");
    check(SendEventToEventTarget(got, GetEventDispatcherTarget()) == 0 && heard("a"), "the dispatcher gives it to the application");
    ReleaseEvent(got);
    ReleaseEvent(event);
    RemoveEventHandler(a);
    RemoveEventHandler(c);

    int n = 0;
    check(InstallEventLoopTimer(GetMainEventLoop(), 0.01, 0.01, ticks, &n, &timer) == 0, "a timer");
    RunApplicationEventLoop();
    check(n == 3 && RemoveEventLoopTimer(timer) == 0, "which ends the program's loop");
    DisposeWindow(window);
}

// ---- which one is active. BioShock Infinite puts a black one behind its own for the full screen, never to be active
void ShowWindow(void*);
void HideWindow(void*);
void SelectWindow(void*);
void SendBehind(void*, void*);
void* FrontWindow(void);
unsigned char IsWindowActive(void*);
unsigned char IsWindowVisible(void*);
int ActivateWindow(void*, unsigned char);
int SetWindowActivationScope(void*, uint32_t);
int GetWindowActivationScope(void*, uint32_t*);
static int g_left;
static int left_it(void* next, void* event, void* data)
{
    g_left++;
    return kNotHandled;
}
static void* one_more(void)
{
    const short bounds[4] = {0, 0, 100, 100};
    void* w = NULL;
    CreateNewWindow(13, 0, bounds, &w);
    return w;
}
static void active(void)
{
    const Kind deactivated[1] = {{0x77696e64, 6}};
    void *const game = one_more(), *listener = NULL;
    ShowWindow(game);
    InstallEventHandler(GetWindowEventTarget(game), left_it, 1, deactivated, NULL, &listener);
    check(IsWindowActive(game) && FrontWindow() == game, "a window that is shown is the active one");
    void* const cover = one_more();
    uint32_t scope = 7;
    check(GetWindowActivationScope(cover, &scope) == 0 && scope == 2 && SetWindowActivationScope(cover, 0) == 0 && GetWindowActivationScope(cover, &scope) == 0 && scope == 0,
          "one that never becomes active");
    SendBehind(cover, NULL);
    ShowWindow(cover);
    check(IsWindowVisible(cover) && IsWindowActive(game) && FrontWindow() == game && g_left == 0, "shown behind the game's, which hears nothing of it");
    SelectWindow(cover);
    check(FrontWindow() == cover && IsWindowActive(game) && g_left == 0, "nor when it is brought to the front");
    void* const behind = one_more();
    SendBehind(behind, NULL);
    ShowWindow(behind);
    check(IsWindowActive(game) && g_left == 0, "one that stands behind is not active either");
    void* const message = one_more();
    ShowWindow(message);
    check(IsWindowActive(message) && g_left == 1, "a new one in front is");
    HideWindow(message);
    check(IsWindowActive(game), "and gives it back");
    check(ActivateWindow(cover, 1) == 0 && IsWindowActive(cover), "the program itself may do it");
    DisposeWindow(cover), DisposeWindow(behind), DisposeWindow(message), DisposeWindow(game);
}

// ---- its views, and a view class of the program's own
extern const Identity kHIViewWindowContentID;
void* HIViewGetRoot(void*);
int HIViewFindByID(void*, Identity, void**);
int HIViewAddSubview(void*, void*);
int HIViewGetBounds(void*, Box*);
int HIViewGetFrame(void*, Box*);
int HIViewSetFrame(void*, const Box*);
void* HIViewGetSuperview(void*);
int SetControlID(void*, const Identity*);
int HIObjectRegisterSubclass(CFTypeRef, CFTypeRef, uint32_t, Hears, size_t, const Kind*, void*, void**);
int HIObjectCreate(CFTypeRef, void*, void**);
void* HIObjectDynamicCast(void*, CFTypeRef);
int CreateNibReference(CFTypeRef, void**);
short GetMBarHeight(void);
int GetStandardAlertDefaultParams(void*, uint32_t);
int CreateStandardAlert(short, CFTypeRef, CFTypeRef, const void*, void**);
void* GetDialogWindow(void*);
int AutoSizeDialog(void*);
int RunStandardAlert(void*, void*, short*);
enum { kObject = 0x68696f62, kInstance = 0x68696f69, kPointer = 0x766f6964 };
static int g_built;
static char g_own;
static int of_class(void* next, void* event, void* data)
{
    void* view = NULL;
    switch (GetEventKind(event)) {
    case 1:  // construct: the program's own data goes in where the view comes out
        GetEventParameter(event, kInstance, kObject, NULL, sizeof view, NULL, &view);
        g_built += view != NULL;
        view = &g_own;
        return SetEventParameter(event, kInstance, kPointer, sizeof view, &view);
    case 2:
        g_built += data == &g_own ? 10 : 1000;
        return CallNextEventHandler(next, event);
    }
    return kNotHandled;
}

static void views(void)
{
    const short bounds[4] = {20, 10, 320, 410};
    const Kind kinds[3] = {{kObject, 1}, {kObject, 2}, {kObject, 3}};
    const Identity mine = {kOurs, 7};
    const Box place = {5, 6.5f, 70, 80};
    Box r = {0, 0, 0, 0};
    void *window = NULL, *content = NULL, *view = NULL, *found = NULL;
    const CFTypeRef name = CFStringCreateWithCString(NULL, "own.view", 0x08000100), base = CFStringCreateWithCString(NULL, "com.apple.hiview", 0x08000100);
    CreateNewWindow(6, 1u << 19, bounds, &window);
    check(HIViewFindByID(HIViewGetRoot(window), kHIViewWindowContentID, &content) == 0 && HIViewGetBounds(content, &r) == 0 && r.x == 0 && r.y == 0 && r.w == 400 && r.h == 300,
          "the window's content has its size");
    check(HIObjectRegisterSubclass(name, base, 0, of_class, 3, kinds, &g_own, NULL) == 0 && HIObjectCreate(name, NULL, &view) == 0 && view && g_built == 11,
          "a view of a class of the program's");
    check(HIObjectDynamicCast(view, name) == &g_own, "which has the program's data");
    check(HIViewAddSubview(content, view) == 0 && HIViewGetSuperview(view) == content && SetControlID(view, &mine) == 0 && HIViewFindByID(HIViewGetRoot(window), mine, &found) == 0 &&
          found == view, "found by its number in the window");
    check(HIViewSetFrame(view, &place) == 0 && HIViewGetFrame(view, &r) == 0 && r.x == 5 && r.y == 6.5f && r.w == 70 && r.h == 80 && HIViewGetBounds(view, &r) == 0 && r.x == 0 && r.w == 70,
          "its place");
    DisposeWindow(window);

    void* nib = (void*)1;
    check(CreateNibReference(name, &nib) != 0 && !nib && GetMBarHeight() == 0, "no such nib, no menu bar");
    unsigned char alert[64];
    short button = 0;
    void* box = NULL;
    check(GetStandardAlertDefaultParams(alert, 0) == 0 && CreateStandardAlert(0, name, base, alert, &box) == 0 && box && !GetDialogWindow(box) && AutoSizeDialog(box) == 0 &&
          RunStandardAlert(box, NULL, &button) == 0 && button == 1, "a message box answers by its first button");
}

// ---- a file read and written at once, and encodings by their other names
CFTypeRef CFURLCreateFromFileSystemRepresentation(const void*, const unsigned char*, long, unsigned char);
CFTypeRef CFDataCreate(const void*, const unsigned char*, long);
long CFDataGetLength(CFTypeRef);
const unsigned char* CFDataGetBytePtr(CFTypeRef);
unsigned char CFURLWriteDataAndPropertiesToResource(CFTypeRef, CFTypeRef, CFTypeRef, int32_t*);
unsigned char CFURLCreateDataAndPropertiesFromResource(const void*, CFTypeRef, CFTypeRef*, CFTypeRef*, CFTypeRef, int32_t*);
unsigned long CFStringConvertEncodingToNSStringEncoding(uint32_t);
uint32_t CFStringConvertNSStringEncodingToEncoding(unsigned long);
uint32_t CFStringConvertEncodingToWindowsCodepage(uint32_t);
CFTypeRef CFStringConvertEncodingToIANACharSetName(uint32_t);
uint32_t CFStringConvertIANACharSetNameToEncoding(CFTypeRef);
int getpid(void);
int unlink(const char*);

static void files(void)
{
    char path[64];
    snprintf(path, sizeof path, "/tmp/carbon_%d.bin", getpid());
    const CFTypeRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const unsigned char*)path, (long)strlen(path), 0), bytes = CFDataCreate(NULL, (const unsigned char*)"a\0b", 3);
    CFTypeRef read = NULL;
    int32_t why = 1;
    check(!CFURLCreateDataAndPropertiesFromResource(NULL, url, &read, NULL, NULL, &why) && !read && why == -12, "a file that is not there");
    check(CFURLWriteDataAndPropertiesToResource(url, bytes, NULL, &why) && why == 0, "written");
    check(CFURLCreateDataAndPropertiesFromResource(NULL, url, &read, NULL, NULL, &why) && why == 0 && read && CFDataGetLength(read) == 3 && CFDataGetBytePtr(read)[2] == 'b', "and read");
    unlink(path);
    check(CFStringConvertEncodingToNSStringEncoding(0x08000100) == 4 && CFStringConvertEncodingToNSStringEncoding(0x14000100) == 0x94000100ul && CFStringConvertEncodingToNSStringEncoding(0) == 30,
          "encodings as Foundation counts them");
    check(CFStringConvertNSStringEncodingToEncoding(12) == 0x0500 && CFStringConvertNSStringEncodingToEncoding(0x94000100ul) == 0x14000100 && CFStringConvertNSStringEncodingToEncoding(99) == 0xffffffffu,
          "and back");
    check(CFStringConvertEncodingToWindowsCodepage(0x0502) == 1251 && CFStringConvertIANACharSetNameToEncoding(CFStringConvertEncodingToIANACharSetName(0x0201)) == 0x0201, "by Windows' number and by name");
}

int main(void)
{
    atomics();
    tasks();
    windows();
    memory();
    lists();
    events();
    active();
    views();
    files();
    return finish();
}
