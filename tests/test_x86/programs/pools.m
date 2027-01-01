// What a program without ARC is handed at +0 goes with its autorelease pool, what it holds or has put into a container
// stays, and what a "Create" or "Copy" function gives is its own (objc::set_pool_rules). Deus Ex had 3 million strings
// alive after ten minutes, Lies of P made 16000 a minute, and nearly every other game some.
#include "bench.h"
#define nil ((id)0)
#define YES ((BOOL)1)
#define NO ((BOOL)0)
typedef signed char BOOL;
typedef struct { size_t at, length; } NSRange;
typedef struct { long at, length; } CFRange;
@class NSString;
__attribute__((objc_root_class)) @interface NSObject { Class isa; }
+ (id)alloc; + (id)new; - (id)init; - (id)retain; - (void)release; - (id)autorelease; - (id)copy; - (id)mutableCopy;
- (NSString*)description; - (BOOL)isEqual:(id)o; + (Class)class;
// Text.
+ (id)stringWithUTF8String:(const char*)s; + (id)stringWithFormat:(NSString*)f, ...; + (id)stringWithString:(NSString*)s; + (id)string;
+ (id)stringWithCString:(const char*)s encoding:(size_t)e;
+ (id)stringWithCharacters:(const unsigned short*)s length:(size_t)n;
- (id)initWithUTF8String:(const char*)s; - (id)initWithFormat:(NSString*)f, ...; - (id)initWithData:(id)d encoding:(size_t)e;
- (const char*)UTF8String; - (size_t)length; - (NSString*)stringByAppendingString:(NSString*)s; - (NSString*)stringByAppendingFormat:(NSString*)f, ...;
- (NSString*)substringFromIndex:(size_t)i; - (NSString*)substringToIndex:(size_t)i; - (NSString*)substringWithRange:(NSRange)r;
- (NSString*)lowercaseString; - (NSString*)uppercaseString; - (NSString*)capitalizedString;
- (id)componentsSeparatedByString:(NSString*)s; - (NSString*)componentsJoinedByString:(NSString*)s;
- (NSString*)stringByReplacingOccurrencesOfString:(NSString*)a withString:(NSString*)b;
- (NSString*)stringByTrimmingCharactersInSet:(id)s; + (id)whitespaceCharacterSet; + (id)characterSetWithCharactersInString:(NSString*)s;
- (NSString*)stringByAppendingPathComponent:(NSString*)s; - (NSString*)stringByAppendingPathExtension:(NSString*)s;
- (NSString*)stringByDeletingLastPathComponent; - (NSString*)stringByDeletingPathExtension; - (NSString*)stringByStandardizingPath;
- (NSString*)stringByExpandingTildeInPath; - (id)pathComponents; - (NSString*)lastPathComponent; - (NSString*)pathExtension;
- (id)dataUsingEncoding:(size_t)e; - (BOOL)isEqualToString:(NSString*)s; - (long)integerValue; - (const char*)cStringUsingEncoding:(size_t)e;
- (NSString*)stringByAddingPercentEscapesUsingEncoding:(size_t)e; - (NSString*)stringByRemovingPercentEncoding;
- (void)appendString:(NSString*)s; - (void)appendFormat:(NSString*)f, ...; - (void)setString:(NSString*)s;
- (const char*)fileSystemRepresentation;
// Lists.
+ (id)array; + (id)arrayWithObject:(id)o; + (id)arrayWithObjects:(id)a, ...; + (id)arrayWithArray:(id)a; + (id)arrayWithCapacity:(size_t)n;
+ (id)arrayWithObjects:(const id*)o count:(size_t)n;
- (id)initWithArray:(id)a; - (id)initWithObjects:(id)a, ...; - (id)initWithCapacity:(size_t)n;
- (size_t)count; - (id)objectAtIndex:(size_t)i; - (id)lastObject; - (id)firstObject; - (void)addObject:(id)o; - (void)removeObjectAtIndex:(size_t)i;
- (void)replaceObjectAtIndex:(size_t)i withObject:(id)o; - (void)insertObject:(id)o atIndex:(size_t)i; - (void)addObjectsFromArray:(id)a;
- (void)removeAllObjects; - (id)arrayByAddingObject:(id)o; - (id)subarrayWithRange:(NSRange)r; - (id)sortedArrayUsingSelector:(SEL)s;
- (long)compare:(id)o; - (id)objectEnumerator; - (id)reverseObjectEnumerator; - (id)nextObject; - (id)allObjects; - (size_t)indexOfObject:(id)o;
+ (id)dictionary; + (id)dictionaryWithObject:(id)o forKey:(id)k; + (id)dictionaryWithObjectsAndKeys:(id)o, ...; + (id)dictionaryWithCapacity:(size_t)n;
+ (id)dictionaryWithDictionary:(id)d; + (id)dictionaryWithObjects:(const id*)o forKeys:(const id*)k count:(size_t)n;
- (id)initWithObjectsAndKeys:(id)o, ...; - (id)initWithDictionary:(id)d;
- (id)objectForKey:(id)k; - (void)setObject:(id)o forKey:(id)k; - (void)removeObjectForKey:(id)k; - (id)allKeys; - (id)allValues; - (id)keyEnumerator;
- (void)addEntriesFromDictionary:(id)d; - (id)valueForKey:(NSString*)k; - (void)setValue:(id)v forKey:(NSString*)k;
+ (id)set; + (id)setWithObject:(id)o; + (id)setWithObjects:(id)o, ...; + (id)setWithArray:(id)a; - (id)anyObject; - (BOOL)containsObject:(id)o;
// Numbers, times, data.
+ (id)numberWithInt:(int)v; + (id)numberWithInteger:(long)v; + (id)numberWithUnsignedInteger:(size_t)v; + (id)numberWithFloat:(float)v;
+ (id)numberWithDouble:(double)v; + (id)numberWithBool:(BOOL)v; + (id)numberWithLongLong:(long long)v; - (NSString*)stringValue; - (int)intValue; - (double)doubleValue;
- (id)initWithInt:(int)v; - (id)initWithDouble:(double)v;
+ (id)valueWithBytes:(const void*)p objCType:(const char*)t; + (id)valueWithPointer:(const void*)p; - (void*)pointerValue;
+ (id)date; + (id)dateWithTimeIntervalSinceNow:(double)s; + (id)dateWithTimeIntervalSince1970:(double)s; - (double)timeIntervalSince1970; - (id)dateByAddingTimeInterval:(double)s;
+ (id)UUID; - (NSString*)UUIDString;
+ (id)data; + (id)dataWithBytes:(const void*)p length:(size_t)n; + (id)dataWithContentsOfFile:(NSString*)f; - (const void*)bytes; - (BOOL)writeToFile:(NSString*)f atomically:(BOOL)a;
// Addresses.
+ (id)fileURLWithPath:(NSString*)s; + (id)URLWithString:(NSString*)s; + (id)URLWithString:(NSString*)s relativeToURL:(id)u; - (id)initWithString:(NSString*)s; - (id)initFileURLWithPath:(NSString*)s;
- (NSString*)absoluteString; - (NSString*)path; - (NSString*)host; - (NSString*)scheme; - (id)URLByAppendingPathComponent:(NSString*)s; - (id)URLByDeletingLastPathComponent;
+ (id)requestWithURL:(id)u; - (id)URL; - (void)setValue:(NSString*)v forHTTPHeaderField:(NSString*)k; - (NSString*)valueForHTTPHeaderField:(NSString*)k; - (void)setHTTPBody:(id)d; - (id)HTTPBody;
// The process and its files.
+ (id)processInfo; - (id)arguments; - (id)environment; - (NSString*)processName; - (NSString*)globallyUniqueString; - (NSString*)hostName; - (NSString*)operatingSystemVersionString;
+ (id)mainBundle; - (NSString*)bundlePath; - (NSString*)resourcePath; - (NSString*)bundleIdentifier; - (NSString*)executablePath; - (id)bundleURL; - (id)infoDictionary; - (id)objectForInfoDictionaryKey:(NSString*)k;
- (NSString*)pathForResource:(NSString*)n ofType:(NSString*)t;
+ (id)defaultManager; - (id)contentsOfDirectoryAtPath:(NSString*)p error:(id*)e; - (id)attributesOfItemAtPath:(NSString*)p error:(id*)e; - (NSString*)currentDirectoryPath; - (BOOL)fileExistsAtPath:(NSString*)p;
- (id)enumeratorAtPath:(NSString*)p; - (id)URLsForDirectory:(size_t)d inDomains:(size_t)m;
+ (id)standardUserDefaults; - (NSString*)stringForKey:(NSString*)k; - (id)dictionaryRepresentation;
+ (id)currentLocale; + (id)preferredLanguages; - (NSString*)localeIdentifier; - (id)objectForLocaleKey:(id)k;
+ (id)errorWithDomain:(NSString*)d code:(long)c userInfo:(id)i; - (NSString*)localizedDescription; - (id)userInfo; - (NSString*)domain;
+ (id)currentThread; - (id)threadDictionary; - (void)setName:(NSString*)n; - (NSString*)name;
+ (id)defaultCenter; - (void)addObserver:(id)o selector:(SEL)s name:(NSString*)n object:(id)x; - (void)postNotificationName:(NSString*)n object:(id)o userInfo:(id)i; - (void)removeObserver:(id)o; - (id)object;
+ (id)JSONObjectWithData:(id)d options:(size_t)o error:(id*)e; + (id)dataWithJSONObject:(id)x options:(size_t)o error:(id*)e;
+ (id)scannerWithString:(NSString*)s; - (BOOL)scanUpToString:(NSString*)s intoString:(NSString**)o; - (BOOL)scanInt:(int*)v;
- (BOOL)scanString:(NSString*)s intoString:(NSString**)o; - (BOOL)scanCharactersFromSet:(id)s intoString:(NSString**)o;
- (BOOL)scanUpToCharactersFromSet:(id)s intoString:(NSString**)o; - (BOOL)scanFloat:(float*)v; - (size_t)scanLocation; - (void)setScanLocation:(size_t)i;
- (BOOL)isAtEnd;
+ (id)indexSetWithIndex:(size_t)i;
@end
@interface NSString : NSObject @end
@interface NSMutableString : NSString @end
@interface NSArray : NSObject @end
@interface NSMutableArray : NSArray @end
@interface NSDictionary : NSObject @end
@interface NSMutableDictionary : NSDictionary @end
@interface NSSet : NSObject @end
@interface NSMutableSet : NSSet @end
@interface NSValue : NSObject @end
@interface NSNumber : NSValue @end
@interface NSDate : NSObject @end
@interface NSUUID : NSObject @end
@interface NSData : NSObject @end
@interface NSURL : NSObject @end
@interface NSURLRequest : NSObject @end
@interface NSMutableURLRequest : NSURLRequest @end
@interface NSCharacterSet : NSObject @end
@interface NSProcessInfo : NSObject @end
@interface NSBundle : NSObject @end
@interface NSFileManager : NSObject @end
@interface NSUserDefaults : NSObject @end
@interface NSLocale : NSObject @end
@interface NSError : NSObject @end
@interface NSThread : NSObject @end
@interface NSNotificationCenter : NSObject @end
@interface NSJSONSerialization : NSObject @end
@interface NSScanner : NSObject @end
@interface NSIndexSet : NSObject @end

NSString* NSHomeDirectory(void);
NSString* NSTemporaryDirectory(void);
NSString* NSUserName(void);
NSString* NSStringFromSelector(SEL);
NSString* NSStringFromClass(Class);
id NSSearchPathForDirectoriesInDomains(size_t, size_t, BOOL);
typedef const void* CFTypeRef;
void CFRelease(CFTypeRef);
CFTypeRef CFRetain(CFTypeRef);
long CFGetRetainCount(CFTypeRef);
void* CFStringCreateWithCString(void*, const char*, uint32_t);
void* CFStringCreateWithBytes(void*, const uint8_t*, long, uint32_t, unsigned char);
void* CFStringCreateWithFormat(void*, void*, NSString*, ...);
void* CFStringCreateWithSubstring(void*, CFTypeRef, CFRange);
void* CFStringCreateMutable(void*, long);
void* CFStringCreateMutableCopy(void*, long, CFTypeRef);
void* CFStringCreateCopy(void*, CFTypeRef);
void CFStringLowercase(void*, void*);
void CFStringUppercase(void*, void*);
void CFStringAppend(void*, CFTypeRef);
void CFStringAppendCString(void*, const char*, uint32_t);
void CFStringAppendCharacters(void*, const unsigned short*, long);
void CFStringReplace(void*, CFRange, CFTypeRef);
void CFStringDelete(void*, CFRange);
unsigned char CFStringFindWithOptions(CFTypeRef, CFTypeRef, CFRange, size_t, CFRange*);
long CFStringGetLength(CFTypeRef);
unsigned char CFStringGetCString(CFTypeRef, char*, long, uint32_t);
void* CFStringCreateArrayBySeparatingStrings(void*, CFTypeRef, CFTypeRef);
void* CFStringCreateByCombiningStrings(void*, CFTypeRef, CFTypeRef);
extern const char kCFTypeArrayCallBacks, kCFTypeDictionaryKeyCallBacks, kCFTypeDictionaryValueCallBacks;
void* CFArrayCreate(void*, const void**, long, const void*);
void* CFArrayCreateMutable(void*, long, const void*);
void* CFArrayCreateCopy(void*, CFTypeRef);
void CFArrayAppendValue(void*, const void*);
const void* CFArrayGetValueAtIndex(CFTypeRef, long);
long CFArrayGetCount(CFTypeRef);
void* CFDictionaryCreate(void*, const void**, const void**, long, const void*, const void*);
void* CFDictionaryCreateMutable(void*, long, const void*, const void*);
void CFDictionarySetValue(void*, const void*, const void*);
const void* CFDictionaryGetValue(CFTypeRef, const void*);
void* CFNumberCreate(void*, long, const void*);
void* CFDataCreate(void*, const uint8_t*, long);
void* CFURLCreateWithFileSystemPath(void*, CFTypeRef, long, unsigned char);
void* CFURLCreateWithString(void*, CFTypeRef, CFTypeRef);
void* CFURLCreateWithBytes(void*, const uint8_t*, long, uint32_t, CFTypeRef);
void* CFURLCopyFileSystemPath(CFTypeRef, long);
void* CFURLCopyLastPathComponent(CFTypeRef);
void* CFURLCopyAbsoluteURL(CFTypeRef);
void* CFURLCopyScheme(CFTypeRef);
CFTypeRef CFURLGetString(CFTypeRef);
void* CFBundleGetMainBundle(void);
void* CFBundleCopyBundleURL(void*);
void* CFBundleCopyResourcesDirectoryURL(void*);
void* CFPreferencesCopyKeyList(CFTypeRef, CFTypeRef, CFTypeRef);
void* CFCopyDescription(CFTypeRef);
void* CFDateCreate(void*, double);
void* CFUUIDCreate(void*);
void* CFUUIDCreateString(void*, void*);
extern const void *kCFPreferencesCurrentApplication, *kCFPreferencesCurrentUser, *kCFPreferencesAnyHost;
#define UTF8 0x08000100u

void bench_live_mark(void);
long bench_live_grown(long limit);  // objects more than at the mark; the classes that grew are named past the limit

static const char kLong[] = "/Applications/Some Game.app/Contents/Resources/Data/Characters/Body_01.pack";
static NSString* path(void) { return [NSString stringWithUTF8String:kLong]; }
static NSString* s_kept;
static int s_heard;
static id s_heard_info;

@interface Listener : NSObject
- (void)heard:(id)note;
@end
@implementation Listener
- (void)heard:(id)note
{
    s_heard++;
    if (!s_heard_info) s_heard_info = [[note userInfo] retain];
}
@end
static Listener* s_listener;

// ---- one round of each kind; every one has a pool of its own
static void texts(int i)
{
    NSString* s = path();
    s = [s stringByAppendingString:@"/more"];
    s = [s stringByAppendingFormat:@" number %d", i];
    s = [NSString stringWithFormat:@"%@ and %s, %d", s, "text", i];
    s = [NSString stringWithString:s];
    [s substringFromIndex:3];
    [s substringToIndex:20];
    [s substringWithRange:(NSRange){4, 30}];
    [s lowercaseString];
    [s uppercaseString];
    [s capitalizedString];
    [s stringByReplacingOccurrencesOfString:@"a" withString:@"bcd"];
    [s stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    [s stringByTrimmingCharactersInSet:[NSCharacterSet characterSetWithCharactersInString:@"/x"]];
    [s stringByAddingPercentEscapesUsingEncoding:4];
    [[NSString stringWithUTF8String:"a%20b%20c%20d%20e%20f%20g"] stringByRemovingPercentEncoding];
    [s description];
    [NSString string];
    [NSString stringWithCString:kLong encoding:4];
    const unsigned short units[] = {'w', 'i', 'd', 'e', ' ', 't', 'e', 'x', 't', ' ', 'o', 'f', ' ', 0x44f, 0x431};
    [NSString stringWithCharacters:units length:15];
}
static void paths(int i)
{
    NSString* s = path();
    [s stringByAppendingPathComponent:@"file"];
    [s stringByAppendingPathExtension:@"txt"];
    [s stringByDeletingLastPathComponent];
    [s stringByDeletingPathExtension];
    [s stringByStandardizingPath];
    [@"~/Library/Preferences" stringByExpandingTildeInPath];
    [s pathComponents];
    [s lastPathComponent];
    [s pathExtension];
    [s fileSystemRepresentation];
    [s cStringUsingEncoding:4];
}
// A `copy` property keeps what it was given at that time, whatever becomes of the original. +1 is the property's.
@interface NSMutableData : NSData
- (void)appendBytes:(const void*)p length:(size_t)n;
@end
@interface Keeper : NSObject { NSString* text_; id list_, data_, table_; }
@property (copy) NSString* text; @property (nonatomic, copy) id list, data, table;
@end
@implementation Keeper
@synthesize text = text_, list = list_, data = data_, table = table_;
@end

static void copies(int i)
{
    Keeper* k = [Keeper new];
    NSMutableString* m = [[NSMutableString alloc] initWithFormat:@"%s %d", kLong, i];
    id l = [[NSMutableArray alloc] init], t = [NSMutableDictionary new], d = [[NSData dataWithBytes:"abc" length:3] mutableCopy];
    [l addObject:m];
    [t setObject:l forKey:@"list"];
    k.text = m, k.list = l, k.table = t, k.data = d;
    id one = [d copy], two = [d mutableCopy];
    [one release], [two release];
    k.text = nil, k.list = nil, k.table = nil, k.data = nil;
    [m release], [l release], [t release], [d release], [k release];
}
static void what_copies_keep(void)
{
    @autoreleasepool {
        Keeper* k = [[Keeper new] autorelease];
        NSMutableString* m = [NSMutableString stringWithString:@"before"];
        k.text = m;
        [m setString:@"after"];
        check([k.text isEqualToString:@"before"] && [m isEqualToString:@"after"], "a copy property does not change with a mutable string");
        NSString* same = [NSString stringWithFormat:@"%s", kLong];
        k.text = same;
        check(k.text == same, "a string that never changes is its own copy");
        NSMutableArray* l = [NSMutableArray arrayWithObject:@"one"];
        k.list = l;
        [l addObject:@"two"];
        check([k.list count] == 1 && [l count] == 2, "nor with a list");
        NSMutableDictionary* t = [NSMutableDictionary dictionaryWithObject:@"one" forKey:@"a"];
        k.table = t;
        [t setObject:@"two" forKey:@"b"];
        check([k.table count] == 1 && [t count] == 2, "nor with a dictionary");
        NSMutableData* d = [[[NSData dataWithBytes:"abc" length:3] mutableCopy] autorelease];
        k.data = d;
        [d appendBytes:"de" length:2];
        check([k.data length] == 3 && [d length] == 5 && !memcmp([d bytes], "abcde", 5), "nor with data, and a mutable copy of data can be written to");
        id c = [[d copy] autorelease];
        [d appendBytes:"f" length:1];
        check([c length] == 5 && [d length] == 6, "-copy of mutable data");
    }
}
static void own_texts(int i)
{
    NSString* a = [[NSString alloc] initWithUTF8String:kLong];
    NSString* b = [[NSString alloc] initWithFormat:@"%@ %d", a, i];
    NSString* c = [b copy];
    NSMutableString* m = [c mutableCopy];
    [m appendString:a];
    [m appendFormat:@"%d and %@", i, b];
    [m setString:c];
    id data = [m dataUsingEncoding:4];
    NSString* d = [[NSString alloc] initWithData:data encoding:4];
    [a release], [b release], [c release], [m release], [d release];
    [[[NSString alloc] initWithFormat:@"a string of its own pool %d", i] autorelease];
}
static void lists(int i)
{
    NSString* a = path();
    NSString* b = [a stringByAppendingString:@"b"];
    id l = [NSArray arrayWithObjects:a, b, @"c", nil];
    id two[2] = {a, b};
    [NSArray arrayWithObjects:two count:2];
    [NSArray array];
    [NSArray arrayWithObject:a];
    [NSArray arrayWithArray:l];
    [l arrayByAddingObject:[a lowercaseString]];
    [l subarrayWithRange:(NSRange){1, 2}];
    [l sortedArrayUsingSelector:@selector(compare:)];
    [l componentsJoinedByString:@", "];
    [a componentsSeparatedByString:@"/"];
    for (id e = [l objectEnumerator], o = nil; (o = [e nextObject]);) [o length];
    for (id e = [l reverseObjectEnumerator], o = nil; (o = [e nextObject]);) [o length];
    for (NSString* s in l) [s length];
    [[l objectEnumerator] allObjects];
    [l description];
    id m = [NSMutableArray arrayWithCapacity:4];
    [m addObject:a];
    [m addObject:[a uppercaseString]];
    [m insertObject:[a substringFromIndex:9] atIndex:0];
    [m replaceObjectAtIndex:1 withObject:[b lowercaseString]];
    [m removeObjectAtIndex:0];
    [m addObjectsFromArray:l];
    [m removeAllObjects];
    id own = [[NSMutableArray alloc] initWithArray:l];
    id c = [own copy];
    [own release], [c release];
    [[[NSArray alloc] initWithObjects:a, b, nil] release];
}
static void tables(int i)
{
    NSString* a = path();
    NSString* b = [a stringByAppendingString:@"b"];
    id d = [NSDictionary dictionaryWithObjectsAndKeys:a, b, b, a, nil];
    [NSDictionary dictionaryWithObject:a forKey:b];
    [NSDictionary dictionary];
    [NSDictionary dictionaryWithDictionary:d];
    id two[2] = {a, b};
    [NSDictionary dictionaryWithObjects:two forKeys:two count:2];
    [d allKeys];
    [d allValues];
    [d description];
    for (id e = [d keyEnumerator], k = nil; (k = [e nextObject]);) [d objectForKey:k];
    for (NSString* k in d) [d objectForKey:k];
    id m = [NSMutableDictionary dictionaryWithCapacity:4];
    [m setObject:[a lowercaseString] forKey:[b uppercaseString]];
    [m setObject:[a uppercaseString] forKey:[b uppercaseString]];
    [m setValue:[NSNumber numberWithDouble:i + 0.5] forKey:[b lowercaseString]];
    [m addEntriesFromDictionary:d];
    [m removeObjectForKey:a];
    id own = [[NSMutableDictionary alloc] initWithDictionary:d];
    id c = [own copy];
    [own release], [c release];
    [[[NSDictionary alloc] initWithObjectsAndKeys:a, b, nil] release];
    id s = [NSMutableSet set];
    [s addObject:a];
    [s addObject:[b lowercaseString]];
    [s allObjects];
    [s anyObject];
    [NSSet setWithObjects:a, b, nil];
    [NSSet setWithArray:[NSArray arrayWithObjects:a, b, nil]];
}
static void values(int i)
{
    const int far = 1000000 + i % 3;  // texts of up to 11 characters are kept for the run, one of each
    [[NSNumber numberWithInt:far] stringValue];
    [NSNumber numberWithInteger:far];
    [NSNumber numberWithUnsignedInteger:far];
    [NSNumber numberWithLongLong:(long long)far << 24];
    [NSNumber numberWithFloat:far + 0.5f];
    [[NSNumber numberWithDouble:far + 0.25] description];
    [NSNumber numberWithBool:i & 1];
    [NSNumber numberWithInt:i & 1];
    [[[NSNumber alloc] initWithInt:far] release];
    [[[NSNumber alloc] initWithDouble:far] release];
    [NSValue valueWithBytes:&i objCType:"i"];
    [NSValue valueWithPointer:&i];
    [[NSDate date] dateByAddingTimeInterval:5];
    [NSDate dateWithTimeIntervalSinceNow:far];
    [NSDate dateWithTimeIntervalSince1970:far];
    [[NSUUID UUID] UUIDString];
    [NSData dataWithBytes:kLong length:sizeof kLong];
    [NSIndexSet indexSetWithIndex:far];
}
static void addresses(int i)
{
    id f = [NSURL fileURLWithPath:path()];
    [f path], [f absoluteString], [f lastPathComponent], [f pathExtension], [f URLByAppendingPathComponent:@"x"], [f URLByDeletingLastPathComponent];
    id u = [NSURL URLWithString:[NSString stringWithFormat:@"https://www.example.com/some/where/%d?q=1", i]];
    [u absoluteString], [u path], [u host], [u scheme], [u URLByAppendingPathComponent:@"deeper"];
    [NSURL URLWithString:@"other/place" relativeToURL:u];
    [[[NSURL alloc] initWithString:@"https://www.example.com/another/long/one"] release];
    [[[NSURL alloc] initFileURLWithPath:path()] release];
    id r = [NSMutableURLRequest requestWithURL:u];
    [r setValue:[NSString stringWithFormat:@"a header's own value %d", i] forHTTPHeaderField:@"X-Bench-Header"];
    [r setHTTPBody:[NSData dataWithBytes:kLong length:20]];
    [r URL], [r valueForHTTPHeaderField:@"X-Bench-Header"], [r HTTPBody];
}
static void process(int i)
{
    id p = [NSProcessInfo processInfo];
    [p arguments], [p environment], [p processName], [p globallyUniqueString], [p hostName], [p operatingSystemVersionString];
    id b = [NSBundle mainBundle];
    [b bundlePath], [b resourcePath], [b bundleIdentifier], [b executablePath], [b bundleURL], [b infoDictionary];
    [b objectForInfoDictionaryKey:@"CFBundleName"];
    [b pathForResource:@"nothing here" ofType:@"txt"];
    id f = [NSFileManager defaultManager];
    [f contentsOfDirectoryAtPath:@"/tmp" error:0];
    [f attributesOfItemAtPath:@"/tmp" error:0];
    [f currentDirectoryPath];
    [f fileExistsAtPath:[NSString stringWithFormat:@"/tmp/there is no such file %d", i]];
    [f URLsForDirectory:14 inDomains:1];
    id e = nil;
    [f attributesOfItemAtPath:@"/tmp/there is no such file" error:&e];
    [e localizedDescription], [e userInfo], [e domain];
    [[NSError errorWithDomain:@"bench" code:i userInfo:[NSDictionary dictionaryWithObject:path() forKey:@"NSLocalizedDescription"]] localizedDescription];
    [[NSUserDefaults standardUserDefaults] setObject:[NSString stringWithFormat:@"a setting's value %d", i] forKey:@"bench setting"];
    [[NSUserDefaults standardUserDefaults] stringForKey:@"bench setting"];
    [[NSUserDefaults standardUserDefaults] objectForKey:@"no such setting"];
    [[NSUserDefaults standardUserDefaults] dictionaryRepresentation];
    [[NSLocale currentLocale] localeIdentifier], [NSLocale preferredLanguages];
    NSHomeDirectory(), NSTemporaryDirectory(), NSUserName(), NSStringFromSelector(@selector(localizedDescription));
    NSStringFromClass([NSMutableDictionary class]);
    NSSearchPathForDirectoriesInDomains(14, 1, YES);
}
static void notes(int i)
{
    [[NSNotificationCenter defaultCenter] postNotificationName:[NSString stringWithFormat:@"bench note of %d", i & 1]
                                                        object:path()
                                                      userInfo:[NSDictionary dictionaryWithObject:path() forKey:@"told"]];
}
static void trees(int i)
{
    static const char json[] = "{\"rows\":[1,2,3.5,true,null,\"a longer text of the tree\"],\"o\":{\"k\":\"another longer text\"}}";
    id e = nil;
    id t = [NSJSONSerialization JSONObjectWithData:[NSData dataWithBytes:json length:sizeof json - 1] options:0 error:&e];
    [[t objectForKey:@"rows"] objectAtIndex:5];
    [NSJSONSerialization dataWithJSONObject:t options:0 error:&e];
    id s = [NSScanner scannerWithString:@"12 words and then some more"];
    int n = 0;
    NSString* w = nil;
    [s scanInt:&n], [s scanUpToString:@"some" intoString:&w];
}
// What Deus Ex does with the names of its files, and other things of CoreFoundation. No pool is closed around them there.
static void core_texts(int i)
{
    void* a = CFStringCreateWithCString(NULL, kLong, UTF8);
    void* b = CFStringCreateWithSubstring(NULL, a, (CFRange){3, 40});
    void* m = CFStringCreateMutableCopy(NULL, 0, b);
    CFStringLowercase(m, NULL);
    CFStringUppercase(m, NULL);
    CFStringAppend(m, a);
    CFStringAppendCString(m, "and more of it", UTF8);
    const unsigned short units[] = {'u', 'n', 'i', 't', 's', ' ', 'o', 'f', ' ', 'i', 't', ' ', 't', 'o', 'o'};
    CFStringAppendCharacters(m, units, 15);
    CFRange found;
    if (CFStringFindWithOptions(m, @"APP", (CFRange){0, CFStringGetLength(m)}, 0, &found)) CFStringReplace(m, found, @"something longer than it");
    CFStringDelete(m, (CFRange){0, 5});
    void* c = CFStringCreateCopy(NULL, m);
    void* f = CFStringCreateWithFormat(NULL, NULL, @"%@ %d", a, i);
    void* parts = CFStringCreateArrayBySeparatingStrings(NULL, a, @"/");
    void* joined = CFStringCreateByCombiningStrings(NULL, parts, @"\\");
    void* told = CFCopyDescription(a);
    char out[200];
    CFStringGetCString(joined, out, sizeof out, UTF8);
    CFRelease(told), CFRelease(joined), CFRelease(parts), CFRelease(f), CFRelease(c), CFRelease(m), CFRelease(b), CFRelease(a);
}
static void core_objects(int i)
{
    const int far = 1000000 + i;
    void* n = CFNumberCreate(NULL, 3, &far);
    void* a = CFStringCreateWithCString(NULL, kLong, UTF8);
    void* d = CFDataCreate(NULL, (const uint8_t*)kLong, 30);
    const void* both[2] = {n, a};
    void* l = CFArrayCreate(NULL, both, 2, &kCFTypeArrayCallBacks);
    void* lm = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    CFArrayAppendValue(lm, a);
    void* lc = CFArrayCreateCopy(NULL, l);
    void* t = CFDictionaryCreate(NULL, both, both, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    void* tm = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(tm, a, d);
    CFDictionarySetValue(tm, a, l);
    void* when = CFDateCreate(NULL, far);
    CFRelease(when), CFRelease(tm), CFRelease(t), CFRelease(lc), CFRelease(lm), CFRelease(l), CFRelease(d), CFRelease(a), CFRelease(n);
}
static void core_places(int i)
{
    void* p = CFStringCreateWithCString(NULL, kLong, UTF8);
    void* u = CFURLCreateWithFileSystemPath(NULL, p, 0, 0);
    void* w = CFURLCreateWithString(NULL, @"https://www.example.com/a/longer/place", NULL);
    void* x = CFURLCreateWithBytes(NULL, (const uint8_t*)"https://www.example.com/bytes/of/it", 35, UTF8, NULL);
    void* back = CFURLCopyFileSystemPath(u, 0);
    void* last = CFURLCopyLastPathComponent(u);
    void* whole = CFURLCopyAbsoluteURL(w);
    void* scheme = CFURLCopyScheme(w);
    void* app = CFBundleCopyBundleURL(CFBundleGetMainBundle());
    void* res = CFBundleCopyResourcesDirectoryURL(CFBundleGetMainBundle());
    CFRelease(res), CFRelease(app), CFRelease(scheme), CFRelease(whole), CFRelease(last), CFRelease(back), CFRelease(x), CFRelease(w), CFRelease(u), CFRelease(p);
    void* keys = CFPreferencesCopyKeyList(kCFPreferencesCurrentApplication, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
    if (keys) {
        CFArrayGetCount(keys);
        CFRelease(keys);
    }
}

static void none_left(const char* what, void (*round)(int), int pooled)
{
    for (int i = 0; i < 3; i++) @autoreleasepool { round(i); }  // tables and constants made at the first use
    bench_live_mark();
    if (pooled) {
        for (int i = 3; i < 203; i++) @autoreleasepool { round(i); }
    } else {
        for (int i = 3; i < 203; i++) round(i);
    }
    const long more = bench_live_grown(20);
    printf("     %s: %ld more objects after 200 rounds\n", what, more);
    check(more <= 20, what);
}

// ---- what a program holds, by itself or through a container, is still there when the pool it was made in has closed
static const char* kept_text(id s) { return s ? [s UTF8String] : "(nil)"; }
static NSString* fresh(const char* word) { return [NSString stringWithFormat:@"%s, made for this one call", word]; }
#define SAME(o, word) (strcmp(kept_text(o), word ", made for this one call") == 0)
static void stir(void)  // memory given back is written over
{
    for (int i = 0; i < 40; i++) @autoreleasepool { texts(i), lists(i), tables(i), values(i); }
}
static void what_is_held(void)
{
    id made[8], d1, d2, d3, set, u, r, e, plain, viaCopy, number, sub, joined;
    void *cfArray, *cfDict;
    id const defaults = [NSUserDefaults standardUserDefaults];
    @autoreleasepool {
        made[0] = [[NSMutableArray alloc] init];
        made[1] = [[NSMutableArray alloc] initWithCapacity:4];
        made[2] = [[NSMutableArray arrayWithCapacity:4] retain];
        made[3] = [[NSMutableArray array] retain];
        made[4] = [[NSArray array] mutableCopy];
        made[5] = [NSMutableArray new];
        made[6] = [[NSMutableArray alloc] initWithArray:[NSArray arrayWithObject:fresh("first")]];
        made[7] = [[NSMutableArray arrayWithObjects:fresh("first"), nil] retain];
        for (int i = 0; i < 8; i++) @autoreleasepool { [made[i] addObject:fresh("listed")]; }
        d1 = [[NSMutableDictionary dictionary] retain];
        d2 = [[NSMutableDictionary alloc] initWithCapacity:4];
        d3 = [[NSDictionary dictionaryWithObjectsAndKeys:fresh("value"), fresh("key"), nil] retain];
        [d1 setObject:fresh("value") forKey:fresh("key")];
        [d2 setObject:fresh("value") forKey:fresh("key")];
        set = [[NSMutableSet set] retain];
        [set addObject:fresh("member")];
        u = [[NSURL URLWithString:@"https://www.example.com/a/kept/place"] retain];
        r = [[NSMutableURLRequest requestWithURL:[NSURL URLWithString:@"https://www.example.com/a/kept/place"]] retain];
        [r setValue:fresh("header") forHTTPHeaderField:@"X-Kept"];
        [r setHTTPBody:[NSData dataWithBytes:kLong length:20]];
        e = [[NSError errorWithDomain:fresh("domain") code:4 userInfo:[NSDictionary dictionaryWithObject:fresh("told") forKey:@"NSLocalizedDescription"]] retain];
        plain = [fresh("plain") retain];
        viaCopy = [fresh("copied") copy];
        number = [[NSNumber numberWithDouble:1234.5] retain];
        sub = [[[NSArray arrayWithObjects:fresh("one"), fresh("two"), nil] subarrayWithRange:(NSRange){1, 1}] retain];
        joined = [[[fresh("a/b") componentsSeparatedByString:@"/"] objectAtIndex:1] retain];
        [defaults setObject:fresh("setting") forKey:fresh("name")];
        [[NSThread currentThread] setName:fresh("thread")];
        [[[NSThread currentThread] threadDictionary] setObject:fresh("of the thread") forKey:@"bench"];
        const void* one[1] = {fresh("core")};
        cfArray = CFArrayCreate(NULL, one, 1, &kCFTypeArrayCallBacks);
        cfDict = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        CFDictionarySetValue(cfDict, fresh("core key"), fresh("core value"));
        s_heard_info = nil;
        [[NSNotificationCenter defaultCenter] postNotificationName:@"bench note of 0" object:nil
                                                          userInfo:[NSDictionary dictionaryWithObject:fresh("noted") forKey:@"told"]];
        s_kept = [NSTemporaryDirectory() retain];
    }
    stir();
    @autoreleasepool {
        int all = 1;
        for (int i = 0; i < 8; i++) all &= SAME([made[i] lastObject], "listed");
        check(all, "an array the program made keeps what was put into it");
        check(SAME([made[6] objectAtIndex:0], "first") && SAME([made[7] objectAtIndex:0], "first"), "an array made with its objects keeps them");
        check(SAME([d1 objectForKey:fresh("key")], "value") && SAME([d2 objectForKey:fresh("key")], "value") && SAME([d3 objectForKey:fresh("key")], "value"),
              "a dictionary keeps its values");
        check(SAME([[d1 allKeys] objectAtIndex:0], "key") && SAME([[d3 keyEnumerator] nextObject], "key"), "a dictionary keeps its keys");
        check(SAME([set anyObject], "member") && [set containsObject:fresh("member")], "a set keeps its members");
        check(strcmp(kept_text([u absoluteString]), "https://www.example.com/a/kept/place") == 0, "a retained address");
        check(strcmp(kept_text([[r URL] absoluteString]), "https://www.example.com/a/kept/place") == 0 && SAME([r valueForHTTPHeaderField:@"X-Kept"], "header") &&
                  [[r HTTPBody] length] == 20, "a request keeps its address, header and body");
        check(SAME([e domain], "domain") && SAME([e localizedDescription], "told") && SAME([[e userInfo] objectForKey:@"NSLocalizedDescription"], "told"),
              "an error keeps its domain and what it says");
        check(SAME(plain, "plain") && SAME(viaCopy, "copied") && [number doubleValue] == 1234.5, "a retained string, a copy, a number");
        check(SAME([sub objectAtIndex:0], "two") && SAME(joined, "b"), "a part of a list that is gone");
        check(SAME([defaults stringForKey:fresh("name")], "setting"), "a setting");
        check(SAME([[NSThread currentThread] name], "thread") && SAME([[[NSThread currentThread] threadDictionary] objectForKey:@"bench"], "of the thread"),
              "the thread's name and dictionary");
        check(SAME((id)CFArrayGetValueAtIndex(cfArray, 0), "core") && SAME((id)CFDictionaryGetValue(cfDict, fresh("core key")), "core value"),
              "CoreFoundation's array and dictionary");
        check(s_heard_info != nil && SAME([s_heard_info objectForKey:@"told"], "noted"), "a notification's dictionary the listener retained");
        check([s_kept length] > 0, "a stored text the program retained");
    }
    for (int i = 0; i < 8; i++) [made[i] release];
    [d1 release], [d2 release], [d3 release], [set release], [u release], [r release], [e release], [plain release], [viaCopy release];
    [number release], [sub release], [joined release], [s_heard_info release], [s_kept release];
    CFRelease(cfArray), CFRelease(cfDict);
    [[NSThread currentThread] setName:@"main"];
}
// The same calls, looked at for what they answer: -initWithObjects: was not there and gave nil until 0.6.75.
static void answers(void)
{
    @autoreleasepool {
        id l = [[NSArray alloc] initWithObjects:@"one", fresh("two"), nil];
        id m = [[NSMutableArray alloc] initWithObjects:@"one", nil];
        id e = [[NSArray alloc] initWithObjects:nil];
        [m addObject:fresh("three")];
        check([l count] == 2 && SAME([l objectAtIndex:1], "two") && [m count] == 2 && SAME([m lastObject], "three") && e && [e count] == 0,
              "-[NSArray initWithObjects:]");
        id s = [[NSSet alloc] initWithObjects:@"one", @"two", @"one", nil];
        check([s count] == 2 && [s containsObject:@"two"], "-[NSSet initWithObjects:]");
        [l release], [m release], [e release], [s release];
        id sc = [NSScanner scannerWithString:@" 12 words, then some more: 3.5"];
        int n = 0;
        float f = 0;
        NSString *a = nil, *b = nil, *c = nil, *none = nil;
        check([sc scanInt:&n] && n == 12 && [sc scanUpToString:@"then" intoString:&a] && strcmp([a UTF8String], "words, ") == 0 && [sc scanLocation] == 11,
              "-scanUpToString:intoString: stops before the word");
        check(![sc scanUpToString:@"then" intoString:&none] && none == nil, "and gives nothing when the word comes first");
        id letters = [NSCharacterSet characterSetWithCharactersInString:@"thensomr"], colon = [NSCharacterSet characterSetWithCharactersInString:@":"];
        check([sc scanCharactersFromSet:letters intoString:&b] && strcmp([b UTF8String], "then") == 0 &&
                  [sc scanUpToCharactersFromSet:colon intoString:&c] && strcmp([c UTF8String], "some more") == 0 && [sc scanString:@":" intoString:0] &&
                  [sc scanFloat:&f] && f == 3.5f && [sc isAtEnd],
              "runs of characters");
        [sc setScanLocation:4];
        check([sc scanUpToString:@"no such word" intoString:&a] && strcmp([a UTF8String], "words, then some more: 3.5") == 0, "-setScanLocation:, and the rest");
    }
}
// Programs count on these: a string that is let go and still used in the same pool, a value taken out of a container.
static void within_the_pool(void)
{
    @autoreleasepool {
        id l = [[NSMutableArray alloc] init];
        [l addObject:fresh("taken")];
        id o = [[[l objectAtIndex:0] retain] autorelease];
        [l removeAllObjects];
        [l release];
        check(SAME(o, "taken"), "an object taken out of a list with retain and autorelease");
        const char* text = [fresh("bytes") UTF8String];
        texts(1);
        check(strcmp(text, "bytes, made for this one call") == 0, "-UTF8String is good until the pool closes");
        id outer = nil;
        @autoreleasepool { outer = [fresh("outer") retain]; }
        [outer autorelease];
        check(SAME(outer, "outer"), "an object handed from an inner pool to the outer one");
    }
}

int main(void)
{
    @autoreleasepool {
        s_listener = [Listener new];
        [[NSNotificationCenter defaultCenter] addObserver:s_listener selector:@selector(heard:) name:@"bench note of 0" object:nil];
    }
    none_left("texts made of others", &texts, 1);
    none_left("parts of paths", &paths, 1);
    none_left("texts of the program's own", &own_texts, 1);
    none_left("copies", &copies, 1);
    none_left("arrays", &lists, 1);
    none_left("dictionaries and sets", &tables, 1);
    none_left("numbers, values, times, data", &values, 1);
    none_left("addresses and requests", &addresses, 1);
    none_left("the process, its bundle, files and settings", &process, 1);
    none_left("notifications", &notes, 1);
    none_left("JSON and scanners", &trees, 1);
    none_left("CoreFoundation's texts, without a pool", &core_texts, 0);
    none_left("CoreFoundation's objects, without a pool", &core_objects, 0);
    none_left("CoreFoundation's addresses", &core_places, 1);
    check(s_heard > 100, "the notifications were heard");
    what_copies_keep();
    what_is_held();
    within_the_pool();
    answers();
    return finish();
}
