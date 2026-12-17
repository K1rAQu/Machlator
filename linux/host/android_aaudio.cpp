// AAudio on the Linux host, on PulseAudio's simple API (PipeWire's pulse server in DroidDeck's guest).
//
// The runtime's audio (runtime/audio/audio_shim.cpp, runtime/frameworks/av_media.cpp) is written against AAudio. Only
// what it calls is here: output streams, float or 16-bit samples, a data callback (one feeding thread per stream) or
// blocking writes. libpulse-simple is opened at run time: without it every stream fails to open and the game runs
// silent instead of not starting.
#include <aaudio/AAudio.h>
#include <dlfcn.h>
#include <pulse/simple.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace {

struct PulseApi {
    decltype(&pa_simple_new) new_ = nullptr;
    decltype(&pa_simple_write) write = nullptr;
    decltype(&pa_simple_flush) flush = nullptr;
    decltype(&pa_simple_free) free_ = nullptr;
    bool ok = false;
};

const PulseApi& pulse() {
    static const PulseApi api = [] {
        PulseApi a;
        void* h = dlopen("libpulse-simple.so.0", RTLD_NOW | RTLD_LOCAL);
        if (!h) {
            std::fprintf(stderr, "machlator: libpulse-simple.so.0 not found (%s): no sound\n", dlerror());
            return a;
        }
        a.new_ = reinterpret_cast<decltype(&pa_simple_new)>(dlsym(h, "pa_simple_new"));
        a.write = reinterpret_cast<decltype(&pa_simple_write)>(dlsym(h, "pa_simple_write"));
        a.flush = reinterpret_cast<decltype(&pa_simple_flush)>(dlsym(h, "pa_simple_flush"));
        a.free_ = reinterpret_cast<decltype(&pa_simple_free)>(dlsym(h, "pa_simple_free"));
        a.ok = a.new_ && a.write && a.flush && a.free_;
        return a;
    }();
    return api;
}

// PulseAudio's default channel maps stop at 8 channels; wider game layouts are folded to stereo.
constexpr int32_t kMaxPulseChannels = 8;
constexpr int32_t kDefaultBurst = 480;  // 10 ms at 48 kHz

}  // namespace

struct AAudioStreamBuilderStruct {
    int32_t sample_rate = 48000;
    int32_t channels = 2;
    aaudio_format_t format = AAUDIO_FORMAT_PCM_FLOAT;
    int32_t frames_per_callback = 0;
    AAudioStream_dataCallback data_cb = nullptr;
    void* data_user = nullptr;
    AAudioStream_errorCallback error_cb = nullptr;
    void* error_user = nullptr;
};

struct AAudioStreamStruct {
    AAudioStreamBuilderStruct cfg;
    pa_simple* pa = nullptr;
    int32_t out_channels = 2;
    int32_t burst = kDefaultBurst;
    std::mutex mu;  // start / stop / close
    std::thread feeder;
    std::atomic<bool> running{false};
    std::atomic<bool> failed{false};
    std::vector<float> render;
    std::vector<uint8_t> out;

    size_t in_sample_bytes() const { return cfg.format == AAUDIO_FORMAT_PCM_I16 ? 2 : 4; }

    // Writes `frames` frames of the stream's own layout to PulseAudio, folding channels when there are too many.
    bool push(const void* data, int32_t frames) {
        const size_t sb = in_sample_bytes();
        const void* src = data;
        size_t bytes = static_cast<size_t>(frames) * static_cast<size_t>(cfg.channels) * sb;
        if (out_channels != cfg.channels) {
            out.resize(static_cast<size_t>(frames) * static_cast<size_t>(out_channels) * sb);
            for (int32_t f = 0; f < frames; ++f) {
                const auto* in = static_cast<const uint8_t*>(data) + static_cast<size_t>(f) * cfg.channels * sb;
                std::memcpy(out.data() + static_cast<size_t>(f) * out_channels * sb, in, out_channels * sb);
            }
            src = out.data();
            bytes = out.size();
        }
        int err = 0;
        if (pulse().write(pa, src, bytes, &err) < 0) {
            if (!failed.exchange(true)) std::fprintf(stderr, "machlator: pa_simple_write failed (%d)\n", err);
            return false;
        }
        return true;
    }

    void feed() {
        render.resize(static_cast<size_t>(burst) * static_cast<size_t>(cfg.channels) * 2);
        while (running.load(std::memory_order_acquire)) {
            const aaudio_data_callback_result_t r =
                cfg.data_cb(this, cfg.data_user, render.data(), burst);
            if (r != AAUDIO_CALLBACK_RESULT_CONTINUE) break;
            if (!push(render.data(), burst)) {
                if (cfg.error_cb) cfg.error_cb(this, cfg.error_user, AAUDIO_ERROR_DISCONNECTED);
                break;
            }
        }
        running.store(false, std::memory_order_release);
    }

    void stop_feeder() {
        running.store(false, std::memory_order_release);
        if (feeder.joinable()) {
            if (feeder.get_id() == std::this_thread::get_id()) {
                feeder.detach();
            } else {
                feeder.join();
            }
        }
    }
};

extern "C" {

aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder** builder) {
    *builder = new AAudioStreamBuilderStruct();
    return AAUDIO_OK;
}

aaudio_result_t AAudioStreamBuilder_delete(AAudioStreamBuilder* builder) {
    delete builder;
    return AAUDIO_OK;
}

void AAudioStreamBuilder_setDirection(AAudioStreamBuilder*, aaudio_direction_t) {}
void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder*, aaudio_performance_mode_t) {}
void AAudioStreamBuilder_setSharingMode(AAudioStreamBuilder*, aaudio_sharing_mode_t) {}
void AAudioStreamBuilder_setUsage(AAudioStreamBuilder*, aaudio_usage_t) {}
void AAudioStreamBuilder_setContentType(AAudioStreamBuilder*, aaudio_content_type_t) {}

void AAudioStreamBuilder_setSampleRate(AAudioStreamBuilder* b, int32_t rate) {
    if (rate > 0) b->sample_rate = rate;
}
void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder* b, int32_t channels) {
    if (channels > 0) b->channels = channels;
}
void AAudioStreamBuilder_setFormat(AAudioStreamBuilder* b, aaudio_format_t format) { b->format = format; }
void AAudioStreamBuilder_setFramesPerDataCallback(AAudioStreamBuilder* b, int32_t frames) {
    b->frames_per_callback = frames;
}
void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder* b, AAudioStream_dataCallback cb, void* user) {
    b->data_cb = cb;
    b->data_user = user;
}
void AAudioStreamBuilder_setErrorCallback(AAudioStreamBuilder* b, AAudioStream_errorCallback cb, void* user) {
    b->error_cb = cb;
    b->error_user = user;
}

aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder* b, AAudioStream** stream) {
    *stream = nullptr;
    if (!pulse().ok) return AAUDIO_ERROR_UNAVAILABLE;
    if (b->format != AAUDIO_FORMAT_PCM_FLOAT && b->format != AAUDIO_FORMAT_PCM_I16) return AAUDIO_ERROR_INVALID_FORMAT;
    auto* s = new AAudioStreamStruct();
    s->cfg = *b;
    s->out_channels = b->channels > kMaxPulseChannels ? 2 : b->channels;
    s->burst = b->frames_per_callback > 0 ? b->frames_per_callback : std::max(64, b->sample_rate / 100);
    pa_sample_spec ss{};
    ss.format = b->format == AAUDIO_FORMAT_PCM_I16 ? PA_SAMPLE_S16LE : PA_SAMPLE_FLOAT32LE;
    ss.rate = static_cast<uint32_t>(b->sample_rate);
    ss.channels = static_cast<uint8_t>(s->out_channels);
    const uint32_t frame_bytes = static_cast<uint32_t>(s->out_channels) * (ss.format == PA_SAMPLE_S16LE ? 2u : 4u);
    pa_buffer_attr attr{};
    attr.maxlength = static_cast<uint32_t>(-1);
    attr.tlength = frame_bytes * static_cast<uint32_t>(s->burst) * 4;
    attr.prebuf = static_cast<uint32_t>(-1);
    attr.minreq = frame_bytes * static_cast<uint32_t>(s->burst);
    attr.fragsize = static_cast<uint32_t>(-1);
    int err = 0;
    s->pa = pulse().new_(nullptr, "Machlator", PA_STREAM_PLAYBACK, nullptr, "game", &ss, nullptr, &attr, &err);
    if (!s->pa) {
        std::fprintf(stderr, "machlator: pa_simple_new(%d Hz, %d ch) failed (%d)\n", b->sample_rate, s->out_channels,
                     err);
        delete s;
        return AAUDIO_ERROR_UNAVAILABLE;
    }
    *stream = s;
    return AAUDIO_OK;
}

aaudio_result_t AAudioStream_requestStart(AAudioStream* s) {
    std::lock_guard lock(s->mu);
    if (!s->cfg.data_cb || s->running.load()) return AAUDIO_OK;
    if (s->feeder.joinable()) s->feeder.join();
    s->running.store(true, std::memory_order_release);
    s->feeder = std::thread([s] { s->feed(); });
    return AAUDIO_OK;
}

aaudio_result_t AAudioStream_requestPause(AAudioStream* s) {
    std::lock_guard lock(s->mu);
    s->stop_feeder();
    return AAUDIO_OK;
}

aaudio_result_t AAudioStream_requestStop(AAudioStream* s) { return AAudioStream_requestPause(s); }

aaudio_result_t AAudioStream_requestFlush(AAudioStream* s) {
    int err = 0;
    pulse().flush(s->pa, &err);
    return AAUDIO_OK;
}

aaudio_result_t AAudioStream_close(AAudioStream* s) {
    {
        std::lock_guard lock(s->mu);
        s->stop_feeder();
    }
    if (s->pa) pulse().free_(s->pa);
    delete s;
    return AAUDIO_OK;
}

aaudio_result_t AAudioStream_write(AAudioStream* s, const void* buffer, int32_t frames, int64_t) {
    if (frames <= 0) return 0;
    return s->push(buffer, frames) ? frames : AAUDIO_ERROR_DISCONNECTED;
}

int32_t AAudioStream_getSampleRate(AAudioStream* s) { return s->cfg.sample_rate; }
int32_t AAudioStream_getChannelCount(AAudioStream* s) { return s->cfg.channels; }
int32_t AAudioStream_getFramesPerBurst(AAudioStream* s) { return s->burst; }
int32_t AAudioStream_getFramesPerDataCallback(AAudioStream* s) {
    return s->cfg.frames_per_callback > 0 ? s->cfg.frames_per_callback : AAUDIO_UNSPECIFIED;
}

const char* AAudio_convertResultToText(aaudio_result_t r) {
    switch (r) {
        case AAUDIO_OK: return "AAUDIO_OK";
        case AAUDIO_ERROR_DISCONNECTED: return "AAUDIO_ERROR_DISCONNECTED";
        case AAUDIO_ERROR_UNAVAILABLE: return "AAUDIO_ERROR_UNAVAILABLE";
        case AAUDIO_ERROR_INVALID_FORMAT: return "AAUDIO_ERROR_INVALID_FORMAT";
        case AAUDIO_ERROR_NO_MEMORY: return "AAUDIO_ERROR_NO_MEMORY";
        case AAUDIO_ERROR_INTERNAL: return "AAUDIO_ERROR_INTERNAL";
        default: return "AAUDIO_ERROR";
    }
}

}  // extern "C"
