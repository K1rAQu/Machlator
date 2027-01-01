// What a small game needs beside pictures, from an i386 program: sound through an output unit (found the way of before 10.6
// and the way of after it) whose callback is the program's, a queue of sound buffers, OpenAL, and zlib with its stream of
// 4-byte pointers.
#include "mac32.h"

typedef struct { uint32_t type, subtype, maker, flags, mask; } Description;
typedef struct { double rate; uint32_t format, flags, packet, frames, frame, channels, bits, reserved; } Format;
typedef struct { uint32_t channels, bytes; void* data; } Buffer;
typedef struct { uint32_t count; Buffer b[1]; } List;
typedef struct { double sample; uint64_t host; double scalar; uint64_t word; unsigned char smpte[24]; uint32_t flags, reserved; } Stamp;
typedef int (*Render)(void* user, uint32_t* flags, const Stamp* t, uint32_t bus, uint32_t frames, List* out);
typedef struct { Render proc; void* user; } Callback;
_Static_assert(sizeof(Format) == 40 && sizeof(Callback) == 8 && sizeof(Buffer) == 12 && sizeof(Stamp) == 64, "i386 layouts");
void* FindNextComponent(void*, Description*);
int OpenAComponent(void*, void**);
short CloseComponent(void*);
void* AudioComponentFindNext(void*, const Description*);
int AudioComponentInstanceNew(void*, void**);
int AudioComponentInstanceDispose(void*);
int AudioUnitInitialize(void*);
int AudioUnitSetProperty(void*, uint32_t, uint32_t, uint32_t, const void*, uint32_t);
int AudioOutputUnitStart(void*);
int AudioOutputUnitStop(void*);
int AudioUnitRender(void*, uint32_t*, const Stamp*, uint32_t, uint32_t, List*);
int NewAUGraph(void**);
int DisposeAUGraph(void*);
int AUGraphOpen(void*);
int AUGraphInitialize(void*);
int AUGraphStart(void*);
int AUGraphStop(void*);
int AUGraphAddNode(void*, const Description*, int*);
int AUGraphNodeInfo(void*, int, Description*, void**);
int AUGraphConnectNodeInput(void*, int, uint32_t, int, uint32_t);
int AUGraphSetNodeInputCallback(void*, int, uint32_t, const Callback*);
int AUGraphAddRenderNotify(void*, Render, void*);
int AUGraphRemoveRenderNotify(void*, Render, void*);

typedef struct { uint32_t capacity; void* data; uint32_t size; void* user; uint32_t packets; void* p; uint32_t n; } QueueBuffer;
int AudioQueueNewOutput(const Format*, void (*)(void*, void*, QueueBuffer*), void*, void*, void*, uint32_t, void**);
int AudioQueueAllocateBuffer(void*, uint32_t, QueueBuffer**);
int AudioQueueEnqueueBuffer(void*, QueueBuffer*, uint32_t, const void*);
int AudioQueueStart(void*, const Stamp*);
int AudioQueueDispose(void*, unsigned char);

void* alcOpenDevice(const char*);
char alcCloseDevice(void*);
void* alcCreateContext(void*, const int*);
char alcMakeContextCurrent(void*);
void alcDestroyContext(void*);
const char* alcGetString(void*, int);
void* alGetProcAddress(const char*);
int alGetError(void);
void alGenBuffers(int, uint32_t*);
void alBufferData(uint32_t, int, const void*, int, int);
void alGenSources(int, uint32_t*);
void alSource3f(uint32_t, int, float, float, float);
void alGetSource3f(uint32_t, int, float*, float*, float*);
void alSourcei(uint32_t, int, int);
void alGetSourcei(uint32_t, int, int*);

typedef struct {
    const unsigned char* next_in;
    uint32_t avail_in, total_in;
    unsigned char* next_out;
    uint32_t avail_out, total_out;
    const char* msg;
    void *state, *zalloc, *zfree, *opaque;
    int data_type;
    uint32_t adler, reserved;
} Stream;
_Static_assert(sizeof(Stream) == 56, "zlib's stream on i386");
int deflateInit_(Stream*, int, const char*, int);
int deflate(Stream*, int);
int deflateEnd(Stream*);
int inflateInit2_(Stream*, int, const char*, int);
int inflate(Stream*, int);
int inflateEnd(Stream*);
uint32_t crc32(uint32_t, const unsigned char*, uint32_t);
const char* zlibVersion(void);
int usleep(uint32_t);

enum { STREAM_FORMAT = 8, SET_CALLBACK = 23, INPUT = 1 };
static const Format kFloats = {48000, 'lpcm', 0x9, 8, 1, 8, 2, 32, 0};
static const Format kShorts = {44100, 'lpcm', 0xC, 4, 1, 4, 2, 16, 0};
static volatile int g_calls, g_bad, g_refills;

static int render(void* user, uint32_t* flags, const Stamp* t, uint32_t bus, uint32_t frames, List* out)
{
    if (user != &g_calls || !flags || !t || bus || !frames || out->count != 1 || out->b[0].bytes != frames * 8) g_bad++;
    float* s = out->b[0].data;
    for (uint32_t i = 0; i < frames * 2; i++) s[i] = 0.0f;
    g_calls++;
    return 0;
}
static int plays(void* unit)
{
    const Callback cb = {render, (void*)&g_calls};
    g_calls = g_bad = 0;
    int bad = AudioUnitSetProperty(unit, STREAM_FORMAT, INPUT, 0, &kFloats, sizeof(kFloats));
    bad |= AudioUnitSetProperty(unit, SET_CALLBACK, INPUT, 0, &cb, sizeof(cb));
    bad |= AudioUnitInitialize(unit) | AudioOutputUnitStart(unit);
    for (int i = 0; i < 200 && g_calls < 3; i++) usleep(10000);
    bad |= AudioOutputUnitStop(unit);
    return !bad && !g_bad && g_calls >= 3;
}
// A graph as Unreal Engine 3 has it: a mixer before the output, each of whose inputs asks the program through a callback in
// a structure of two 4-byte words.
static volatile int g_before, g_after;
static int mixed(void* user, uint32_t* flags, const Stamp* t, uint32_t bus, uint32_t frames, List* out)
{
    if (user != (void*)&g_before || !t || !frames || !out || !out->count || !out->b[0].data) g_bad++;
    if (*flags & 4) g_before++;
    if (*flags & 8) g_after++;
    return 0;
}
static int planar(void* user, uint32_t* flags, const Stamp* t, uint32_t bus, uint32_t frames, List* out)
{
    Buffer* b = out->b;
    if (user != (void*)&g_calls || !flags || !t || bus != 1 || !frames || out->count != 2 || b[1].bytes != frames * 4) g_bad++;
    for (uint32_t i = 0; i < frames; i++) ((float*)b[0].data)[i] = ((float*)b[1].data)[i] = 0.25f;
    g_calls++;
    return 0;
}
static void graph_plays(void)
{
    static const Format kPlanar = {48000, 'lpcm', 0x29, 4, 1, 4, 2, 32, 0};
    const Description kinds[2] = {{'auou', 'def ', 'appl', 0, 0}, {'aumx', 'mcmx', 'appl', 0, 0}};
    Description said = {0};
    void *graph = NULL, *units[2] = {NULL, NULL};
    int node[2] = {0, 0};
    check(NewAUGraph(&graph) == 0 && graph && AUGraphOpen(graph) == 0, "a graph");
    for (int i = 0; i < 2; i++) {
        check(AUGraphAddNode(graph, &kinds[i], &node[i]) == 0 && AUGraphNodeInfo(graph, node[i], &said, &units[i]) == 0 && units[i] &&
                  said.type == kinds[i].type, "a unit in it");
    }
    check(units[0] != units[1] && AUGraphConnectNodeInput(graph, node[1], 0, node[0], 0) == 0, "the mixer before the output");
    const uint32_t inputs = 2;
    int bad = AudioUnitSetProperty(units[1], 11, INPUT, 0, &inputs, 4);
    bad |= AudioUnitSetProperty(units[1], STREAM_FORMAT, INPUT, 1, &kPlanar, sizeof(kPlanar));
    bad |= AudioUnitSetProperty(units[1], STREAM_FORMAT, 2, 0, &kPlanar, sizeof(kPlanar));
    const Callback cb = {planar, (void*)&g_calls};
    check(!bad && AUGraphSetNodeInputCallback(graph, node[1], 1, &cb) == 0, "the program's callback at the mixer's second input");
    check(AUGraphAddRenderNotify(graph, mixed, (void*)&g_before) == 0, "told of every buffer");
    g_calls = g_bad = 0;
    check(AUGraphInitialize(graph) == 0 && AUGraphStart(graph) == 0, "it starts");
    for (int i = 0; i < 200 && (g_calls < 3 || g_after < 3); i++) usleep(10000);
    check(g_calls >= 3 && g_before >= 3 && g_after >= 3 && !g_bad, "the mixer asks for its samples, told before and after");
    check(AUGraphStop(graph) == 0 && AUGraphRemoveRenderNotify(graph, mixed, (void*)&g_before) == 0, "stopped, no longer told");

    // the program takes the mix itself
    static float left[256], right[256];
    struct { uint32_t count; Buffer b[2]; } l = {2, {{1, sizeof(left), left}, {1, sizeof(right), right}}};
    Stamp t;
    uint32_t flags = 0;
    memset(&t, 0, sizeof(t));
    t.flags = 1;
    const int was = g_calls;
    check(AudioUnitRender(units[1], &flags, &t, 0, 256, (List*)&l) == 0 && g_calls > was && !g_bad && left[200] == 0.25f && right[255] == 0.25f &&
              l.b[1].bytes == sizeof(right) && l.b[1].data == right, "AudioUnitRender into the program's own buffers");
    check(DisposeAUGraph(graph) == 0, "the graph goes");
}
static void refill(void* user, void* queue, QueueBuffer* b)
{
    if (user != (void*)&g_refills || b->capacity != 4096) g_bad++;
    memset(b->data, 0, 4096);
    b->size = 4096;
    AudioQueueEnqueueBuffer(queue, b, 0, NULL);
    g_refills++;
}

int main(int argc, char** argv, char** envp)
{
    Description want = {'auou', 'def ', 'appl', 0, 0};
    void *unit = NULL, *queue = NULL;
    void* old = FindNextComponent(NULL, &want);
    check(old && OpenAComponent(old, &unit) == 0 && unit, "an output unit from the Component Manager");
    check(plays(unit), "it asks the program for its samples");
    check(CloseComponent(unit) == 0, "closed");
    unit = NULL;
    check(AudioComponentInstanceNew(AudioComponentFindNext(NULL, &want), &unit) == 0 && unit, "an output unit as an audio component");
    check(plays(unit) && AudioComponentInstanceDispose(unit) == 0, "it plays as well");
    graph_plays();

    g_bad = 0;
    check(AudioQueueNewOutput(&kShorts, refill, (void*)&g_refills, NULL, NULL, 0, &queue) == 0 && queue, "a queue");
    QueueBuffer* b[2] = {NULL, NULL};
    for (int i = 0; i < 2; i++) {
        check(AudioQueueAllocateBuffer(queue, 4096, &b[i]) == 0 && b[i] && b[i]->capacity == 4096, "a buffer of it");
        refill((void*)&g_refills, queue, b[i]);
    }
    check(AudioQueueStart(queue, NULL) == 0, "started");
    for (int i = 0; i < 200 && g_refills < 5; i++) usleep(10000);
    check(g_refills >= 5 && !g_bad, "its buffers come back to be filled");
    check(AudioQueueDispose(queue, 1) == 0, "ended");

    void* device = alcOpenDevice(NULL);
    void* context = alcCreateContext(device, NULL);
    check(device && context && alcMakeContextCurrent(context) && strlen(alcGetString(NULL, 0x1004)) > 0, "OpenAL");
    uint32_t source = 0, buffer = 0;
    float x = 0, y = 0, z = 0;
    int bound = 0;
    static short sound[64];
    alGenSources(1, &source);
    alGenBuffers(1, &buffer);
    alBufferData(buffer, 0x1101, sound, sizeof(sound), 22050);
    alSource3f(source, 0x1004, 1.5f, -2.0f, 3.25f);
    alGetSource3f(source, 0x1004, &x, &y, &z);
    alSourcei(source, 0x1009, (int)buffer);
    alGetSourcei(source, 0x1009, &bound);
    check(alGetError() == 0 && x == 1.5f && y == -2.0f && z == 3.25f && bound == (int)buffer, "a source with its place and buffer");
    int (*error)(void) = (int (*)(void))alGetProcAddress("alGetError");
    alSourcei(0xdead, 0x1009, 0);
    check(error && error() == 0xA001 && !alGetProcAddress("alNoSuchThing"), "a function by its name");
    alcMakeContextCurrent(NULL);
    alcDestroyContext(context);
    check(alcCloseDevice(device), "closed");

    static unsigned char text[5000], packed[6000], back[5000];
    for (int i = 0; i < 5000; i++) text[i] = (unsigned char)("a mac program of thirty-two bits "[i % 33] + (i % 257 == 0));
    Stream s;
    memset(&s, 0, sizeof(s));
    check(zlibVersion()[0] == '1' && deflateInit_(&s, 6, zlibVersion(), sizeof(s)) == 0, "zlib");
    s.next_in = text; s.avail_in = sizeof(text); s.next_out = packed; s.avail_out = sizeof(packed);
    check(deflate(&s, 4) == 1 && s.total_in == 5000 && s.next_out == packed + s.total_out && deflateEnd(&s) == 0, "packed");
    uint32_t size = s.total_out;
    memset(&s, 0, sizeof(s));
    check(inflateInit2_(&s, 15, zlibVersion(), sizeof(s)) == 0, "a stream to unpack");
    int r = 0, rounds = 0;
    s.next_in = packed;
    while (r == 0 && rounds++ < 1000) {  // in small pieces: the state lies in the host's stream between the calls
        s.avail_in = size - s.total_in < 7 ? size - s.total_in : 7;
        s.next_out = back + s.total_out;
        s.avail_out = 5000 - s.total_out;
        r = inflate(&s, 0);
    }
    check(r == 1 && s.total_out == 5000 && inflateEnd(&s) == 0, "unpacked piece by piece");
    check(crc32(0, back, 5000) == crc32(0, text, 5000), "the same bytes");
    return done();
}
