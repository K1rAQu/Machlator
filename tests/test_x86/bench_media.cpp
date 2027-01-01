// A stand-in for the phone's media functions (extractor, decoders, sound output): one made-up movie, enough to follow a
// program's movie player from its file to its pictures and its sound.
//
// A file that begins with "BENCHMOV" holds 6 pictures of 16 x 8 at 60 a second and 24 packets of sound, "AAC" at 48000 Hz in
// two channels. Picture n: brightness 10 * (n + 1) + column, Cb 100 + n, Cr 200 + n. Packet n is 5 + n bytes long, begins
// with the byte n, and decodes to 1024 frames of (n + 1) / 64 on the left and half of it on the right.
#include <aaudio/AAudio.h>
#include <media/NdkImageReader.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "media/game_recorder.hpp"

// No recorder here.
std::atomic<bool> machlator::media::recorder::g_tapping{false};
void machlator::media::recorder::tap_sound_now(const void*, const float*, uint32_t, uint32_t, uint32_t) {}
void machlator::media::recorder::tap_sound_now(const void*, const int16_t*, uint32_t, uint32_t, uint32_t) {}

#define KEY(NAME, TEXT) extern "C" const char* AMEDIAFORMAT_KEY_##NAME = TEXT;
KEY(BIT_RATE, "bitrate") KEY(CHANNEL_COUNT, "channel-count") KEY(COLOR_FORMAT, "color-format") KEY(COLOR_RANGE, "color-range")
KEY(COLOR_STANDARD, "color-standard") KEY(DISPLAY_HEIGHT, "display-height") KEY(DISPLAY_WIDTH, "display-width")
KEY(DURATION, "durationUs") KEY(FRAME_RATE, "frame-rate") KEY(HEIGHT, "height") KEY(LANGUAGE, "language")
KEY(MAX_INPUT_SIZE, "max-input-size") KEY(MIME, "mime") KEY(PCM_ENCODING, "pcm-encoding") KEY(SAMPLE_RATE, "sample-rate")
KEY(SLICE_HEIGHT, "slice-height") KEY(STRIDE, "stride") KEY(WIDTH, "width")

struct AMediaFormat {
    std::map<std::string, int64_t> numbers;
    std::map<std::string, std::string> texts;
};

namespace {
constexpr int kPictures = 6, kPackets = 24, kWidth = 16, kHeight = 8;
constexpr uint8_t kSetup[] = {0x11, 0x90};  // AAC LC, 48000 Hz, two channels

struct Heard {
    std::mutex mtx;
    std::vector<float> left;  // what came out of the last stream, silence left out
    float right_over_left = 0.0f;
} g_heard;
}  // namespace

// The frames heard; at `index` >= 0 the left sample there; -2: right over left of the last one.
double bench_heard(long index) {
    std::lock_guard lock(g_heard.mtx);
    if (index == -2) return g_heard.right_over_left;
    if (index < 0) return static_cast<double>(g_heard.left.size());
    return index < static_cast<long>(g_heard.left.size()) ? g_heard.left[index] : 0.0;
}

struct AMediaExtractor {
    int track = -1;  // 0 pictures, 1 sound
    int at = 0;
    int count() const { return track == 0 ? kPictures : kPackets; }
    bool there() const { return track >= 0 && at < count(); }
};
struct AMediaCodec {
    bool video = false, running = false, format_told = false, ended = false;
    std::vector<uint8_t> in = std::vector<uint8_t>(4096);
    struct Out {
        std::vector<uint8_t> bytes;
        AMediaCodecBufferInfo info;
    };
    std::deque<Out> out;
    Out held;
};
struct AAudioStreamBuilderStruct {
    int32_t channels = 2, rate = 48000;
    AAudioStream_dataCallback fn = nullptr;
    void* user = nullptr;
};
struct AAudioStreamStruct {
    AAudioStreamBuilderStruct set;
    std::atomic<bool> runs{false}, closed{false};
    std::thread thread;
};

extern "C" {
// --- AMediaFormat ---
AMediaFormat* AMediaFormat_new() { return new AMediaFormat; }
media_status_t AMediaFormat_delete(AMediaFormat* f) { delete f; return AMEDIA_OK; }
const char* AMediaFormat_toString(AMediaFormat*) { return "bench"; }
bool AMediaFormat_getInt64(AMediaFormat* f, const char* k, int64_t* v) {
    const auto i = f->numbers.find(k);
    if (i == f->numbers.end()) return false;
    *v = i->second;
    return true;
}
bool AMediaFormat_getInt32(AMediaFormat* f, const char* k, int32_t* v) {
    int64_t wide = 0;
    if (!AMediaFormat_getInt64(f, k, &wide)) return false;
    *v = static_cast<int32_t>(wide);
    return true;
}
bool AMediaFormat_getFloat(AMediaFormat*, const char*, float*) { return false; }
bool AMediaFormat_getString(AMediaFormat* f, const char* k, const char** v) {
    const auto i = f->texts.find(k);
    if (i == f->texts.end()) return false;
    *v = i->second.c_str();
    return true;
}
bool AMediaFormat_getBuffer(AMediaFormat* f, const char* k, void** p, size_t* n) {
    const auto i = f->texts.find(k);
    if (i == f->texts.end()) return false;
    *p = i->second.data();
    *n = i->second.size();
    return true;
}
void AMediaFormat_setInt32(AMediaFormat* f, const char* k, int32_t v) { f->numbers[k] = v; }
void AMediaFormat_setString(AMediaFormat* f, const char* k, const char* v) { f->texts[k] = v; }
void AMediaFormat_setBuffer(AMediaFormat* f, const char* k, const void* p, size_t n) { f->texts[k].assign(static_cast<const char*>(p), n); }

// --- AMediaExtractor ---
AMediaExtractor* AMediaExtractor_new() { return new AMediaExtractor; }
media_status_t AMediaExtractor_delete(AMediaExtractor* e) { delete e; return AMEDIA_OK; }
media_status_t AMediaExtractor_setDataSourceFd(AMediaExtractor*, int fd, off64_t offset, off64_t) {
    char head[8] = {};
    return pread64(fd, head, 8, offset) == 8 && std::memcmp(head, "BENCHMOV", 8) == 0 ? AMEDIA_OK : AMEDIA_ERROR_UNSUPPORTED;
}
size_t AMediaExtractor_getTrackCount(AMediaExtractor*) { return 2; }
AMediaFormat* AMediaExtractor_getTrackFormat(AMediaExtractor*, size_t track) {
    auto* f = new AMediaFormat;
    if (track == 0) {
        f->texts["mime"] = "video/avc";
        f->numbers = {{"width", kWidth}, {"height", kHeight}, {"frame-rate", 60}, {"durationUs", kPictures * 1000000 / 60}};
    } else {
        f->texts["mime"] = "audio/mp4a-latm";
        f->texts["csd-0"].assign(reinterpret_cast<const char*>(kSetup), sizeof(kSetup));
        f->numbers = {{"sample-rate", 48000}, {"channel-count", 2}, {"bitrate", 128000}, {"durationUs", int64_t{kPackets} * 1024 * 1000000 / 48000}};
    }
    return f;
}
media_status_t AMediaExtractor_selectTrack(AMediaExtractor* e, size_t track) { e->track = static_cast<int>(track); return AMEDIA_OK; }
media_status_t AMediaExtractor_seekTo(AMediaExtractor* e, int64_t, SeekMode) { e->at = 0; return AMEDIA_OK; }
int AMediaExtractor_getSampleTrackIndex(AMediaExtractor* e) { return e->there() ? e->track : -1; }
int64_t AMediaExtractor_getSampleTime(AMediaExtractor* e) {
    return !e->there() ? -1 : e->track == 0 ? int64_t{e->at} * 1000000 / 60 : int64_t{e->at} * 1024 * 1000000 / 48000;
}
ssize_t AMediaExtractor_getSampleSize(AMediaExtractor* e) { return e->there() ? 5 + e->at : -1; }
ssize_t AMediaExtractor_readSampleData(AMediaExtractor* e, uint8_t* to, size_t room) {
    const ssize_t n = AMediaExtractor_getSampleSize(e);
    if (n < 0 || static_cast<size_t>(n) > room) return -1;
    std::memset(to, e->at, static_cast<size_t>(n));
    return n;
}
bool AMediaExtractor_advance(AMediaExtractor* e) { if (e->there()) ++e->at; return e->there(); }

// --- AMediaCodec ---
AMediaCodec* AMediaCodec_createDecoderByType(const char* mime) {
    auto* c = new AMediaCodec;
    c->video = std::strncmp(mime, "video/", 6) == 0;
    return c;
}
media_status_t AMediaCodec_delete(AMediaCodec* c) { delete c; return AMEDIA_OK; }
media_status_t AMediaCodec_configure(AMediaCodec* c, const AMediaFormat* f, ANativeWindow*, AMediaCrypto*, uint32_t) {
    if (c->video) return AMEDIA_OK;
    const auto setup = f->texts.find("csd-0");  // as a phone: no AAC without its setup
    return setup != f->texts.end() && setup->second == std::string(reinterpret_cast<const char*>(kSetup), sizeof(kSetup)) ? AMEDIA_OK
                                                                                                                       : AMEDIA_ERROR_UNKNOWN;
}
media_status_t AMediaCodec_start(AMediaCodec* c) { c->running = true; return AMEDIA_OK; }
media_status_t AMediaCodec_stop(AMediaCodec* c) { c->running = false; return AMEDIA_OK; }
media_status_t AMediaCodec_flush(AMediaCodec* c) { c->out.clear(); c->ended = false; return AMEDIA_OK; }
media_status_t AMediaCodec_getName(AMediaCodec*, char** name) { *name = strdup("bench"); return AMEDIA_OK; }
void AMediaCodec_releaseName(AMediaCodec*, char* name) { free(name); }
ssize_t AMediaCodec_dequeueInputBuffer(AMediaCodec* c, int64_t) { return c->running && !c->ended && c->out.size() < 3 ? 0 : -1; }
uint8_t* AMediaCodec_getInputBuffer(AMediaCodec* c, size_t, size_t* room) { *room = c->in.size(); return c->in.data(); }
media_status_t AMediaCodec_queueInputBuffer(AMediaCodec* c, size_t, off_t, size_t n, uint64_t time, uint32_t flags) {
    AMediaCodec::Out o{};
    const int number = c->in[0];
    if (flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
        c->ended = true;
        o.info.flags = AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM;
    } else if (n != static_cast<size_t>(5 + number)) {
        return AMEDIA_ERROR_UNKNOWN;  // not a whole packet
    } else if (c->video) {
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < kWidth; ++x) o.bytes.push_back(static_cast<uint8_t>(10 * (number + 1) + x));
        }
        for (int i = 0; i < kWidth / 2 * kHeight / 2; ++i) {
            o.bytes.push_back(static_cast<uint8_t>(100 + number));
            o.bytes.push_back(static_cast<uint8_t>(200 + number));
        }
    } else {
        o.bytes.resize(1024 * 4);
        for (int f = 0; f < 1024; ++f) {
            const int16_t v[2] = {static_cast<int16_t>(512 * (number + 1)), static_cast<int16_t>(256 * (number + 1))};
            std::memcpy(o.bytes.data() + f * 4, v, 4);
        }
    }
    o.info.size = static_cast<int32_t>(o.bytes.size());
    o.info.presentationTimeUs = static_cast<int64_t>(time);
    c->out.push_back(std::move(o));
    return AMEDIA_OK;
}
ssize_t AMediaCodec_dequeueOutputBuffer(AMediaCodec* c, AMediaCodecBufferInfo* info, int64_t) {
    if (c->out.empty()) return AMEDIACODEC_INFO_TRY_AGAIN_LATER;
    if (!c->format_told) {
        c->format_told = true;
        return AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED;
    }
    c->held = std::move(c->out.front());
    c->out.pop_front();
    *info = c->held.info;
    return 0;
}
uint8_t* AMediaCodec_getOutputBuffer(AMediaCodec* c, size_t, size_t* n) { *n = c->held.bytes.size(); return c->held.bytes.data(); }
AMediaFormat* AMediaCodec_getOutputFormat(AMediaCodec* c) {
    auto* f = new AMediaFormat;
    if (c->video) f->numbers = {{"color-format", 21}, {"stride", kWidth}, {"slice-height", kHeight}};
    else f->numbers = {{"sample-rate", 48000}, {"channel-count", 2}};
    return f;
}
media_status_t AMediaCodec_releaseOutputBuffer(AMediaCodec*, size_t, bool) { return AMEDIA_OK; }
media_status_t AImageReader_new(int32_t, int32_t, int32_t, int32_t, AImageReader**) { return AMEDIA_ERROR_UNKNOWN; }  // byte buffers
void AImageReader_delete(AImageReader*) {}

// --- AAudio: a stream asks for 10 ms every 2 ms ---
const char* AAudio_convertResultToText(aaudio_result_t) { return "bench"; }
aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder** b) { *b = new AAudioStreamBuilder; return AAUDIO_OK; }
aaudio_result_t AAudioStreamBuilder_delete(AAudioStreamBuilder* b) { delete b; return AAUDIO_OK; }
void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder* b, int32_t n) { b->channels = n; }
void AAudioStreamBuilder_setSampleRate(AAudioStreamBuilder* b, int32_t n) { b->rate = n; }
void AAudioStreamBuilder_setContentType(AAudioStreamBuilder*, aaudio_content_type_t) {}
void AAudioStreamBuilder_setDirection(AAudioStreamBuilder*, aaudio_direction_t) {}
void AAudioStreamBuilder_setErrorCallback(AAudioStreamBuilder*, AAudioStream_errorCallback, void*) {}
void AAudioStreamBuilder_setFormat(AAudioStreamBuilder*, aaudio_format_t) {}
void AAudioStreamBuilder_setFramesPerDataCallback(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder*, aaudio_performance_mode_t) {}
void AAudioStreamBuilder_setSharingMode(AAudioStreamBuilder*, aaudio_sharing_mode_t) {}
void AAudioStreamBuilder_setUsage(AAudioStreamBuilder*, aaudio_usage_t) {}
void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder* b, AAudioStream_dataCallback fn, void* user) { b->fn = fn; b->user = user; }
aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder* b, AAudioStream** out) {
    auto* s = *out = new AAudioStream;
    s->set = *b;
    {
        std::lock_guard lock(g_heard.mtx);
        g_heard.left.clear();
    }
    s->thread = std::thread([s] {
        std::vector<float> piece(480 * static_cast<size_t>(s->set.channels));
        while (!s->closed) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            if (!s->runs || !s->set.fn) continue;
            s->set.fn(s, s->set.user, piece.data(), 480);
            std::lock_guard lock(g_heard.mtx);
            for (int f = 0; f < 480; ++f) {
                const float l = piece[f * s->set.channels], r = piece[f * s->set.channels + s->set.channels - 1];
                if (l == 0.0f && r == 0.0f) continue;
                g_heard.left.push_back(l);
                g_heard.right_over_left = r / l;
            }
        }
    });
    return AAUDIO_OK;
}
aaudio_result_t AAudioStream_close(AAudioStream* s) {
    s->closed = true;
    if (s->thread.joinable()) s->thread.join();
    delete s;
    return AAUDIO_OK;
}
aaudio_result_t AAudioStream_requestStart(AAudioStream* s) { s->runs = true; return AAUDIO_OK; }
aaudio_result_t AAudioStream_requestStop(AAudioStream* s) { s->runs = false; return AAUDIO_OK; }
aaudio_result_t AAudioStream_requestPause(AAudioStream* s) { s->runs = false; return AAUDIO_OK; }
aaudio_result_t AAudioStream_requestFlush(AAudioStream*) { return AAUDIO_OK; }
aaudio_result_t AAudioStream_setBufferSizeInFrames(AAudioStream*, int32_t n) { return n; }
int32_t AAudioStream_getBufferSizeInFrames(AAudioStream*) { return 960; }
int32_t AAudioStream_getBufferCapacityInFrames(AAudioStream*) { return 960; }
int32_t AAudioStream_getChannelCount(AAudioStream* s) { return s->set.channels; }
int32_t AAudioStream_getFramesPerBurst(AAudioStream*) { return 480; }
int32_t AAudioStream_getFramesPerDataCallback(AAudioStream*) { return 480; }
int32_t AAudioStream_getSampleRate(AAudioStream* s) { return s->set.rate; }
int32_t AAudioStream_getXRunCount(AAudioStream*) { return 0; }
aaudio_result_t AAudioStream_write(AAudioStream*, const void*, int32_t n, int64_t) { return n; }
}
