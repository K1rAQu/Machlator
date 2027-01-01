// An i386 program that starts as Unity's player does: main calls NSApplicationMain and names its delegate nowhere. On a Mac the
// main nib makes the delegate; the runtime finds its class among those of the program. Without one the program waited for ever
// with no picture (99 Levels To Hell, Hunger Dungeon, Pankapu, up to 0.6.92).
#include "mac32.h"

typedef signed char BOOL;
#define nil ((id)0)
@interface NSObject {
    Class isa;
}
+ (id)alloc;
+ (id)new;
- (id)init;
@end
@interface NSApplication : NSObject
+ (NSApplication*)sharedApplication;
- (id)delegate;
- (BOOL)isRunning;
- (void)stop:(id)s;
@end
@interface NSTableView : NSObject
@end
extern NSApplication* NSApp;
int NSApplicationMain(int argc, const char** argv);

static int g_made, g_will, g_did;

@interface PlayerDelegate : NSObject {
    int magic;
}
@end
@implementation PlayerDelegate
- (id)init
{
    self = [super init];
    if (self) magic = 4711;
    g_made++;
    return self;
}
- (void)applicationWillFinishLaunching:(id)note
{
    g_will++;
    check(magic == 4711, "the delegate was made with the program's own -init");
}
- (void)applicationDidFinishLaunching:(id)note
{
    g_did++;
    check(magic == 4711 && [NSApp delegate] == self, "the application has it");
    [NSApp stop:nil];
}
@end
// A class of the program that has nothing to do with the start.
@interface Helper : NSObject
@end
@implementation Helper
- (void)applicationDidBecomeActive:(id)note
{
}
@end

// Unity's window for the resolution has a list of its own class.
@interface ScreenTable : NSTableView
@end
@implementation ScreenTable
- (int)rows
{
    return 3;
}
@end

int main(int argc, char** argv, char** envp)
{
    check([[ScreenTable alloc] rows] == 3, "a class of the program's own over NSTableView");
    NSApplicationMain(argc, (const char**)argv);
    check(g_made == 1 && g_will == 1 && g_did == 1, "one delegate, told once that the program has started");
    check(![NSApp isRunning], "and -stop: ends it");
    return done();
}
