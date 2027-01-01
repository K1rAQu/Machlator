// Objective-C 1 in an i386 program: its classes are the compiler's old structures in the __OBJC segment, with instance
// variables at fixed places. Messages in both directions, structures and floating-point numbers of both sizes, strings,
// collections, a category on a class of the system, @try, blocks' absence and a delegate the runtime calls.
#include "mac32.h"

typedef signed char BOOL;
typedef int NSInteger;
typedef unsigned NSUInteger;
typedef float CGFloat;
typedef double NSTimeInterval;
typedef struct { CGFloat x, y; } NSPoint;
typedef struct { CGFloat width, height; } NSSize;
typedef struct { NSPoint origin; NSSize size; } NSRect;
typedef struct { NSUInteger location, length; } NSRange;
#define YES ((BOOL)1)
#define NO ((BOOL)0)
#define nil ((id)0)

@class NSString, NSArray, NSDictionary;
@interface NSObject {
    Class isa;
}
+ (id)alloc;
+ (Class)class;
+ (BOOL)instancesRespondToSelector:(SEL)s;
- (id)init;
- (id)retain;
- (void)release;
- (id)autorelease;
- (NSUInteger)retainCount;
- (void)dealloc;
- (BOOL)isKindOfClass:(Class)c;
- (BOOL)respondsToSelector:(SEL)s;
- (BOOL)isEqual:(id)o;
- (NSUInteger)hash;
- (NSString*)description;
- (id)performSelector:(SEL)s withObject:(id)o;
@end
@interface NSString : NSObject
+ (id)stringWithFormat:(NSString*)f, ...;
+ (id)stringWithUTF8String:(const char*)s;
- (id)initWithFormat:(NSString*)f, ...;
- (NSUInteger)length;
- (unsigned short)characterAtIndex:(NSUInteger)i;
- (const char*)UTF8String;
- (BOOL)isEqualToString:(NSString*)s;
- (NSRange)rangeOfString:(NSString*)s;
- (NSString*)substringWithRange:(NSRange)r;
- (NSString*)stringByAppendingString:(NSString*)s;
- (NSArray*)componentsSeparatedByString:(NSString*)s;
- (int)intValue;
- (float)floatValue;
- (double)doubleValue;
- (long long)longLongValue;
@end
@interface NSArray : NSObject
+ (id)arrayWithObjects:(id)first, ...;
+ (id)arrayWithObjects:(const id*)list count:(NSUInteger)n;
- (NSUInteger)count;
- (id)objectAtIndex:(NSUInteger)i;
- (NSUInteger)indexOfObject:(id)o;
- (NSString*)componentsJoinedByString:(NSString*)s;
- (NSArray*)sortedArrayUsingFunction:(NSInteger (*)(id, id, void*))f context:(void*)c;
- (void)makeObjectsPerformSelector:(SEL)s;
@end
@interface NSMutableArray : NSArray
+ (id)array;
- (void)addObject:(id)o;
- (void)removeObjectAtIndex:(NSUInteger)i;
@end
@interface NSDictionary : NSObject
+ (id)dictionaryWithObjectsAndKeys:(id)first, ...;
- (NSUInteger)count;
- (id)objectForKey:(id)k;
@end
@interface NSNumber : NSObject
+ (id)numberWithInt:(int)v;
+ (id)numberWithLongLong:(long long)v;
+ (id)numberWithFloat:(float)v;
+ (id)numberWithDouble:(double)v;
- (int)intValue;
- (long long)longLongValue;
- (float)floatValue;
- (double)doubleValue;
@end
@interface NSValue : NSObject
+ (id)valueWithRect:(NSRect)r;
- (NSRect)rectValue;
@end
@interface NSData : NSObject
+ (id)dataWithBytes:(const void*)p length:(NSUInteger)n;
- (const void*)bytes;
- (NSUInteger)length;
@end
@interface NSDate : NSObject
+ (id)dateWithTimeIntervalSince1970:(NSTimeInterval)t;
- (NSTimeInterval)timeIntervalSince1970;
@end
@interface NSNotificationCenter : NSObject
+ (id)defaultCenter;
- (void)addObserver:(id)o selector:(SEL)s name:(NSString*)n object:(id)from;
- (void)postNotificationName:(NSString*)n object:(id)from;
- (void)removeObserver:(id)o;
@end
@interface NSNotification : NSObject
- (NSString*)name;
- (id)object;
@end
@interface NSAutoreleasePool : NSObject
@end
void NSLog(NSString*, ...);
NSString* NSStringFromClass(Class);
Class NSClassFromString(NSString*);
SEL NSSelectorFromString(NSString*);

static int g_deallocated, g_initialized, g_loaded, g_ticks;

@interface Shape : NSObject {
    NSString* name;
    int corners;
    double weight;
    NSRect frame;
}
+ (id)shapeNamed:(NSString*)n corners:(int)c;
- (id)initWithName:(NSString*)n corners:(int)c;
- (NSString*)name;
- (int)corners;
- (void)setFrame:(NSRect)r;
- (NSRect)frame;
- (double)weight;
- (long long)big:(long long)v;
@end
@implementation Shape
+ (void)load { g_loaded++; }
+ (void)initialize { g_initialized++; }
+ (id)shapeNamed:(NSString*)n corners:(int)c { return [[[self alloc] initWithName:n corners:c] autorelease]; }
- (id)initWithName:(NSString*)n corners:(int)c
{
    self = [super init];
    if (self) {
        name = [n retain];
        corners = c;
        weight = 2.5;
    }
    return self;
}
- (void)dealloc
{
    [name release];
    g_deallocated++;
    [super dealloc];
}
- (NSString*)name { return name; }
- (int)corners { return corners; }
- (void)setFrame:(NSRect)r { frame = r; }
- (NSRect)frame { return frame; }
- (double)weight { return weight; }
- (long long)big:(long long)v { return v * corners; }
- (NSString*)description { return [NSString stringWithFormat:@"<%@ with %d corners>", name, corners]; }
- (BOOL)isEqual:(id)o { return [o isKindOfClass:[Shape class]] && [o corners] == corners; }
- (NSUInteger)hash { return corners; }
- (void)tick:(NSNotification*)n { g_ticks += [[n name] isEqualToString:@"Tick"] && [n object] == self ? 1 : 100; }
- (void)grow { corners++; }
@end

@interface Square : Shape
@end
@implementation Square
- (int)corners { return [super corners] * 10; }
@end

@interface NSString (Machlator32)
- (NSString*)shouted;
@end
@implementation NSString (Machlator32)
- (NSString*)shouted { return [self stringByAppendingString:@"!"]; }
@end

static NSInteger by_length(id a, id b, void* context)
{
    ++*(int*)context;
    return (NSInteger)[a length] - (NSInteger)[b length];
}

// 64 methods and 16 classes that inherit them: a thousand messages nobody sent before, from four threads at once
#define M(i) - (int)m##i { return i; }
#define M8(i) M(i##0) M(i##1) M(i##2) M(i##3) M(i##4) M(i##5) M(i##6) M(i##7)
@interface Many : NSObject
@end
@implementation Many
M8(1) M8(2) M8(3) M8(4) M8(5) M8(6) M8(7) M8(8)
@end
#define S(i) @interface S##i : Many @end @implementation S##i @end
S(0) S(1) S(2) S(3) S(4) S(5) S(6) S(7) S(8) S(9) S(10) S(11) S(12) S(13) S(14) S(15)
int pthread_create(void**, const void*, void* (*)(void*), void*);
int pthread_join(void*, void**);
SEL sel_registerName(const char*);
id objc_getClass(const char*);
id objc_msgSend(id, SEL, ...);
static volatile int g_ready;

static void* sends(void* wrong)
{
    NSAutoreleasePool* pool = [[NSAutoreleasePool alloc] init];
    SEL s[64];
    id o[16];
    char name[16];
    int i, k;
    for (i = 0; i < 64; i++) {
        snprintf(name, sizeof name, "m%d%d", i / 8 + 1, i % 8);
        s[i] = sel_registerName(name);
    }
    for (k = 0; k < 16; k++) {
        snprintf(name, sizeof name, "S%d", k);
        o[k] = [[objc_getClass(name) alloc] init];
    }
    __sync_fetch_and_add(&g_ready, 1);
    while (g_ready < 4);
    for (i = 0; i < 64; i++)
        for (k = 0; k < 16; k++)
            if (((int (*)(id, SEL))objc_msgSend)(o[k], s[i]) != (i / 8 + 1) * 10 + i % 8 || ![o[k] respondsToSelector:s[i]])
                ++*(int*)wrong;
    for (k = 0; k < 16; k++)
        [o[k] release];
    [pool release];
    return 0;
}

static void throws(id what) { @throw what; }
static NSInteger gives_up(id a, id b, void* c)
{
    throws([[[Shape alloc] init] autorelease]);
    return 0;
}

int main(int argc, char** argv, char** envp)
{
    NSAutoreleasePool* pool = [[NSAutoreleasePool alloc] init];
    check(pool != nil, "an autorelease pool");

    // strings
    NSString* hello = @"Hello";
    check([hello length] == 5 && [hello characterAtIndex:1] == 'e' && !strcmp([hello UTF8String], "Hello"), "a constant string");
    NSString* made = [NSString stringWithFormat:@"%@ %d %.2f %lld %s", hello, 42, 1.5, 1234567890123LL, "text"];
    check([made isEqualToString:@"Hello 42 1.50 1234567890123 text"], "stringWithFormat:");
    const NSRange found = [made rangeOfString:@"42"];
    check(found.location == 6 && found.length == 2 && [[made substringWithRange:found] intValue] == 42, "ranges");
    check([made rangeOfString:@"absent"].location == 0x7fffffff, "NSNotFound");
    check([@"2.25" floatValue] == 2.25f && [@"-0.5" doubleValue] == -0.5 && [@"5000000000" longLongValue] == 5000000000LL,
          "numbers out of strings");
    NSString* own = [[NSString alloc] initWithFormat:@"%c%05d", 'x', 7];
    check([own isEqualToString:@"x00007"] && [own retainCount] >= 1, "initWithFormat:");
    [own release];

    // numbers and structures
    check([[NSNumber numberWithInt:-3] intValue] == -3 && [[NSNumber numberWithLongLong:1LL << 40] longLongValue] == 1LL << 40 &&
              [[NSNumber numberWithFloat:0.25f] floatValue] == 0.25f && [[NSNumber numberWithDouble:1e100] doubleValue] == 1e100,
          "numbers");
    const NSRect r = {{1.5f, 2.5f}, {640, 480}};
    const NSRect back = [[NSValue valueWithRect:r] rectValue];
    check(back.origin.x == 1.5f && back.origin.y == 2.5f && back.size.width == 640 && back.size.height == 480, "a rectangle there and back");
    check([[NSDate dateWithTimeIntervalSince1970:1e9 + 0.5] timeIntervalSince1970] == 1e9 + 0.5, "a time interval stays a double");

    // collections
    NSArray* words = [NSArray arrayWithObjects:@"three", @"one", @"fourteen", nil];
    check([words count] == 3 && [[words objectAtIndex:2] isEqualToString:@"fourteen"], "arrayWithObjects:");
    check([[words componentsJoinedByString:@"-"] isEqualToString:@"three-one-fourteen"], "a joined array");
    int compared = 0;
    NSArray* sorted = [words sortedArrayUsingFunction:by_length context:&compared];
    check([[sorted componentsJoinedByString:@" "] isEqualToString:@"one three fourteen"] && compared >= 2, "sorted by a function of the program");
    const id two[2] = {hello, made};
    check([[NSArray arrayWithObjects:two count:2] objectAtIndex:1] == made, "an array out of the program's memory");
    NSDictionary* d = [NSDictionary dictionaryWithObjectsAndKeys:@"1", @"one", @"2", @"two", nil];
    check([d count] == 2 && [[d objectForKey:@"two"] isEqualToString:@"2"] && [d objectForKey:@"three"] == nil, "a dictionary");
    NSData* data = [NSData dataWithBytes:"\1\2\0\3" length:4];
    check([data length] == 4 && ((const unsigned char*)[data bytes])[3] == 3, "bytes of a data object");

    // the program's own classes
    check(g_loaded == 1 && g_initialized == 0, "+load");
    Shape* s = [[Shape alloc] initWithName:@"triangle" corners:3];
    check(g_initialized >= 1 && [s corners] == 3 && [s weight] == 2.5 && [[s name] isEqualToString:@"triangle"], "an object with instance variables");
    [s setFrame:r];
    check([s frame].size.width == 640 && [s big:5000000000LL] == 15000000000LL, "structures and 64-bit numbers of its methods");
    check([[NSString stringWithFormat:@"%@", s] isEqualToString:@"<triangle with 3 corners>"], "-description called by the runtime");
    Shape* q = [Square shapeNamed:@"square" corners:4];
    check([q corners] == 40 && [q isKindOfClass:[Shape class]] && [q respondsToSelector:@selector(big:)] &&
              ![q respondsToSelector:@selector(objectAtIndex:)], "a subclass and its super");
    NSMutableArray* shapes = [NSMutableArray array];
    [shapes addObject:s];
    [shapes addObject:q];
    check([shapes count] == 2 && [shapes objectAtIndex:0] == s && [shapes indexOfObject:q] == 1 &&
              [s isEqual:[Shape shapeNamed:@"other" corners:3]], "its objects in a collection");
    [shapes makeObjectsPerformSelector:@selector(grow)];
    check([s corners] == 4 && [q corners] == 50, "makeObjectsPerformSelector:");
    [[NSNotificationCenter defaultCenter] addObserver:s selector:@selector(tick:) name:@"Tick" object:nil];
    [[NSNotificationCenter defaultCenter] postNotificationName:@"Tick" object:s];
    [[NSNotificationCenter defaultCenter] removeObserver:s];
    check(g_ticks == 1, "a notification");
    check([[@"loud" shouted] isEqualToString:@"loud!"], "a category on a class of the system");
    check(NSClassFromString(@"Square") == [Square class] && [NSStringFromClass([Shape class]) isEqualToString:@"Shape"] &&
              NSSelectorFromString(@"corners") == @selector(corners), "classes and selectors by name");
    check([nil length] == 0 && [(id)nil doubleValue] == 0.0, "messages to nil");
    void* threads[4];
    int wrong[4] = {0, 0, 0, 0};
    for (int i = 0; i < 4; i++) pthread_create(&threads[i], 0, sends, &wrong[i]);
    for (int i = 0; i < 4; i++) pthread_join(threads[i], 0);
    check(wrong[0] + wrong[1] + wrong[2] + wrong[3] == 0, "messages from four threads at once");

    // exceptions of the old kind
    int caught = 0, finally = 0;
    @try {
        @try {
            throws(s);
        } @catch (NSString* wrong) {
            caught = 100;
        } @finally {
            finally++;
        }
    } @catch (Shape* e) {
        caught += e == s ? 1 : 50;
    }
    check(caught == 1 && finally == 1, "@try, @catch and @finally");
    for (int i = 0; i < 100; i++) {
        @try {
            [words sortedArrayUsingFunction:gives_up context:NULL];
        } @catch (Shape* e) {
            caught++;
        }
    }
    check(caught == 101, "@throw out of a function the runtime called");

    g_deallocated = 0;
    [s release];
    check(g_deallocated == 0, "an array holds its objects");
    [pool release];
    check(g_deallocated == 103, "objects go with the pool, the hundred that were thrown as well");
    NSLog(@"%@ %d", @"from the 32-bit program", 32);
    return done();
}
