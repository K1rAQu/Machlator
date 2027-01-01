// A window with OpenGL the way SDL and small games make it: the application object, a window and a view of classes of its own,
// NSOpenGLContext, events posted and fetched, a delegate, a timer and -run; and the size of the picture. In an i386 program
// rectangles, points and sizes are floats and doubles on the other side.
#if defined(__i386__)
#include "../programs32/mac32.h"
#define finish done
typedef signed char BOOL;
typedef unsigned NSUInteger;
typedef int NSInteger;
typedef float CGFloat;
#else
#include "bench.h"
typedef __typeof__(__objc_yes) BOOL;
typedef unsigned long NSUInteger;
typedef long NSInteger;
typedef double CGFloat;
#endif
typedef struct { CGFloat x, y; } NSPoint;
typedef struct { CGFloat width, height; } NSSize;
typedef struct { NSPoint origin; NSSize size; } NSRect;
#define nil ((id)0)
@class NSString, NSArray, NSDate, NSEvent, NSWindow, NSView, NSScreen;
@interface NSObject {
    Class isa;
}
+ (id)alloc;
+ (id)new;
- (id)init;
- (id)autorelease;
- (void)release;
- (BOOL)isKindOfClass:(Class)c;
@end
@interface NSString : NSObject
- (const char*)UTF8String;
- (BOOL)isEqualToString:(NSString*)s;
@end
#if defined(__i386__)
@interface NSConstantString : NSString {
    const char* text;
    unsigned int length;
}
@end
#endif
extern void* __CFConstantStringClassReference[];
@interface NSArray : NSObject
- (NSUInteger)count;
- (id)objectAtIndex:(NSUInteger)i;
@end
@interface NSDate : NSObject
+ (id)distantPast;
+ (id)dateWithTimeIntervalSinceNow:(double)s;
@end
@interface NSAutoreleasePool : NSObject
- (void)drain;
@end
@interface NSScreen : NSObject
+ (NSScreen*)mainScreen;
+ (NSArray*)screens;
- (NSRect)frame;
@end
@interface NSResponder : NSObject
- (void)setNextResponder:(NSResponder*)r;
- (NSResponder*)nextResponder;
@end
@interface NSView : NSResponder
- (id)initWithFrame:(NSRect)r;
- (NSRect)frame;
- (NSRect)bounds;
- (NSWindow*)window;
- (void)setFrameSize:(NSSize)s;
- (void)setFrame:(NSRect)r;
@end
@interface NSWindow : NSResponder
- (id)initWithContentRect:(NSRect)r styleMask:(NSUInteger)m backing:(NSUInteger)b defer:(BOOL)d;
- (void)setTitle:(NSString*)s;
- (NSString*)title;
- (void)setContentView:(NSView*)v;
- (NSView*)contentView;
- (void)setDelegate:(id)d;
- (void)makeKeyAndOrderFront:(id)s;
- (NSRect)contentRectForFrameRect:(NSRect)r;
- (NSRect)frame;
- (void)setContentSize:(NSSize)s;
- (void*)windowRef;
- (void)useOptimizedDrawing:(BOOL)d;
- (void)close;
@end
@interface NSEvent : NSObject
+ (NSEvent*)otherEventWithType:(NSUInteger)t location:(NSPoint)p modifierFlags:(NSUInteger)f timestamp:(double)s windowNumber:(NSInteger)w
                       context:(id)c subtype:(short)u data1:(NSInteger)a data2:(NSInteger)b;
- (NSUInteger)type;
- (short)subtype;
- (NSInteger)data1;
- (NSInteger)data2;
- (NSPoint)locationInWindow;
- (double)timestamp;
@end
@interface NSApplication : NSResponder
+ (NSApplication*)sharedApplication;
- (void)setDelegate:(id)d;
- (void)postEvent:(NSEvent*)e atStart:(BOOL)s;
- (NSEvent*)nextEventMatchingMask:(NSUInteger)m untilDate:(NSDate*)d inMode:(NSString*)o dequeue:(BOOL)q;
- (void)sendEvent:(NSEvent*)e;
- (void)run;
- (void)stop:(id)s;
- (BOOL)isRunning;
@end
@interface NSTimer : NSObject
+ (id)scheduledTimerWithTimeInterval:(double)s target:(id)t selector:(SEL)a userInfo:(id)i repeats:(BOOL)r;
- (void)invalidate;
- (id)userInfo;
@end
@interface NSOpenGLPixelFormat : NSObject
- (id)initWithAttributes:(const uint32_t*)a;
- (void)getValues:(int*)v forAttribute:(uint32_t)a forVirtualScreen:(int)s;
@end
@interface NSOpenGLContext : NSObject
- (id)initWithFormat:(NSOpenGLPixelFormat*)f shareContext:(NSOpenGLContext*)c;
- (void)setView:(NSView*)v;
- (NSView*)view;
- (void)makeCurrentContext;
- (void)setValues:(const int*)v forParameter:(uint32_t)p;
- (void)getValues:(int*)v forParameter:(uint32_t)p;
- (void)update;
- (void)flushBuffer;
- (void)clearDrawable;
+ (NSOpenGLContext*)currentContext;
+ (void)clearCurrentContext;
@end
extern NSApplication* NSApp;
extern NSString* const NSDefaultRunLoopMode;
void glClearColor(float, float, float, float);
void glClear(uint32_t);
void glViewport(int, int, int, int);
uint32_t glGetError(void);

static int g_launched, g_ticks, g_own_events, g_sizes, g_resized;
static NSRect rect(CGFloat x, CGFloat y, CGFloat w, CGFloat h)
{
    NSRect r = {{x, y}, {w, h}};
    return r;
}

@interface GameWindow : NSWindow {
    int magic;
}
- (int)magic;
@end
@implementation GameWindow
- (id)initWithContentRect:(NSRect)r styleMask:(NSUInteger)m backing:(NSUInteger)b defer:(BOOL)d
{
    self = [super initWithContentRect:r styleMask:m backing:b defer:d];
    if (self) magic = (int)r.size.width;
    return self;
}
- (int)magic
{
    return magic;
}
- (BOOL)canBecomeKeyWindow
{
    return 1;
}
@end

@interface GameView : NSView
@end
@implementation GameView
- (void)setFrameSize:(NSSize)s
{
    if (s.width == 640 && s.height == 360) g_sizes++;
    [super setFrameSize:s];
}
- (BOOL)acceptsFirstResponder
{
    return 1;
}
@end

// SDL 2's way to hear of the mouse: a responder of its own behind the view, which is no view and no window.
@interface Listener : NSResponder {
    int heard;
}
- (int)heard;
@end
@implementation Listener
- (void)mouseMoved:(NSEvent*)e
{
    heard++;
}
- (int)heard
{
    return heard;
}
@end

@interface Game : NSObject
@end
@implementation Game
- (void)applicationDidFinishLaunching:(id)note
{
    g_launched++;
}
- (void)windowDidResize:(id)note
{
    g_resized++;
}
- (void)tick:(NSTimer*)timer
{
    if ([[timer userInfo] isEqualToString:@"tick"] && [NSApp isRunning]) g_ticks++;
    if (g_ticks == 3) {
        [timer invalidate];
        [NSApp stop:nil];
    }
}
@end

// A game that draws into a part of its window, and the events between its frames.
static void frames(NSOpenGLContext* gl, int n, int wide, int high, int each)
{
    for (int i = 0; i < n; i++) {
        if (each || i == 0) glViewport(0, 0, wide, high);
        glClear(0x4000);
        [gl flushBuffer];
        NSEvent* e = [NSApp nextEventMatchingMask:0xffffffffu untilDate:[NSDate distantPast] inMode:NSDefaultRunLoopMode dequeue:1];
        if (e) [NSApp sendEvent:e];
    }
}
static int is(NSRect r, CGFloat wide, CGFloat high)
{
    return r.origin.x == 0 && r.origin.y == 0 && r.size.width == wide && r.size.height == high;
}

int main(int argc, char** argv, char** envp)
{
    NSAutoreleasePool* pool = [[NSAutoreleasePool alloc] init];
    NSApplication* app = [NSApplication sharedApplication];
    check(app && app == NSApp, "the application and the variable that holds it");
    id game = [Game new];
    [app setDelegate:game];
    NSRect screen = [[NSScreen mainScreen] frame];
    check(screen.size.width >= 320 && screen.size.height >= 200 && screen.origin.x == 0 && [[NSScreen screens] count] >= 1, "a screen with its size");

    GameWindow* window = [[GameWindow alloc] initWithContentRect:rect(10, 20, 800, 450) styleMask:15 backing:2 defer:0];
    check(window && [window magic] == 800, "a window of the program's own class");
    [window setTitle:@"a small game"];
    check([[window title] isEqualToString:@"a small game"], "its title");
    GameView* view = [[GameView alloc] initWithFrame:rect(0, 0, 800, 450)];
    [window setContentView:view];
    [window useOptimizedDrawing:1];
    check([window windowRef] != NULL, "Carbon's name for it");
    [window setDelegate:game];
    [window makeKeyAndOrderFront:nil];
    check([window contentView] == view && [view window] == window, "a view in it");
    Listener* listener = [Listener new];
    [view setNextResponder:listener];
    [listener setNextResponder:nil];
    [listener mouseMoved:nil];
    check(listener && [listener heard] == 1 && [view nextResponder] == listener && ![listener nextResponder] && [view isKindOfClass:[NSResponder class]] &&
              [window isKindOfClass:[NSResponder class]] && [app isKindOfClass:[NSResponder class]],
          "a responder of the program's own");
    [view setFrameSize:rect(0, 0, 640, 360).size];
    NSRect f = [view frame];
    check(g_sizes == 1, "its own -setFrameSize: gets the floats");
    // a view is as large as the screen in this runtime, whatever the program asks for
    check(f.size.width == screen.size.width && f.size.height == screen.size.height && [view bounds].size.width == f.size.width, "and a rectangle comes back");

    const uint32_t wanted[] = {5, 8, 24, 11, 8, 12, 24, 73, 0};  // double buffer, colour, alpha, depth, accelerated
    NSOpenGLPixelFormat* format = [[NSOpenGLPixelFormat alloc] initWithAttributes:wanted];
    int depth = 0, interval = 1, back = -1;
    [format getValues:&depth forAttribute:12 forVirtualScreen:0];
    check(format && depth >= 16, "a pixel format");
    NSOpenGLContext* gl = [[NSOpenGLContext alloc] initWithFormat:format shareContext:nil];
    [gl setView:view];
    [gl makeCurrentContext];
    [gl setValues:&interval forParameter:222];
    [gl getValues:&back forParameter:222];
    check(gl && [NSOpenGLContext currentContext] == gl && [gl view] == view && back == 1, "its context, current and on the view");
    for (int i = 0; i < 3; i++) {
        glViewport(0, 0, 640, 360);
        glClearColor(0.25f * (float)i, 0, 0, 1);
        glClear(0x4000);
        [gl flushBuffer];
    }
    check(glGetError() == 0, "three frames");

    // The window is the screen here. A game that asks for another size and draws just that, without a look at what it has, is told
    // of a screen of that size; one that draws more later gets its own back.
    const CGFloat wide = screen.size.width, high = screen.size.height;
    frames(gl, 130, (int)wide, (int)high, 1);
    check(is([view bounds], wide, high) && is([[NSScreen mainScreen] frame], wide, high), "a game that fills the screen keeps it");
    frames(gl, 130, 700, 400, 1);
    check(is([view bounds], wide, high), "and one that draws a size it never asked for");
    const int told = g_resized;
    frames(gl, 130, 800, 450, 1);
    check(is([view bounds], 800, 450) && is([window frame], 800, 450) && is([[NSScreen mainScreen] frame], 800, 450) && g_resized > told,
          "one that draws only the size it asked for has a screen of that size");
    frames(gl, 130, 800, 450, 1);
    check(is([view bounds], 800, 450), "which stays");
    frames(gl, 10, (int)wide, (int)high, 1);
    check(is([view bounds], wide, high) && is([[NSScreen mainScreen] frame], wide, high), "the screen's own size is back when it draws more");
    [window setContentSize:rect(0, 0, 1024, 768).size];
    check(is([view bounds], wide, high), "another size asked for does not change the window by itself");
    frames(gl, 130, 1024, 768, 0);
    check(is([view bounds], 1024, 768) && glGetError() == 0, "it does when it is drawn, with a viewport set once");
    frames(gl, 10, (int)wide, (int)high, 0);
    check(is([view bounds], wide, high), "and back");

    NSEvent* e;
    while ((e = [app nextEventMatchingMask:0xffffffffu untilDate:[NSDate distantPast] inMode:NSDefaultRunLoopMode dequeue:1])) [app sendEvent:e];
    NSPoint at = {12.5f, 34.25f};
    [app postEvent:[NSEvent otherEventWithType:15 location:at modifierFlags:0 timestamp:1234567.0625 windowNumber:0 context:nil subtype:77 data1:-5
                                         data2:0x7fffffff]
           atStart:0];
    e = [app nextEventMatchingMask:0xffffffffu untilDate:[NSDate dateWithTimeIntervalSinceNow:1] inMode:NSDefaultRunLoopMode dequeue:1];
    check(e && [e type] == 15 && [e subtype] == 77 && [e data1] == -5 && [e data2] == 0x7fffffff, "an event with its numbers");
    check([e locationInWindow].x == 12.5f && [e locationInWindow].y == 34.25f && [e timestamp] == 1234567.0625, "its place and time");

    [NSTimer scheduledTimerWithTimeInterval:0.01 target:game selector:@selector(tick:) userInfo:@"tick" repeats:1];
    [app run];
    check(g_launched == 1 && g_ticks == 3 && ![app isRunning], "-run with a delegate and a timer");
    [NSOpenGLContext clearCurrentContext];
    [gl clearDrawable];
    [gl release];
    [window close];
    [pool drain];
    return finish();
}
