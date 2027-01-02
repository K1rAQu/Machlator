// Another bundle on the disk, in each of the forms one may have. Chromium inside Planetary Annihilation looks for its data in
// the folder "Resources" of its framework, and ended when nothing was found there (2027-01-01).
#include "bench.h"
typedef signed char BOOL;
#define nil ((id)0)
@class NSString;
__attribute__((objc_root_class)) @interface NSObject { Class isa; }
+ (id)alloc; + (id)new;
- (void)release;
@end
@interface NSAutoreleasePool : NSObject
@end
@interface NSString : NSObject
+ (id)stringWithUTF8String:(const char*)s;
- (const char*)UTF8String;
@end
@interface NSBundle : NSObject
+ (id)bundleWithPath:(NSString*)p;
- (NSString*)resourcePath; - (NSString*)executablePath; - (NSString*)bundlePath; - (NSString*)bundleIdentifier;
- (NSString*)pathForResource:(NSString*)n ofType:(NSString*)t;
@end
int mkdir(const char*, unsigned short);
int getpid(void);
typedef struct FILE FILE;
FILE* fopen(const char*, const char*);
int fclose(FILE*);
int fputs(const char*, FILE*);

static char g_top[80];
static NSString* text(const char* s) { return [NSString stringWithUTF8String:s]; }
static const char* in(const char* rest)
{
    static char s_all[4][300];
    static int s_at;
    char* const now = s_all[s_at++ & 3];
    snprintf(now, sizeof s_all[0], "%s%s", g_top, rest);
    return now;
}
static int is(NSString* s, const char* rest) { return s != nil && !strcmp([s UTF8String], in(rest)); }
static void put(const char* rest, const char* what)
{
    FILE* const f = fopen(in(rest), "w");
    if (f) fputs(what, f), fclose(f);
}
static void folder(const char* rest) { mkdir(in(rest), 0755); }

static const char kInfo[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><plist version=\"1.0\"><dict><key>CFBundleIdentifier</key><string>org.bench.%s</string>"
                            "<key>CFBundleExecutable</key><string>Program</string></dict></plist>";
static void info(const char* rest, const char* name)
{
    char all[400];
    snprintf(all, sizeof all, kInfo, name);
    put(rest, all);
}
static void look(const char* where, const char* resources, const char* program, const char* name)
{
    NSBundle* const b = [NSBundle bundleWithPath:text(in(where))];
    char file[200], named[60], what[120];
    snprintf(file, sizeof file, "%s/data.dat", resources);
    snprintf(named, sizeof named, "org.bench.%s", name);
    snprintf(what, sizeof what, "%s: its resources", name);
    check(b != nil && is([b bundlePath], where) && is([b resourcePath], resources) && is([b pathForResource:text("data.dat") ofType:nil], file) &&
          is([b pathForResource:text("data") ofType:text("dat")], file) && ![b pathForResource:text("none.dat") ofType:nil], what);
    snprintf(what, sizeof what, "%s: its name and program", name);
    check([b bundleIdentifier] != nil && !strcmp([[b bundleIdentifier] UTF8String], named) && is([b executablePath], program), what);
}

int main(void)
{
    NSAutoreleasePool* const pool = [NSAutoreleasePool new];
    snprintf(g_top, sizeof g_top, "/tmp/mlr_bundles_%d", getpid());
    for (const char* const* f = (const char* const[]){"", "/A.app", "/A.app/Contents", "/A.app/Contents/Resources", "/B.framework", "/B.framework/Resources", "/C.framework",
                                                      "/C.framework/Versions", "/C.framework/Versions/A", "/C.framework/Versions/A/Resources", "/D.bundle", nil}; *f; ++f) folder(*f);
    info("/A.app/Contents/Info.plist", "app"), put("/A.app/Contents/Resources/data.dat", "1");
    info("/B.framework/Resources/Info.plist", "framework"), put("/B.framework/Resources/data.dat", "1");
    info("/C.framework/Versions/A/Resources/Info.plist", "versions"), put("/C.framework/Versions/A/Resources/data.dat", "1");
    info("/D.bundle/Info.plist", "flat"), put("/D.bundle/data.dat", "1");
    look("/A.app", "/A.app/Contents/Resources", "/A.app/Contents/MacOS/Program", "app");
    look("/B.framework", "/B.framework/Resources", "/B.framework/Program", "framework");
    look("/C.framework", "/C.framework/Versions/A/Resources", "/C.framework/Versions/A/Program", "versions");
    look("/D.bundle", "/D.bundle", "/D.bundle/Program", "flat");
    [pool release];
    return finish();
}