// What a program learns about the screen, asked the way SDL 2 and older games do: the displays, the modes as objects
// (Mac OS X 10.6 and later) and as dictionaries (before). A game that finds no mode here falls back to 1024x768.
#if defined(__i386__)
#include "../programs32/mac32.h"
#define finish done
typedef float CGFloat;
#else
#include "bench.h"
typedef double CGFloat;
#endif

typedef const void* CFTypeRef;
typedef long CFIndex;
typedef struct { CGFloat x, y, w, h; } CGRect;
typedef struct { int version; int scale; long long value; } Period;  // what the double is held against, not used
extern const void* kCFAllocatorDefault;
const void* CFStringCreateWithCString(const void*, const char*, unsigned);
CFIndex CFStringCompare(const void*, const void*, unsigned);
void CFRelease(const void*);
CFIndex CFArrayGetCount(const void*);
const void* CFArrayGetValueAtIndex(const void*, CFIndex);
const void* CFDictionaryGetValue(const void*, const void*);
unsigned char CFNumberGetValue(const void*, CFIndex, void*);

uint32_t CGMainDisplayID(void);
int CGGetOnlineDisplayList(uint32_t, uint32_t*, uint32_t*);
int CGGetActiveDisplayList(uint32_t, uint32_t*, uint32_t*);
uint32_t CGDisplayIsMain(uint32_t);
uint32_t CGDisplayMirrorsDisplay(uint32_t);
CGRect CGDisplayBounds(uint32_t);
size_t CGDisplayPixelsWide(uint32_t);
size_t CGDisplayPixelsHigh(uint32_t);
const void* CGDisplayCopyDisplayMode(uint32_t);
const void* CGDisplayCopyAllDisplayModes(uint32_t, const void*);
size_t CGDisplayModeGetWidth(const void*);
size_t CGDisplayModeGetHeight(const void*);
double CGDisplayModeGetRefreshRate(const void*);
uint32_t CGDisplayModeGetIOFlags(const void*);
unsigned char CGDisplayModeIsUsableForDesktopGUI(const void*);
const void* CGDisplayModeCopyPixelEncoding(const void*);
const void* CGDisplayModeRetain(const void*);
void CGDisplayModeRelease(const void*);
int CGDisplaySetDisplayMode(uint32_t, const void*, const void*);
const void* CGDisplayCurrentMode(uint32_t);
const void* CGDisplayAvailableModes(uint32_t);
const void* CGDisplayBestModeForParameters(uint32_t, size_t, size_t, size_t, int*);
int CGDisplaySwitchToMode(uint32_t, const void*);
int Gestalt(uint32_t, int*);

static const void* text(const char* s) { return CFStringCreateWithCString(NULL, s, 0x08000100); }
static int number(const void* mode, const char* key)
{
    int v = -1;
    const void* const k = text(key);
    const void* const n = CFDictionaryGetValue(mode, k);
    CFRelease(k);
    return n && CFNumberGetValue(n, 3, &v) ? v : -1;
}
// A mode SDL takes: one whose pixels it knows.
static int taken(const void* mode, int wide, int high)
{
    const void* const encoding = CGDisplayModeCopyPixelEncoding(mode);
    const void* const wanted = text("--------RRRRRRRRGGGGGGGGBBBBBBBB");
    const int known = encoding && CFStringCompare(encoding, wanted, 1) == 0;
    if (encoding) CFRelease(encoding);
    CFRelease(wanted);
    return known && (int)CGDisplayModeGetWidth(mode) == wide && (int)CGDisplayModeGetHeight(mode) == high;
}

int main(void)
{
    uint32_t count = 77, ids[4] = {0, 0, 0, 0};
    check(CGGetOnlineDisplayList(0, NULL, &count) == 0 && count == 1, "one display is counted");
    check(CGGetOnlineDisplayList(4, ids, &count) == 0 && count == 1 && ids[0] == CGMainDisplayID(), "it is the main one");
#if defined(__aarch64__)
    check(ids[0] == 1, "number 1 as on the Macs with such processors");
#else
    check(ids[0] > 0xFFFF, "a large number as on the Macs with such processors: a small one may have a meaning to the program");
#endif
    count = 77;
    check(CGGetActiveDisplayList(4, ids, &count) == 0 && count == 1 && CGDisplayIsMain(ids[0]) && !CGDisplayMirrorsDisplay(ids[0]), "it is active and mirrors none");
    const int wide = (int)CGDisplayPixelsWide(ids[0]), high = (int)CGDisplayPixelsHigh(ids[0]);
    const CGRect all = CGDisplayBounds(ids[0]);
    printf("     %d x %d\n", wide, high);
    check(wide >= 320 && high >= 200 && all.x == 0 && all.y == 0 && all.w == wide && all.h == high, "its size, in numbers and as a rectangle");

    int version = 0;
    check(Gestalt(0x73797376 /* sysv */, &version) == 0 && version >= 0x1060, "a system that has modes as objects");
    const void* const now = CGDisplayCopyDisplayMode(ids[0]);
    check(now && taken(now, wide, high), "the mode it is in");
    const double rate = now ? CGDisplayModeGetRefreshRate(now) : -1;
    printf("     %d.%02d Hz\n", (int)rate, (int)(rate * 100) % 100);
    check(rate == 0 || (rate >= 24 && rate <= 240), "its refresh rate");
    check(now && CGDisplayModeIsUsableForDesktopGUI(now) && (CGDisplayModeGetIOFlags(now) & 3) == 3, "it is valid and safe");
    const void* const modes = CGDisplayCopyAllDisplayModes(ids[0], NULL);
    const int n = modes ? (int)CFArrayGetCount(modes) : 0;
    int good = 0, own = 0;
    for (int i = 0; i < n; i++) {
        const void* const m = CFArrayGetValueAtIndex(modes, i);
        if (!m) continue;
        CGDisplayModeRetain(m);
        good += taken(m, (int)CGDisplayModeGetWidth(m), (int)CGDisplayModeGetHeight(m));
        own += taken(m, wide, high);
        CGDisplayModeRelease(m);
    }
    printf("     %d modes\n", n);
    check(n > 0 && good == n && own >= 1, "every mode of the list is one a game can take, the screen's among them");
    check(now && CGDisplaySetDisplayMode(ids[0], now, NULL) == 0, "it can be set");
    if (modes) CFRelease(modes);
    if (now) CGDisplayModeRelease(now);

    const void* const old = CGDisplayCurrentMode(ids[0]);
    check(old && number(old, "Width") == wide && number(old, "Height") == high && number(old, "BitsPerPixel") == 32 && number(old, "RefreshRate") >= 0,
          "the mode as a dictionary");
    const void* const list = CGDisplayAvailableModes(ids[0]);
    check(list && CFArrayGetCount(list) >= 1 && number(CFArrayGetValueAtIndex(list, 0), "Width") > 0, "and a list of them");
    int exact = 7;
    const void* const best = CGDisplayBestModeForParameters(ids[0], 32, (size_t)wide, (size_t)high, &exact);
    check(best && number(best, "Width") == wide && number(best, "Height") == high && exact == 1, "the best one for the screen's own size is exact");
    check(best && CGDisplaySwitchToMode(ids[0], best) == 0, "it can be switched to");
    return finish();
}
