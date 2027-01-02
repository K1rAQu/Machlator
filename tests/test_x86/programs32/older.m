// What only programs from before Mac OS X 10.6 do: a framework found by the number of a folder (Unity 4's way to OpenGL), files by
// NSFileManager's first methods, a name that nobody has any more, the keyboard by its constant, an end by ExitToShell.
#include "mac32.h"

typedef signed char BOOL;
typedef unsigned NSUInteger;
#define nil ((id)0)
@interface NSObject {
    Class isa;
}
+ (id)alloc;
- (id)init;
@end
@class NSArray, NSDictionary;
@interface NSString : NSObject
+ (id)stringWithUTF8String:(const char*)s;
- (BOOL)isEqualToString:(NSString*)s;
@end
@interface NSConstantString : NSString {
    const char* text;
    unsigned int length;
}
@end
extern void* __CFConstantStringClassReference[];
@interface NSArray : NSObject
- (NSUInteger)count;
- (id)objectAtIndex:(NSUInteger)i;
@end
@interface NSDictionary : NSObject
- (id)objectForKey:(id)k;
@end
@interface NSNumber : NSObject
- (unsigned long long)unsignedLongLongValue;
@end
@interface NSAutoreleasePool : NSObject
- (void)drain;
@end
@interface NSFileManager : NSObject
+ (NSFileManager*)defaultManager;
- (BOOL)createDirectoryAtPath:(NSString*)p attributes:(NSDictionary*)a;
- (BOOL)createFileAtPath:(NSString*)p contents:(id)d attributes:(NSDictionary*)a;
- (BOOL)fileExistsAtPath:(NSString*)p;
- (BOOL)removeFileAtPath:(NSString*)p handler:(id)h;
- (BOOL)copyPath:(NSString*)a toPath:(NSString*)b handler:(id)h;
- (BOOL)movePath:(NSString*)a toPath:(NSString*)b handler:(id)h;
- (NSArray*)directoryContentsAtPath:(NSString*)p;
- (NSDictionary*)fileAttributesAtPath:(NSString*)p traverseLink:(BOOL)t;
- (NSDictionary*)fileSystemAttributesAtPath:(NSString*)p;
- (BOOL)createSymbolicLinkAtPath:(NSString*)p pathContent:(NSString*)c;
- (NSString*)pathContentOfSymbolicLinkAtPath:(NSString*)p;
@end
@interface NSDate : NSObject
+ (id)dateWithString:(NSString*)s;
- (double)timeIntervalSinceDate:(NSDate*)d;
- (double)timeIntervalSince1970;
- (id)dateWithCalendarFormat:(NSString*)f timeZone:(id)z;
@end
@interface NSCalendarDate : NSDate
+ (id)calendarDate;
- (int)yearOfCommonEra;
- (int)monthOfYear;
- (int)dayOfMonth;
- (int)dayOfWeek;
- (int)hourOfDay;
- (int)minuteOfHour;
- (int)secondOfMinute;
@end
extern NSString* const NSFileSize;
extern NSString* const NSFileSystemSize;

#pragma pack(push, 2)
typedef struct {
    void* link;
    short type, trap;
    void* command;
    void* completion;
    volatile short result;
    const unsigned char* name;
    short disk, reserved1;
    unsigned char reserved2, reserved3;
    const void* ref;
    uint32_t which;
    void* catalog;
    uint32_t length;
    const unsigned short* unicode;
    void* spec;
    void* parent;
    long folder;
} FirstHalf;  // as far as the folder's number, which the system has at 48
#pragma pack(pop)
typedef struct { unsigned char hidden[80]; } FSRef;
short FindFolder(short, uint32_t, unsigned char, short*, long*);
short PBMakeFSRefSync(void*);
int FSRefMakePath(const FSRef*, char*, uint32_t);
const void* CFURLCreateFromFSRef(const void*, const FSRef*);
const void* CFBundleCreate(const void*, const void*);
unsigned char CFBundleLoadExecutable(const void*);
void* CFBundleGetFunctionPointerForName(const void*, const void*);
const void* CFStringCreateWithCString(const void*, const char*, unsigned);
void CFRelease(const void*);
uint32_t glGetError(void);
const void* TISCopyCurrentKeyboardLayoutInputSource(void);
const void* TISGetInputSourceProperty(const void*, const void*);
extern const void* kTISPropertyUnicodeKeyLayoutData;
extern int a_variable_nobody_has[4];
void OSMemoryBarrier(void);
void NSDisableScreenUpdates(void);
void NSEnableScreenUpdates(void);
void CGRestorePermanentDisplayConfiguration(void);
void ExitToShell(void);
int getpid(void);

static void put(void* at, unsigned v) { memcpy(at, &v, 4); }
static void frameworks(void)
{
    short disk = 0;
    long folder = 0;
    check(FindFolder(-32766 /* kSystemDomain */, 0x6672616D /* fram */, 0, &disk, &folder) == 0 && folder, "the folder of the frameworks has a number");
    static unsigned char block[128];
    FSRef ref;
    memset(&ref, 0, sizeof ref);
    memset(block, 0, sizeof block);
    put(block + 18, (unsigned)"\020OpenGL.framework");
    memcpy(block + 22, &disk, 2);
    put(block + 48, (unsigned)folder);
    put(block + 60, (unsigned)&ref);
    short result = -1;
    const int made = PBMakeFSRefSync(block) == 0;
    memcpy(&result, block + 16, 2);
    char path[200] = "";
    check(made && result == 0 && FSRefMakePath(&ref, path, sizeof path) == 0 && !strcmp(path, "/System/Library/Frameworks/OpenGL.framework"),
          "OpenGL.framework in it");
    const void* const url = CFURLCreateFromFSRef(NULL, &ref);
    const void* const bundle = url ? CFBundleCreate(NULL, url) : NULL;
    check(bundle && CFBundleLoadExecutable(bundle), "is a bundle that loads");
    const void* const name = CFStringCreateWithCString(NULL, "glGetError", 0x08000100);
    const void* const wrong = CFStringCreateWithCString(NULL, "glNobodyHasThis", 0x08000100);
    uint32_t (*const ask)(void) = bundle ? (uint32_t (*)(void))CFBundleGetFunctionPointerForName(bundle, name) : NULL;
    check(ask && ask() == glGetError() && !CFBundleGetFunctionPointerForName(bundle, wrong), "with OpenGL's functions by name");
    CFRelease(name), CFRelease(wrong);
    if (bundle) CFRelease(bundle);
    if (url) CFRelease(url);
    put(block + 18, (unsigned)"\007Nowhere");
    check(PBMakeFSRefSync(block) != 0, "what is not in the folder has no reference");
}
static void files(void)
{
    NSFileManager* const fm = [NSFileManager defaultManager];
    char top[64], a[80], b[80], c[80], l[80];
    snprintf(top, sizeof top, "/tmp/mlr_older_%d", getpid());  // the variants of this test run side by side
    snprintf(a, sizeof a, "%s/a", top), snprintf(b, sizeof b, "%s/b", top), snprintf(c, sizeof c, "%s/c", top), snprintf(l, sizeof l, "%s/l", top);
    NSString *folder = [NSString stringWithUTF8String:top], *one = [NSString stringWithUTF8String:a], *two = [NSString stringWithUTF8String:b];
    NSString *three = [NSString stringWithUTF8String:c], *link = [NSString stringWithUTF8String:l];
    check([fm createDirectoryAtPath:folder attributes:nil] && [fm fileExistsAtPath:folder], "a folder");
    check([fm createFileAtPath:one contents:nil attributes:nil] && [fm copyPath:one toPath:two handler:nil] && [fm movePath:two toPath:three handler:nil] &&
              [fm fileExistsAtPath:one] && ![fm fileExistsAtPath:two] && [fm fileExistsAtPath:three],
          "a file copied and moved");
    check([[fm directoryContentsAtPath:folder] count] == 2, "two files in the folder");
    check([fm createSymbolicLinkAtPath:link pathContent:one] && [[fm pathContentOfSymbolicLinkAtPath:link] isEqualToString:one], "a link");
    check([[[fm fileAttributesAtPath:link traverseLink:1] objectForKey:NSFileSize] unsignedLongLongValue] == 0 && [fm fileAttributesAtPath:one traverseLink:0] &&
              ![fm fileAttributesAtPath:two traverseLink:1],
          "what is known of a file");
    check([[[fm fileSystemAttributesAtPath:folder] objectForKey:NSFileSystemSize] unsignedLongLongValue] > 0, "and of its disk");
    check([fm removeFileAtPath:one handler:nil] && ![fm fileExistsAtPath:one] && ![fm removeFileAtPath:one handler:nil], "one removed, once");
    check([fm removeFileAtPath:folder handler:nil] && ![fm fileExistsAtPath:folder], "the folder with the rest");
}

// Windows' time, which is counted from 1601, as Hearts of Iron III has it.
static void dates(void)
{
    NSDate* const first = [NSDate dateWithString:[NSString stringWithUTF8String:"1601-01-01 00:00:00 +0000"]];
    NSDate* const epoch = [NSDate dateWithString:[NSString stringWithUTF8String:"1970-01-01 02:30:00 +0230"]];
    check(first && epoch && [epoch timeIntervalSince1970] == 0 && [epoch timeIntervalSinceDate:first] == 11644473600.0, "dates read from text");
    check(![NSDate dateWithString:[NSString stringWithUTF8String:"yesterday"]], "what is no date gives none");
    NSCalendarDate* const day = [NSCalendarDate dateWithString:[NSString stringWithUTF8String:"2026-12-31 23:58:07 -0500"]];
    check([day yearOfCommonEra] == 2026 && [day monthOfYear] == 12 && [day dayOfMonth] == 31 && [day dayOfWeek] == 4 && [day hourOfDay] == 23 &&
              [day minuteOfHour] == 58 && [day secondOfMinute] == 7,
          "the parts of a date, in its own time zone");
    NSCalendarDate *const now = [NSCalendarDate calendarDate], *const same = [now dateWithCalendarFormat:nil timeZone:nil];
    check([now yearOfCommonEra] >= 2026 && [same hourOfDay] == [now hourOfDay] && [same secondOfMinute] == [now secondOfMinute], "the time now");
}

// A structure the runtime writes at an address the program gives has the program's layout: eight bytes for a range, not
// sixteen. DiRT 3 cuts a path into its folders with these.
typedef struct { long at, length; } CFRange;
typedef struct { float x, y, w, h; } CGRect;
long CFStringGetLength(const void*);
unsigned char CFStringFindWithOptions(const void*, const void*, CFRange, unsigned long, CFRange*);
const void* CFStringCreateWithSubstring(const void*, const void*, CFRange);
long CFStringCompare(const void*, const void*, unsigned long);
int CGGetDisplaysWithRect(CGRect, uint32_t, uint32_t*, uint32_t*);
uint32_t CGMainDisplayID(void);
static void structures(void)
{
    const void* const path = CFStringCreateWithCString(NULL, "/Library/Preferences/Data", 0x08000100);
    const void* const slash = CFStringCreateWithCString(NULL, "/", 0x08000100);
    struct { long before; CFRange found; long after[4]; } r = {11, {-1, -1}, {21, 22, 23, 24}};
    const CFRange all = {0, CFStringGetLength(path)};
    check(CFStringFindWithOptions(path, slash, all, 4 /* from the end */, &r.found) && r.found.at == 20 && r.found.length == 1, "a range comes back");
    check(r.before == 11 && r.after[0] == 21 && r.after[1] == 22 && r.after[2] == 23 && r.after[3] == 24, "and nothing beside it is written");
    const CFRange last = {r.found.at + 1, all.length - r.found.at - 1};
    const void *const part = CFStringCreateWithSubstring(NULL, path, last), *const data = CFStringCreateWithCString(NULL, "Data", 0x08000100);
    check(part && CFStringCompare(part, data, 0) == 0, "the last part of the path");
    check(!CFStringFindWithOptions(data, slash, (CFRange){0, 4}, 4, &r.found) && CFStringFindWithOptions(path, slash, all, 0, NULL), "nothing found; no range asked for");
    CFRelease(part), CFRelease(data), CFRelease(slash), CFRelease(path);
    uint32_t display[2] = {0, 77}, count = 0;
    check(CGGetDisplaysWithRect((CGRect){0, 0, 10, 10}, 1, display, &count) == 0 && count == 1 && display[0] == CGMainDisplayID() && display[1] == 77, "a rectangle by value");
}

int main(int argc, char** argv, char** envp)
{
    NSAutoreleasePool* const pool = [[NSAutoreleasePool alloc] init];
    frameworks();
    files();
    dates();
    structures();
    check(a_variable_nobody_has[0] == 0 && a_variable_nobody_has[3] == 0, "a variable nobody has reads as nothing");
    const void* const keyboard = TISCopyCurrentKeyboardLayoutInputSource();
    check(keyboard && kTISPropertyUnicodeKeyLayoutData && TISGetInputSourceProperty(keyboard, kTISPropertyUnicodeKeyLayoutData), "the keyboard's data by its constant");
    OSMemoryBarrier();
    NSDisableScreenUpdates();
    NSEnableScreenUpdates();
    CGRestorePermanentDisplayConfiguration();
    check(1, "functions that take nothing and answer nothing");
    [pool drain];
    done();
    if (!g_failed) ExitToShell();
    puts("FAIL ExitToShell came back");
    return 1;
}
