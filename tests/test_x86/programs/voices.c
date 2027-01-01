// Sounds as a game's XAudio2 layer plays them on a Mac: an output graph whose converter asks the program for the mix, and for
// each sound a small graph of its own, varispeed -> converter, which the mix pulls with AudioUnitRender.
#include "bench.h"
typedef struct { uint32_t type, subtype, maker, flags, mask; } Description;
typedef struct {
    double rate;
    uint32_t format, flags, bytesPerPacket, framesPerPacket, bytesPerFrame, channels, bits, reserved;
} StreamDesc;
typedef struct { uint32_t channels, bytes; void* data; } Buffer;
typedef struct { uint32_t count; Buffer b[2]; } List;
typedef struct { double sampleTime; uint64_t hostTime; double rateScalar; uint64_t wordClock; unsigned char smpte[24]; uint32_t flags, reserved; } Stamp;
typedef int32_t (*Render)(void* user, uint32_t* flags, const Stamp* t, uint32_t bus, uint32_t frames, List* out);
typedef struct { Render proc; void* user; } Callback;
int32_t NewAUGraph(void** g);
int32_t DisposeAUGraph(void* g);
int32_t AUGraphOpen(void* g);
int32_t AUGraphInitialize(void* g);
int32_t AUGraphStart(void* g);
int32_t AUGraphStop(void* g);
int32_t AUGraphAddNode(void* g, const Description* d, int32_t* node);
int32_t AUGraphNodeInfo(void* g, int32_t node, Description* d, void** unit);
int32_t AUGraphConnectNodeInput(void* g, int32_t from, uint32_t out, int32_t to, uint32_t in);
int32_t AudioUnitSetProperty(void* u, uint32_t prop, uint32_t scope, uint32_t elem, const void* data, uint32_t size);
int32_t AudioUnitGetProperty(void* u, uint32_t prop, uint32_t scope, uint32_t elem, void* data, uint32_t* size);
int32_t AudioUnitSetParameter(void* u, uint32_t id, uint32_t scope, uint32_t elem, float value, uint32_t offset);
int32_t AudioUnitReset(void* u, uint32_t scope, uint32_t elem);
int32_t AudioUnitRender(void* u, uint32_t* flags, const Stamp* t, uint32_t bus, uint32_t frames, List* out);
int usleep(uint32_t);
double bench_heard(long);
#define FOUR(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))
enum { STREAM_FORMAT = 8, MAX_FRAMES = 14, TAIL = 20, SET_CALLBACK = 23, QUALITY = 26, INPUT = 1, OUTPUT = 2 };
static const StreamDesc kPlanar = {48000, FOUR('l', 'p', 'c', 'm'), 0x29, 4, 1, 4, 2, 32, 0};
static const StreamDesc kInterleaved = {48000, FOUR('l', 'p', 'c', 'm'), 0x9, 8, 1, 8, 2, 32, 0};

// A sound: left counts up in steps of 1/16384, right is the same, below zero.
typedef struct {
    void *graph, *vari, *conv;
    int32_t at, length;
    volatile int ended;
    int32_t bad;
} Voice;
static int32_t source(void* user, uint32_t* flags, const Stamp* t, uint32_t bus, uint32_t frames, List* out)
{
    Voice* v = user;
    (void)flags; (void)t; (void)bus;
    if (out->count != 2 || out->b[0].bytes < frames * 4) v->bad++;
    for (uint32_t i = 0; i < frames; i++, v->at++) {
        const float s = v->at < v->length ? (float)(v->at + 1) / 16384 : 0;
        ((float*)out->b[0].data)[i] = s;
        ((float*)out->b[1].data)[i] = -s;
    }
    if (v->at >= v->length) v->ended = 1;
    return 0;
}
static void* unit_of(void* graph, uint32_t type, uint32_t subtype, int32_t* node)
{
    const Description d = {type, subtype, FOUR('a', 'p', 'p', 'l'), 0, 0};
    void* unit = 0;
    if (AUGraphAddNode(graph, &d, node) || AUGraphNodeInfo(graph, *node, 0, &unit)) return 0;
    return unit;
}
static int voice_make(Voice* v, int32_t length)
{
    int32_t vari, conv, bad = 0;
    const uint32_t quality = 0x60;
    const Callback cb = {source, v};
    memset(v, 0, sizeof(*v));
    v->length = length;
    bad |= NewAUGraph(&v->graph) | AUGraphOpen(v->graph);
    v->vari = unit_of(v->graph, FOUR('a', 'u', 'f', 'c'), FOUR('v', 'a', 'r', 'i'), &vari);
    bad |= AudioUnitSetProperty(v->vari, STREAM_FORMAT, OUTPUT, 0, &kPlanar, sizeof(kPlanar));
    bad |= AudioUnitSetProperty(v->vari, STREAM_FORMAT, INPUT, 0, &kPlanar, sizeof(kPlanar));
    bad |= AudioUnitSetProperty(v->vari, QUALITY, 0, 0, &quality, 4);
    v->conv = unit_of(v->graph, FOUR('a', 'u', 'f', 'c'), FOUR('c', 'o', 'n', 'v'), &conv);
    bad |= AudioUnitSetProperty(v->conv, STREAM_FORMAT, OUTPUT, 0, &kInterleaved, sizeof(kInterleaved));
    bad |= AudioUnitSetProperty(v->conv, STREAM_FORMAT, INPUT, 0, &kPlanar, sizeof(kPlanar));
    bad |= AudioUnitSetProperty(v->vari, SET_CALLBACK, INPUT, 0, &cb, sizeof(cb));
    bad |= AUGraphConnectNodeInput(v->graph, vari, 0, conv, 0);
    bad |= AUGraphInitialize(v->graph);
    return !bad && v->vari && v->conv && v->vari != v->conv;
}
static int32_t pull(Voice* v, uint32_t frames, float* out)
{
    Stamp t;
    List l;
    uint32_t flags = 0;
    memset(&t, 0, sizeof(t));
    t.flags = 1;
    l.count = 1;
    l.b[0].channels = 2;
    l.b[0].bytes = frames * 8;
    l.b[0].data = out;
    return AudioUnitRender(v->conv, &flags, &t, 0, frames, &l);
}

static Voice g_played;
static volatile int32_t g_error, g_mixes;
static int32_t mix(void* user, uint32_t* flags, const Stamp* t, uint32_t bus, uint32_t frames, List* out)
{
    (void)user; (void)flags; (void)t; (void)bus;
    g_mixes++;
    if (out->count != 1 || out->b[0].bytes != frames * 8) g_error = -1;
    if (g_played.ended) {
        memset(out->b[0].data, 0, frames * 8);
        return 0;
    }
    const int32_t e = pull(&g_played, frames, out->b[0].data);
    if (e) g_error = e;
    return 0;
}

int main(void)
{
    static float out[2048];
    Voice v;
    check(voice_make(&v, 1000), "a sound's graph: varispeed and converter");
    check(pull(&v, 256, out) == 0, "AudioUnitRender pulls the chain");
    int same = 1;
    for (int i = 0; i < 256; i++) same &= out[2 * i] == (float)(i + 1) / 16384 && out[2 * i + 1] == -out[2 * i];
    check(same && !v.bad, "every frame of both channels, unchanged");
    double tail = 0;
    uint32_t size = 8;
    check(AudioUnitGetProperty(v.vari, TAIL, 0, 0, &tail, &size) == 0 && size == 8 && tail >= 0 && tail < 0.01, "the varispeed's tail time");
    check(AudioUnitSetParameter(v.vari, 0, 0, 0, 2.0f, 0) == 0 && pull(&v, 256, out) == 0, "at twice the rate");
    const float step = out[2 * 101] - out[2 * 100];
    check(step > 1.99f / 16384 && step < 2.01f / 16384, "every second frame's height");
    for (int i = 0; i < 10 && !v.ended; i++) pull(&v, 256, out);
    check(v.ended && v.at < 1600, "the sound comes to its end");
    check(AudioUnitReset(v.vari, 0, 0) == 0 && AudioUnitReset(v.conv, 0, 0) == 0, "AudioUnitReset");
    v.at = 0;
    v.ended = 0;
    AudioUnitSetParameter(v.vari, 0, 0, 0, 1.0f, 0);
    check(pull(&v, 256, out) == 0 && out[0] == 1.0f / 16384 && out[510] == 256.0f / 16384, "played again from its beginning");
    check(DisposeAUGraph(v.graph) == 0, "the graph goes");

    void* graph = 0;
    int32_t output, mixer, conv;
    const Callback cb = {mix, 0};
    const uint32_t most = 4096;
    check(voice_make(&g_played, 4800), "the sound to hear");
    NewAUGraph(&graph);
    AUGraphOpen(graph);
    void* const o = unit_of(graph, FOUR('a', 'u', 'o', 'u'), FOUR('d', 'e', 'f', ' '), &output);
    void* const m = unit_of(graph, FOUR('a', 'u', 'm', 'x'), FOUR('m', 'x', 'm', 'x'), &mixer);
    void* const c = unit_of(graph, FOUR('a', 'u', 'f', 'c'), FOUR('c', 'o', 'n', 'v'), &conv);
    check(o && m && c, "the output's graph");
    AudioUnitSetProperty(o, STREAM_FORMAT, INPUT, 0, &kPlanar, sizeof(kPlanar));
    AudioUnitSetProperty(m, STREAM_FORMAT, OUTPUT, 0, &kPlanar, sizeof(kPlanar));
    AudioUnitSetProperty(m, STREAM_FORMAT, INPUT, 0, &kPlanar, sizeof(kPlanar));
    AudioUnitSetProperty(c, MAX_FRAMES, 0, 0, &most, 4);
    AudioUnitSetProperty(c, STREAM_FORMAT, OUTPUT, 0, &kPlanar, sizeof(kPlanar));
    AudioUnitSetProperty(c, STREAM_FORMAT, INPUT, 0, &kInterleaved, sizeof(kInterleaved));
    check(AudioUnitSetProperty(c, SET_CALLBACK, INPUT, 0, &cb, sizeof(cb)) == 0, "the mix as the converter's callback");
    check(AUGraphConnectNodeInput(graph, mixer, 0, output, 0) == 0 && AUGraphConnectNodeInput(graph, conv, 0, mixer, 0) == 0, "converter -> mixer -> output");
    check(AUGraphInitialize(graph) == 0 && AUGraphStart(graph) == 0, "the output starts");
    for (int i = 0; i < 2000 && !g_played.ended; i++) usleep(1000);
    usleep(20000);
    check(g_played.ended && g_error == 0 && g_mixes >= 10, "the output asks for the mix, the mix for the sound");
    check(bench_heard(-1) == 4800, "all of it is heard");
    // the runtime plays everything at twice its height
    check(bench_heard(1000) == 2 * 1001.0 / 16384 && bench_heard(-2) == -1.0, "in order, each channel on its side");
    check(AUGraphStop(graph) == 0 && DisposeAUGraph(graph) == 0 && DisposeAUGraph(g_played.graph) == 0, "stopped and gone");
    return finish();
}
