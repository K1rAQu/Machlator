// A movie as Feral's games play their first one (Sleeping Dogs, 2026-12-30): an asset of the class AVAsset, a reader that
// gives '2vuy' pictures and the sound's own packets, and an AudioQueue which decodes them. The movie is bench_media.cpp's.
#include "bench.h"
#define nil ((id)0)
typedef struct { int64_t value; int32_t timescale; uint32_t flags; int64_t epoch; } CMTime;
typedef struct { CMTime start, duration; } CMTimeRange;
typedef struct { double width, height; } CGSize;
typedef struct {
    double rate;
    uint32_t format, flags, bytesPerPacket, framesPerPacket, bytesPerFrame, channels, bits, reserved;
} StreamDesc;
typedef struct { int64_t start; uint32_t frames, bytes; } Packet;
typedef struct {
    const uint32_t capacity;
    void* const data;
    uint32_t bytes;
    void* user;
    const uint32_t packetCapacity;
    Packet* const packets;
    uint32_t packetCount;
} Buffer;
@class NSString;
__attribute__((objc_root_class)) @interface NSObject { Class isa; }
+ (id)alloc; - (id)init; - (id)retain; - (void)release; - (signed char)isKindOfClass:(Class)c; + (Class)class;
@end
@interface NSString : NSObject
+ (id)stringWithUTF8String:(const char*)s;
@end
@interface NSURL : NSObject
+ (id)fileURLWithPath:(NSString*)s;
@end
@interface NSNumber : NSObject
+ (id)numberWithUnsignedInt:(uint32_t)n;
@end
@interface NSArray : NSObject
+ (id)arrayWithObjects:(id)first, ...; - (size_t)count; - (id)objectAtIndex:(size_t)i;
@end
@interface NSDictionary : NSObject
+ (id)dictionaryWithObject:(id)o forKey:(id)k;
@end
@interface AVAssetTrack : NSObject
- (NSArray*)formatDescriptions; - (CMTimeRange)timeRange; - (CGSize)naturalSize; - (float)nominalFrameRate;
@end
@interface AVAsset : NSObject
+ (id)assetWithURL:(NSURL*)u;
- (void)loadValuesAsynchronouslyForKeys:(NSArray*)k completionHandler:(void (^)(void))b;
- (long)statusOfValueForKey:(NSString*)k error:(id*)e;
- (NSArray*)tracksWithMediaType:(NSString*)t; - (signed char)isPlayable; - (CMTime)duration;
@end
@interface AVURLAsset : AVAsset
@end
@interface AVAssetReaderTrackOutput : NSObject
+ (id)assetReaderTrackOutputWithTrack:(AVAssetTrack*)t outputSettings:(NSDictionary*)s;
- (void*)copyNextSampleBuffer;
@end
@interface AVAssetReader : NSObject
+ (id)assetReaderWithAsset:(AVAsset*)a error:(id*)e;
- (void)addOutput:(id)o; - (signed char)startReading; - (long)status;
@end
extern NSString *AVMediaTypeVideo, *AVMediaTypeAudio, *kCVPixelBufferPixelFormatTypeKey;
void CFRelease(const void*);
size_t CFGetTypeID(const void*);
size_t CVPixelBufferGetTypeID(void);
const StreamDesc* CMAudioFormatDescriptionGetStreamBasicDescription(id);
const void* CMAudioFormatDescriptionGetMagicCookie(id, size_t*);
CMTime CMSampleBufferGetPresentationTimeStamp(void*);
void* CMSampleBufferGetImageBuffer(void*);
void* CMSampleBufferGetDataBuffer(void*);
long CMSampleBufferGetNumSamples(void*);
int32_t CMSampleBufferGetAudioStreamPacketDescriptionsPtr(void*, const Packet**, size_t*);
size_t CMBlockBufferGetDataLength(void*);
int32_t CMBlockBufferCopyDataBytes(void*, size_t, size_t, void*);
int32_t CVPixelBufferLockBaseAddress(void*, uint64_t);
int32_t CVPixelBufferUnlockBaseAddress(void*, uint64_t);
void* CVPixelBufferGetBaseAddress(void*);
size_t CVPixelBufferGetBytesPerRow(void*);
size_t CVPixelBufferGetPlaneCount(void*);
uint32_t CVPixelBufferGetPixelFormatType(void*);
void* CVImageBufferGetColorSpace(void*);
typedef void (*Output)(void* user, void* queue, Buffer* b);
typedef void (*Listener)(void* user, void* queue, uint32_t property);
int32_t AudioQueueNewOutput(const StreamDesc*, Output, void*, void*, void*, uint32_t, void**);
int32_t AudioQueueGetPropertySize(void*, uint32_t, uint32_t*);
int32_t AudioQueueGetProperty(void*, uint32_t, void*, uint32_t*);
int32_t AudioQueueSetProperty(void*, uint32_t, const void*, uint32_t);
int32_t AudioQueueAllocateBuffer(void*, uint32_t, Buffer**);
int32_t AudioQueueFreeBuffer(void*, Buffer*);
int32_t AudioQueueEnqueueBuffer(void*, Buffer*, uint32_t, const Packet*);
int32_t AudioQueueSetParameter(void*, uint32_t, float);
int32_t AudioQueueGetParameter(void*, uint32_t, float*);
int32_t AudioQueueAddPropertyListener(void*, uint32_t, Listener, void*);
int32_t AudioQueueRemovePropertyListener(void*, uint32_t, Listener, void*);
int32_t AudioQueueStart(void*, const void*);
int32_t AudioQueueStop(void*, unsigned char now);
int32_t AudioQueueDispose(void*, unsigned char now);
void* dispatch_semaphore_create(long);
long dispatch_semaphore_signal(void*);
long dispatch_semaphore_wait(void*, uint64_t);
uint64_t dispatch_time(uint64_t, int64_t);
int getpid(void);
int unlink(const char*);
int usleep(unsigned);
void* fopen(const char*, const char*);
size_t fwrite(const void*, size_t, size_t, void*);
int fclose(void*);
double bench_heard(long index);

static id s(const char* t) { return [NSString stringWithUTF8String:t]; }

static AVAssetReader* g_reader;
static AVAssetReaderTrackOutput* g_sound;
static int g_packets, g_wrong, g_calls, g_done;
static volatile int g_playing = -1, g_told;

// Fills the one buffer again and again, as the game does.
static void fill(void* user, void* queue, Buffer* b)
{
    g_calls++;
    if ([g_reader status] != 1 && [g_reader status] != 2) return;
    void* sample = [g_sound copyNextSampleBuffer];
    if (!sample) {
        if (!g_done++) AudioQueueStop(queue, 0);
        return;
    }
    const Packet* at = NULL;
    size_t size = 0;
    void* data = CMSampleBufferGetDataBuffer(sample);
    const size_t bytes = CMBlockBufferGetDataLength(data);
    if (CMSampleBufferGetAudioStreamPacketDescriptionsPtr(sample, &at, &size) != 0 || !at || size % sizeof(Packet) ||
        (long)(size / sizeof(Packet)) != CMSampleBufferGetNumSamples(sample)) g_wrong++;
    if (bytes > b->capacity) {
        Buffer* bigger = NULL;
        AudioQueueAllocateBuffer(queue, (uint32_t)bytes, &bigger);
        if (AudioQueueFreeBuffer(queue, b) != 0) g_wrong++;
        b = bigger;
    }
    CMBlockBufferCopyDataBytes(data, 0, bytes, b->data);
    b->bytes = (uint32_t)bytes;
    for (size_t i = 0; i < size / sizeof(Packet); i++, g_packets++) {
        if (at[i].bytes != (uint32_t)(5 + g_packets) || ((uint8_t*)b->data)[at[i].start] != g_packets) g_wrong++;
    }
    if (AudioQueueEnqueueBuffer(queue, b, (uint32_t)(size / sizeof(Packet)), at) != 0) g_wrong++;
    CFRelease(sample);
}

static void playing(void* user, void* queue, uint32_t property)
{
    uint32_t now = 9, size = 4;
    if (property != 'aqrn' || user != &g_told || AudioQueueGetProperty(queue, property, &now, &size) != 0) g_wrong++;
    g_playing = (int)now;
    g_told++;
}

static AVAsset* loaded(const char* path)
{
    AVAsset* asset = [AVAsset assetWithURL:[NSURL fileURLWithPath:s(path)]];
    void* ready = dispatch_semaphore_create(0);
    [asset loadValuesAsynchronouslyForKeys:[NSArray arrayWithObjects:s("playable"), s("tracks"), s("duration"), nil]
                         completionHandler:^{ dispatch_semaphore_signal(ready); }];
    check(asset && dispatch_semaphore_wait(ready, dispatch_time(0, 10000000000ll)) == 0, "the asset loads");
    return asset;
}

int main(void)
{
    char path[80];
    snprintf(path, sizeof path, "/tmp/mlr_movie_%d.mov", getpid());
    void* f = fopen(path, "wb");
    fwrite("BENCHMOV and nothing else", 1, 25, f);
    fclose(f);

    AVAsset* asset = loaded(path);
    check([asset isKindOfClass:[AVURLAsset class]] && [asset isKindOfClass:[AVAsset class]], "of the class AVURLAsset, a kind of AVAsset");
    NSArray* pictures = [asset tracksWithMediaType:AVMediaTypeVideo];
    NSArray* sounds = [asset tracksWithMediaType:AVMediaTypeAudio];
    check([asset isPlayable] && [pictures count] == 1 && [sounds count] == 1, "with a track of each kind");
    AVAssetTrack* sound = [sounds objectAtIndex:0];
    AVAssetTrack* picture = [pictures objectAtIndex:0];
    check([picture naturalSize].width == 16 && [picture naturalSize].height == 8 && [picture nominalFrameRate] == 60, "size and rate");
    check([picture timeRange].duration.value > 0, "and length");

    id error = nil;
    g_reader = [[AVAssetReader assetReaderWithAsset:asset error:&error] retain];
    g_sound = [[AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:sound outputSettings:nil] retain];
    [g_reader addOutput:g_sound];
    AVAssetReaderTrackOutput* view = [AVAssetReaderTrackOutput
        assetReaderTrackOutputWithTrack:picture
                         outputSettings:[NSDictionary dictionaryWithObject:[NSNumber numberWithUnsignedInt:'2vuy']
                                                                    forKey:kCVPixelBufferPixelFormatTypeKey]];
    [g_reader addOutput:view];

    id format = [[sound formatDescriptions] objectAtIndex:0];
    const StreamDesc* desc = CMAudioFormatDescriptionGetStreamBasicDescription(format);
    check(desc && desc->rate == 48000 && desc->format == 'aac ' && desc->framesPerPacket == 1024 && desc->channels == 2, "the sound's format");
    void* queue = NULL;
    check(AudioQueueNewOutput(desc, &fill, NULL, NULL, NULL, 0, &queue) == 0 && queue, "a queue for it");
    uint32_t size = 0, longest = 0;
    check(AudioQueueGetPropertySize(queue, 'xops', &size) == 0 && size == 4, "size of the longest packet's size");
    check(AudioQueueGetProperty(queue, 'xops', &longest, &size) == 0 && longest >= 256 && longest < 10000, "the longest packet");
    check(AudioQueueGetProperty(queue, 'none', &longest, &size) != 0, "an unknown property is refused");
    size_t cookie_size = 0;
    const void* cookie = CMAudioFormatDescriptionGetMagicCookie(format, &cookie_size);
    check(cookie && cookie_size > 20, "the cookie");
    check(AudioQueueSetProperty(queue, 'aqmc', cookie, (uint32_t)cookie_size) == 0, "is taken");

    check([g_reader startReading], "reading starts");
    Buffer* buffer = NULL;
    AudioQueueAllocateBuffer(queue, 64, &buffer);
    float volume = 0;
    check(AudioQueueSetParameter(queue, 1, 0.25f) == 0 && AudioQueueGetParameter(queue, 1, &volume) == 0 && volume == 0.25f, "the volume");
    AudioQueueAddPropertyListener(queue, 'aqrn', &playing, &g_told);

    int n = 0, right = 1;
    void* sample;
    while ((sample = [view copyNextSampleBuffer])) {
        if (n == 0) {
            check(AudioQueueStart(queue, NULL) == 0, "the queue starts");
            fill(NULL, queue, buffer);
        }
        const CMTime at = CMSampleBufferGetPresentationTimeStamp(sample);
        const double when = at.timescale ? (double)at.value / at.timescale : -1;
        void* image = CMSampleBufferGetImageBuffer(sample);
        if (!image || CFGetTypeID(image) != CVPixelBufferGetTypeID() || CVPixelBufferGetPixelFormatType(image) != '2vuy') { right = 0; break; }
        right &= when > n / 60.0 - 0.002 && when < n / 60.0 + 0.002 && !CVImageBufferGetColorSpace(image);
        CVPixelBufferLockBaseAddress(image, 1);
        const uint8_t* p = CVPixelBufferGetBaseAddress(image);
        const size_t row = CVPixelBufferGetBytesPerRow(image);
        right &= p && row >= 32 && CVPixelBufferGetPlaneCount(image) == 0;
        for (int y = 0; right && y < 8; y++) {
            for (int x = 0; x < 16; x += 2) {
                const uint8_t* q = p + y * row + x * 2;
                right &= q[0] == 100 + n && q[1] == 10 * (n + 1) + x && q[2] == 200 + n && q[3] == 10 * (n + 1) + x + 1;
            }
        }
        CVPixelBufferUnlockBaseAddress(image, 1);
        CFRelease(sample);
        n++;
    }
    check(n == 6 && right, "six pictures, each with its time, as Cb Y Cr Y");

    for (int i = 0; i < 1000 && !(g_done && g_playing == 0); i++) usleep(10000);
    check(g_packets == 24 && !g_wrong, "24 packets of sound, each where its description says");
    check(g_told == 2 && g_playing == 0, "the listener hears of the start and of the end");
    // 24 packets of 1024 frames, at a quarter of the volume, through the output's gain of 2.
    int in_order = bench_heard(-1) == 24 * 1024;
    for (int i = 0; i < 24 * 1024; i++) {
        const double want = (i / 1024 + 1) / 64.0 * 0.25 * 2;
        const double got = bench_heard(i);
        if (got < want - 0.001 || got > want + 0.001) in_order = 0;
    }
    printf("     %d frames heard\n", (int)bench_heard(-1));
    check(in_order && bench_heard(-2) == 0.5, "all of it is heard, in order, to its end");
    check(AudioQueueDispose(queue, 1) == 0, "the queue goes");

    // A file that is no movie: the player is told, and does not wait.
    f = fopen(path, "wb");
    fwrite("nothing of the kind", 1, 19, f);
    fclose(f);
    asset = loaded(path);
    AVAssetReader* reader = [AVAssetReader assetReaderWithAsset:asset error:&error];
    check([[asset tracksWithMediaType:AVMediaTypeAudio] count] == 0, "no sound in a file that is no movie");
    (void)reader;
    unlink(path);
    return finish();
}
