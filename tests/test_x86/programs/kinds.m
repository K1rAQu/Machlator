// What a file is: UTType, a URL's content type and the older functions of CoreServices, asked the way SDL 3 finds out whether
// it runs inside an application bundle (Dota 2 crashed there: the constant it asks with was a null address). With them the
// notifications of the screen, which nobody shows here, and constants the runtime does not have: they read as their names.
#include "bench.h"
#define nil ((id)0)
typedef signed char BOOL;
typedef unsigned long NSUInteger;
@class NSString;
__attribute__((objc_root_class)) @interface NSObject { Class isa; }
+ (id)alloc; + (id)new; - (id)init; - (id)retain; - (void)release; - (id)autorelease;
@end
@interface NSString : NSObject
+ (id)stringWithUTF8String:(const char*)s; - (const char*)UTF8String; - (BOOL)isEqualToString:(NSString*)s;
@end
@interface NSConstantString : NSString { const char* text; unsigned int len; }
@end
extern Class __CFConstantStringClassReference[];
@interface NSURL : NSObject
+ (id)fileURLWithPath:(NSString*)p; - (BOOL)getResourceValue:(id*)v forKey:(NSString*)k error:(id*)e;
@end
@interface NSAutoreleasePool : NSObject
- (void)drain;
@end
@interface UTType : NSObject
+ (UTType*)typeWithIdentifier:(NSString*)i; + (UTType*)typeWithFilenameExtension:(NSString*)e; + (UTType*)typeWithMIMEType:(NSString*)m;
- (NSString*)identifier; - (NSString*)preferredFilenameExtension; - (NSString*)preferredMIMEType; - (BOOL)conformsToType:(UTType*)t;
@end
@interface UNUserNotificationCenter : NSObject
+ (UNUserNotificationCenter*)currentNotificationCenter; - (void)setDelegate:(id)d;
- (void)requestAuthorizationWithOptions:(NSUInteger)o completionHandler:(void (^)(BOOL granted, id error))h;
@end
extern NSString* const NSURLContentTypeKey __attribute__((weak_import));
extern NSString* const kCFURLTypeIdentifierKey;
extern NSString* const kUTTypeApplicationBundle;
extern NSString* const kUTTagClassFilenameExtension;
extern NSString* const kUTTagClassMIMEType;
extern UTType* const UTTypeApplicationBundle __attribute__((weak_import));
extern UTType* const UTTypeFolder;
extern UTType* const UTTypeImage;
extern UTType* const UTTypePNG;
extern UTType* const UTTypeText;
extern NSString* const UNNotificationDefaultActionIdentifier;
extern void* const kSecRandomDefault;
// names this runtime does not know; Apple has none of them, either
extern NSString* const NSURLNobodyKnowsThisKey __attribute__((weak_import));
extern NSString* const kCFURLNobodyKnowsThisKey __attribute__((weak_import));
extern NSString* const NSNobodyDidThisNotification __attribute__((weak_import));
extern long kCGNobodyHasThisOne __attribute__((weak_import));
extern void NSNobodyWroteThisFunction(void) __attribute__((weak_import));

extern unsigned char CFURLCopyResourcePropertyForKey(id url, NSString* key, id* value, id* error);
extern unsigned char UTTypeConformsTo(NSString* a, NSString* b);
extern NSString* UTTypeCreatePreferredIdentifierForTag(NSString* cls, NSString* tag, NSString* to);
extern NSString* UTTypeCopyPreferredTagWithClass(NSString* type, NSString* cls);
extern void CFRelease(id o);
extern int mkdir(const char* path, unsigned short mode);
extern int rmdir(const char* path);
extern int unlink(const char* path);
extern int open(const char* path, int flags, ...);
extern int close(int fd);
extern int getpid(void);
extern int snprintf(char* to, unsigned long n, const char* f, ...);
extern int strcmp(const char* a, const char* b);

static BOOL reads(NSString* s, const char* text) { return s && strcmp([s UTF8String], text) == 0; }

static UTType* kind_of(const char* path) {
    id v = nil;
    NSURL* const url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path]];
    return [url getResourceValue:&v forKey:NSURLContentTypeKey error:nil] ? v : nil;
}

int main(void) {
    NSAutoreleasePool* const pool = [NSAutoreleasePool new];
    char dir[128], app[160], picture[160];
    snprintf(dir, sizeof dir, "/tmp/kinds_%d", getpid());
    snprintf(app, sizeof app, "%s/A Game.app", dir);
    snprintf(picture, sizeof picture, "%s/shot.JPG", dir);
    mkdir(dir, 0755);
    mkdir(app, 0755);
    close(open(picture, 0x0201, 0644));  // O_CREAT | O_WRONLY

    check(&NSURLContentTypeKey != 0 && &UTTypeApplicationBundle != 0, "the constants of macOS 11 are there");
    UTType* const bundle = kind_of(app);
    check(bundle != nil && [bundle conformsToType:UTTypeApplicationBundle], "a folder .app is an application bundle");
    check(bundle == UTTypeApplicationBundle, "a type is one object");
    check(![kind_of(dir) conformsToType:UTTypeApplicationBundle] && [kind_of(dir) conformsToType:UTTypeFolder], "another folder is none");
    check([kind_of(picture) conformsToType:UTTypeImage] && ![kind_of(picture) conformsToType:UTTypePNG], "a picture by its name");
    check(kind_of("/tmp/kinds_not_there") == nil, "a file that is not there has no type");

    id name = nil;
    NSURL* const url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:app]];
    check(CFURLCopyResourcePropertyForKey(url, kCFURLTypeIdentifierKey, &name, nil) && reads(name, "com.apple.application-bundle"),
          "the older way: the type's name");
    check(name && UTTypeConformsTo(name, kUTTypeApplicationBundle), "and what it is a kind of");
    check(!UTTypeConformsTo(kUTTypeApplicationBundle, [UTTypeImage identifier]), "an application is no picture");
    if (name) CFRelease(name);

    check([UTType typeWithFilenameExtension:@"png"] == UTTypePNG, "a type by the end of a name");
    check([UTType typeWithMIMEType:@"image/png"] == UTTypePNG && reads([UTTypePNG preferredMIMEType], "image/png"), "a type by its MIME name");
    check([[UTType typeWithIdentifier:@"public.json"] conformsToType:UTTypeText], "JSON is a text");
    check(reads([[UTType typeWithFilenameExtension:@"vpk"] preferredFilenameExtension], "vpk"), "a type nobody declared");
    NSString* const tag = UTTypeCreatePreferredIdentifierForTag(kUTTagClassFilenameExtension, @"mp3", nil);
    check(reads(tag, "public.mp3"), "a type's name by the end of a name");
    NSString* const mime = UTTypeCopyPreferredTagWithClass(tag, kUTTagClassMIMEType);
    check(reads(mime, "audio/mpeg"), "and its MIME name");

    __block int answers = 0;
    __block BOOL allowed = 1;
    UNUserNotificationCenter* const center = [UNUserNotificationCenter currentNotificationCenter];
    [center setDelegate:nil];
    [center requestAuthorizationWithOptions:7 completionHandler:^(BOOL granted, id error) {
        answers++;
        allowed = granted;
    }];
    check(center != nil && answers == 1 && !allowed, "notifications are not allowed, and the program hears of it");
    check(UNNotificationDefaultActionIdentifier != nil && kSecRandomDefault == 0, "their names; the system's random numbers");

    check(&NSURLNobodyKnowsThisKey != 0 && reads(NSURLNobodyKnowsThisKey, "NSURLNobodyKnowsThisKey"), "an unknown key reads as its name");
    check(&kCFURLNobodyKnowsThisKey != 0 && reads(kCFURLNobodyKnowsThisKey, "NSURLNobodyKnowsThisKey"), "a URL's key has Foundation's name");
    check(&NSNobodyDidThisNotification != 0 && reads(NSNobodyDidThisNotification, "NSNobodyDidThisNotification"), "so does a notification");
    check(&kCGNobodyHasThisOne != 0 && kCGNobodyHasThisOne == 0, "another constant is zero, not a null address");
    check(&NSNobodyWroteThisFunction == 0, "a function that is not there still is not there");

    unlink(picture);
    rmdir(app);
    rmdir(dir);
    [pool drain];
    return finish();
}
