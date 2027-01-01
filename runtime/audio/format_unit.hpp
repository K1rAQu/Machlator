#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "audio_abi.hpp"
#include "audio_mixer.hpp"
#include "audio_resampler.hpp"
#include "pi_mutex.hpp"

// Apple's audio units that take one sound and give it on: the converter ('aufc' 'conv'), the one with a playback rate ('vari')
// and, with the sound unchanged, effects and the matrix mixer. A unit asks its callback, or the unit connected to it, for
// what it needs; AudioUnitRender asks the last unit of such a chain. Feral's XAudio2 plays every sound through a chain of its
// own that nothing but AudioUnitRender pulls: as long as that call was refused, Deus Ex and Sleeping Dogs were silent and no
// sound of theirs ever came to its end.

namespace machlator::audio {

constexpr int32_t kAUNoConnectionError = -10876;
constexpr uint32_t kAUPropLatency = 12;
constexpr uint32_t kAUPropMaxFramesPerSlice = 14;
constexpr uint32_t kAUPropTailTime = 20;
constexpr uint32_t kAUPropMakeConnection = 1;

// One float sample of -1..1 as one of the readable formats. `p` need not be aligned.
inline void put_pcm_sample(const StreamDesc& d, uint8_t* p, float v) {
    const uint32_t n = d.mBitsPerChannel / 8;
    uint8_t raw[8];
    if (d.mFormatFlags & kFmtFlagFloat) {
        const double wide = v;
        std::memcpy(raw, n == 8 ? static_cast<const void*>(&wide) : &v, n);
    } else {
        const double full = static_cast<double>(1U << (d.mBitsPerChannel - 1));
        const double x = std::clamp(std::nearbyint(static_cast<double>(v) * full), -full, full - 1.0);
        auto u = static_cast<uint32_t>(static_cast<int32_t>(x));
        if (!(d.mFormatFlags & kFmtFlagSignedInt)) u ^= 1U << (d.mBitsPerChannel - 1);
        for (uint32_t i = 0; i < n; ++i) raw[i] = static_cast<uint8_t>(u >> (8 * i));
    }
    for (uint32_t i = 0; i < n; ++i) p[i] = raw[(d.mFormatFlags & kFmtFlagBigEndian) ? n - 1 - i : i];
}

class FormatUnit {
public:
    enum class Kind { Plain, Converter, Varispeed };
    static constexpr int32_t kNotHandled = MixerUnit::kNotHandled;

    // What another unit gives: frames laid out as `want`.
    struct Source {
        int32_t (*render)(void* self, const StreamDesc& want, uint32_t* flags, const AudioTimeStamp* ts, uint32_t frames,
                          AudioBufferList* abl, int depth) = nullptr;
        double (*rate)(void* self) = nullptr;  // 0: whatever is wanted
        void* self = nullptr;
    };

    explicit FormatUnit(Kind kind) : kind_(kind) { (void)SincTables::get(); }

    // --- Properties and parameters (any thread, the callbacks included) ---
    int32_t set_property(uint32_t prop, uint32_t scope, const void* data, uint32_t size) {
        if (prop == kAUPropStreamFormat) {
            StreamDesc d;
            if (!data || size < sizeof(d)) return kAUInvalidPropertyValueError;
            std::memcpy(&d, data, sizeof(d));
            if (!is_readable_pcm(d) || !(d.mSampleRate >= 1000.0 && d.mSampleRate <= 384000.0)) return MixerUnit::kFormatError;
            std::lock_guard lock(mtx_);
            (scope == kAUScopeOutput ? set_.out : set_.in) = d;
            (scope == kAUScopeOutput ? set_.out_set : set_.in_set) = true;
            ++set_.serial;
            return 0;
        }
        if (prop == kAUPropSampleRate) {
            double r;
            if (!data || size < sizeof(r)) return kAUInvalidPropertyValueError;
            std::memcpy(&r, data, sizeof(r));
            if (!(r >= 1000.0 && r <= 384000.0)) return kAUInvalidPropertyValueError;
            std::lock_guard lock(mtx_);
            (scope == kAUScopeOutput ? set_.out : set_.in).mSampleRate = r;
            (scope == kAUScopeOutput ? set_.out_set : set_.in_set) = true;
            ++set_.serial;
            return 0;
        }
        if (prop == kAUPropMaxFramesPerSlice) {
            uint32_t n;
            if (!data || size < sizeof(n)) return kAUInvalidPropertyValueError;
            std::memcpy(&n, data, sizeof(n));
            if (n == 0) return kAUInvalidPropertyValueError;
            std::lock_guard lock(mtx_);
            set_.slice = std::min(n, kMaxFramesPerSlice);
            return 0;
        }
        return kNotHandled;
    }
    // Copies the value to `out` (at least 40 bytes) and its size to `size`.
    int32_t get_property(uint32_t prop, uint32_t scope, void* out, uint32_t& size) const {
        const auto put = [&](const auto& v) {
            std::memcpy(out, &v, sizeof(v));
            size = sizeof(v);
            return 0;
        };
        std::lock_guard lock(mtx_);
        const StreamDesc& d = scope == kAUScopeOutput ? set_.out : set_.in;
        switch (prop) {
            case kAUPropStreamFormat: return put(d);
            case kAUPropSampleRate: return put(d.mSampleRate);
            case kAUPropMaxFramesPerSlice: return put(set_.slice);
            // What is still to come once the input is over: the frames the rate change holds back.
            case kAUPropTailTime:
            case kAUPropLatency: return put(kind_ == Kind::Plain ? 0.0 : static_cast<double>(SincTables::kAfter) / set_.in.mSampleRate);
            default: return kNotHandled;
        }
    }
    int32_t set_parameter(uint32_t id, uint32_t scope, float v) {
        if (kind_ != Kind::Varispeed || scope != kAUScopeGlobal || id > 1) return 0;
        if (!std::isfinite(v)) return kAUInvalidPropertyValueError;
        const float rate = id == 1 ? std::exp2(v / 1200.0f) : v;  // 1: the same in cents
        rate_.store(std::clamp(rate, 1.0f / 256.0f, 64.0f), std::memory_order_relaxed);
        return 0;
    }
    int32_t get_parameter(uint32_t id, uint32_t scope, float& out) const {
        if (kind_ != Kind::Varispeed || scope != kAUScopeGlobal || id > 1) return kAUInvalidParameterError;
        const float rate = rate_.load(std::memory_order_relaxed);
        out = id == 1 ? 1200.0f * std::log2(rate) : rate;
        return 0;
    }

    // The game frees what the old callback reads once one of these is back.
    void set_callback(const CallbackStruct& s) {
        change([&](Settings& set) {
            set.proc = s.proc;
            set.refcon = s.refcon;
            set.source = {};
        });
    }
    void set_source(const Source& s) {
        const double rate = s.render && s.rate ? s.rate(s.self) : 0.0;
        change([&](Settings& set) {
            set.proc = nullptr;
            set.refcon = nullptr;
            set.source = s;
            // A connection gives the unit the format of what comes in, as far as the game named none.
            if (rate > 0.0 && !set.in_set) set.in.mSampleRate = rate;
        });
    }
    void forget_source(const void* self) {
        {
            std::lock_guard lock(mtx_);
            if (set_.source.self != self) return;
        }
        set_source({});
    }
    void reset() { reset_.store(true, std::memory_order_release); }
    void add_notify(const CallbackStruct& s) {
        std::lock_guard lock(mtx_);
        notifies_.push_back(s);
    }
    void remove_notify(const CallbackStruct& s) {
        std::lock_guard lock(mtx_);
        std::erase_if(notifies_, [&](const CallbackStruct& n) { return n.proc == s.proc && n.refcon == s.refcon; });
    }
    // Once nothing renders it any more.
    void release() {
        set_source({});
        if (thread_.load() == std::this_thread::get_id()) return;  // from its own callback: what it uses stays
        std::lock_guard busy(render_mtx_);
        rs_.release();
        rs_ready_ = false;
        std::vector<uint8_t>().swap(input_);
        std::vector<float>().swap(planes_);
        std::vector<uint8_t>().swap(own_);
        std::lock_guard lock(mtx_);
        notifies_.clear();
    }

    // The rate it gives sound at; 0: whatever is wanted.
    double out_rate() const {
        Source source;
        {
            std::lock_guard lock(mtx_);
            if (set_.out_set) return set_.out.mSampleRate;
            if (set_.in_set) return set_.in.mSampleRate;
            source = set_.source;
        }
        return source.render && source.rate ? source.rate(source.self) : 0.0;
    }
    StreamDesc out_format() const {
        std::lock_guard lock(mtx_);
        return set_.out_set || !set_.in_set || kind_ != Kind::Plain ? set_.out : set_.in;
    }
    static int32_t render_as_source(void* self, const StreamDesc& want, uint32_t* flags, const AudioTimeStamp* ts, uint32_t frames,
                                    AudioBufferList* abl, int depth) {
        return static_cast<FormatUnit*>(self)->render(want, flags, ts, frames, abl, depth);
    }
    static double rate_as_source(void* self) { return static_cast<FormatUnit*>(self)->out_rate(); }
    Source as_source() { return {&render_as_source, &rate_as_source, this}; }
    // For a mixer's bus.
    MixerUnit::Source as_bus_source() {
        return {[](void* self, float* left, float* right, uint32_t frames, uint64_t host_time, int depth) {
                    struct {
                        uint32_t n;
                        AudioBuffer b[2];
                    } list{2, {{1, frames * 4, left}, {1, frames * 4, right}}};
                    auto* const u = static_cast<FormatUnit*>(self);
                    StreamDesc want = default_stream_desc();
                    if (const double r = u->out_rate(); r > 0.0) want.mSampleRate = r;
                    AudioTimeStamp ts{};
                    ts.mHostTime = host_time;
                    ts.mFlags = 0x2;  // HostTimeValid
                    uint32_t flags = 0;
                    if (u->render(want, &flags, &ts, frames, reinterpret_cast<AudioBufferList*>(&list), depth) == 0) return;
                    std::memset(left, 0, frames * sizeof(float));
                    std::memset(right, 0, frames * sizeof(float));
                },
                &rate_as_source, this};
    }
    // A mixer as what plays into a unit.
    static Source mixer_source(MixerUnit* mixer) {
        return {[](void* self, const StreamDesc& want, uint32_t*, const AudioTimeStamp* ts, uint32_t frames, AudioBufferList* abl, int depth) -> int32_t {
                    float left[MixerUnit::kSlice], right[MixerUnit::kSlice];
                    float* const planes[2] = {left, right};
                    for (uint32_t done = 0; done < frames;) {
                        const uint32_t n = std::min(frames - done, MixerUnit::kSlice);
                        static_cast<MixerUnit*>(self)->render(left, right, n, ts ? ts->mHostTime : 0, depth);
                        write(want, abl, done, n, planes, 2);
                        done += n;
                    }
                    return 0;
                },
                [](void* self) { return static_cast<MixerUnit*>(self)->out_rate(); }, mixer};
    }

    // Puts `frames` frames, laid out as `want`, into the buffers of `abl`; a buffer without memory gets the unit's own, which
    // stays valid until the next call. One thread at a time, as on a Mac; a second one waits.
    int32_t render(const StreamDesc& want, uint32_t* flags, const AudioTimeStamp* ts, uint32_t frames, AudioBufferList* abl, int depth = 0) {
        if (!abl || !is_readable_pcm(want)) return -50;
        if (depth > 16) return kAUNoConnectionError;  // units feeding each other in a circle
        std::lock_guard busy(render_mtx_);
        Settings s;
        {
            std::lock_guard lock(mtx_);
            s = set_;
            if (!s.proc && !s.source.render) return kAUNoConnectionError;
            thread_.store(std::this_thread::get_id());
            rendering_.store(true);
        }
        const Mark mark{*this};
        const bool planar = (want.mFormatFlags & kFmtFlagNonInterleaved) != 0;
        const uint32_t out_ch = want.mChannelsPerFrame;
        const uint32_t sample = pcm_sample_bytes(want);
        const uint32_t frame = planar ? sample : sample * out_ch;
        auto* const buffers = buffers_of(abl);
        const uint32_t n_buffers = std::min(abl->mNumberBuffers, planar ? out_ch : 1U);
        const size_t bytes = static_cast<size_t>(frames) * frame;
        for (uint32_t b = 0; b < n_buffers; ++b) {
            if (!buffers[b].mData) {
                if (own_.size() < bytes * n_buffers) own_.resize(bytes * n_buffers);
                buffers[b].mData = own_.data() + bytes * b;
            } else if (buffers[b].mDataByteSize < bytes) {
                return -50;
            }
            buffers[b].mDataByteSize = static_cast<uint32_t>(bytes);
            buffers[b].mNumberChannels = planar ? 1 : out_ch;
        }
        AudioTimeStamp now{};
        if (ts) now = *ts;
        else now.mFlags = 0x1;
        notify(kRenderFlagPreRender, now, frames, abl);
        const int32_t err = fill(s, want, flags, now, frames, abl, depth);
        if (err == 0) notify(kRenderFlagPostRender, now, frames, abl);
        return err;
    }

private:
    struct Settings {
        AURenderCallback proc = nullptr;
        void* refcon = nullptr;
        Source source;
        uint64_t serial = 0;  // another one: another sound or format
        StreamDesc in = default_stream_desc(), out = default_stream_desc();
        bool in_set = false, out_set = false;  // named by the game
        uint32_t slice = kMaxFramesPerSlice;   // frames asked for at once
    };
    struct Mark {
        FormatUnit& u;
        ~Mark() {
            u.thread_.store(std::thread::id{});
            u.rendering_.store(false);
        }
    };
    struct List {  // an AudioBufferList with room for every channel
        alignas(16) uint8_t bytes[8 + sizeof(AudioBuffer) * kMaxRenderChannels];
        AudioBufferList* get() { return reinterpret_cast<AudioBufferList*>(bytes); }
    };
    static AudioBuffer* buffers_of(AudioBufferList* abl) {
        return reinterpret_cast<AudioBuffer*>(reinterpret_cast<uint8_t*>(abl) + 8);
    }
    static bool same_layout(const StreamDesc& a, const StreamDesc& b) {
        return a.mFormatFlags == b.mFormatFlags && a.mBitsPerChannel == b.mBitsPerChannel && a.mChannelsPerFrame == b.mChannelsPerFrame &&
               pcm_sample_bytes(a) == pcm_sample_bytes(b);
    }

    template <typename F>
    void change(F&& f) {
        {
            std::lock_guard lock(mtx_);
            f(set_);
            ++set_.serial;
        }
        if (thread_.load() == std::this_thread::get_id()) return;  // from the callback itself there is nothing to wait for
        for (int i = 0; i < 200 && rendering_.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    void notify(uint32_t when, const AudioTimeStamp& ts, uint32_t frames, AudioBufferList* abl) {
        CallbackStruct list[8];
        size_t n;
        {
            std::lock_guard lock(mtx_);
            n = std::min<size_t>(notifies_.size(), 8);
            std::copy_n(notifies_.begin(), n, list);
        }
        for (size_t i = 0; i < n; ++i) {
            uint32_t flags = when;
            list[i].proc(list[i].refcon, &flags, &ts, 0, frames, abl);
        }
    }
    // Asks for `frames` frames laid out as `format`.
    static int32_t ask(const Settings& s, const StreamDesc& format, uint32_t* flags, const AudioTimeStamp& ts, uint32_t frames,
                       AudioBufferList* abl, int depth) {
        if (s.source.render) return s.source.render(s.source.self, format, flags, &ts, frames, abl, depth + 1);
        return s.proc(s.refcon, flags, &ts, 0, frames, abl);
    }

    int32_t fill(const Settings& s, const StreamDesc& want, uint32_t* flags, const AudioTimeStamp& ts, uint32_t frames, AudioBufferList* abl,
                 int depth) {
        // The callback's own format; without one it gives what the unit is asked for.
        StreamDesc in = s.in;
        if (!s.in_set) {
            in = want;
            if (s.source.render && kind_ != Kind::Plain) in.mSampleRate = s.in.mSampleRate;
        }
        const double out_rate = s.out_set ? s.out.mSampleRate : want.mSampleRate;
        double step = kind_ == Kind::Plain ? 1.0 : in.mSampleRate / out_rate;
        if (kind_ == Kind::Varispeed) step *= rate_.load(std::memory_order_relaxed);
        step = std::clamp(step, 1.0 / 256.0, 64.0);
        if (seen_ != s.serial || reset_.exchange(false, std::memory_order_acquire)) {
            seen_ = s.serial;
            rs_ready_ = false;
            sample_time_ = 0.0;
        }
        uint32_t given = 0;
        uint32_t* const f = flags ? flags : &given;
        // Nothing to change: straight into the buffers. The rate of a varispeed may change in the middle of a sound, which
        // then needs the frames before.
        if (kind_ != Kind::Varispeed && step == 1.0 && !rs_ready_ && same_layout(in, want) && frames <= s.slice &&
            abl->mNumberBuffers >= ((want.mFormatFlags & kFmtFlagNonInterleaved) ? want.mChannelsPerFrame : 1U)) {
            return straight(s, in, f, ts, frames, abl, depth);
        }

        const uint32_t ch = in.mChannelsPerFrame;
        if (!rs_ready_ || rs_.channels() != ch) {
            rs_.init(ch);
            rs_ready_ = true;
        }
        bool heard = false;
        for (uint32_t done = 0; done < frames;) {
            const uint32_t n = std::min(frames - done, kPart);
            for (uint32_t need; (need = rs_.frames_needed(n, step)) > 0;) {
                if (const int32_t err = take(s, in, ts, std::min(need, s.slice), depth, heard); err != 0) return err;
            }
            if (planes_.size() < static_cast<size_t>(ch) * kPart) planes_.resize(static_cast<size_t>(ch) * kPart);
            float* at[kMaxRenderChannels];
            for (uint32_t c = 0; c < ch; ++c) at[c] = planes_.data() + static_cast<size_t>(c) * kPart;
            rs_.pull(at, n, step);
            write(want, abl, done, n, at, ch);
            done += n;
        }
        if (!heard) idle_ = std::min(idle_ + frames, 1U << 20);
        else idle_ = 0;
        // Silence only once the last frames of the sound before it are out too.
        if (idle_ > 64 + frames) *f |= kRenderFlagOutputIsSilence;
        return 0;
    }
    int32_t straight(const Settings& s, const StreamDesc& in, uint32_t* flags, const AudioTimeStamp& ts, uint32_t frames,
                     AudioBufferList* abl, int depth) {
        auto* const buffers = buffers_of(abl);
        const uint32_t n = std::min(abl->mNumberBuffers, kMaxRenderChannels);
        void* mine[kMaxRenderChannels];
        for (uint32_t b = 0; b < n; ++b) {
            mine[b] = buffers[b].mData;
            std::memset(mine[b], 0, buffers[b].mDataByteSize);
        }
        const uint32_t bytes = buffers[0].mDataByteSize;
        uint32_t f = 0;
        const int32_t err = ask(s, in, &f, ts, frames, abl, depth);
        for (uint32_t b = 0; b < n; ++b) {
            void* const got = buffers[b].mData;  // the callback may have put its own
            const uint32_t have = got ? std::min(buffers[b].mDataByteSize, bytes) : 0;
            if (err != 0 || (f & kRenderFlagOutputIsSilence)) std::memset(mine[b], 0, bytes);
            else if (got && got != mine[b]) std::memmove(mine[b], got, have);
            buffers[b].mData = mine[b];
            buffers[b].mDataByteSize = bytes;
        }
        *flags |= f & kRenderFlagOutputIsSilence;
        return err;
    }
    // `frames` frames of the input into the resampler.
    int32_t take(const Settings& s, const StreamDesc& in, const AudioTimeStamp& ts, uint32_t frames, int depth, bool& heard) {
        const bool planar = (in.mFormatFlags & kFmtFlagNonInterleaved) != 0;
        const uint32_t ch = in.mChannelsPerFrame;
        const uint32_t sample = pcm_sample_bytes(in);
        const size_t frame = planar ? sample : static_cast<size_t>(sample) * ch;
        const size_t bytes = frame * frames;
        const uint32_t n = planar ? ch : 1;
        const size_t apart = (bytes + 63) & ~size_t{63};
        if (input_.size() < apart * n + 64) input_.resize(apart * n + 64);
        uint8_t* const mem = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(input_.data()) + 63) & ~uintptr_t{63});
        std::memset(mem, 0, apart * n);
        List list;
        auto* const abl = list.get();
        auto* const buffers = buffers_of(abl);
        abl->mNumberBuffers = n;
        for (uint32_t b = 0; b < n; ++b) buffers[b] = {planar ? 1 : ch, static_cast<uint32_t>(bytes), mem + apart * b};
        AudioTimeStamp t = ts;
        t.mSampleTime = sample_time_;
        t.mFlags |= 0x1;
        uint32_t flags = 0;
        const int32_t err = ask(s, in, &flags, t, frames, abl, depth);
        if (err != 0) return err;
        sample_time_ += frames;
        const bool silent = (flags & kRenderFlagOutputIsSilence) != 0;
        heard |= !silent;
        for (uint32_t c = 0; c < ch; ++c) {
            float* const out = rs_.space(c, frames);
            const auto& b = buffers[planar ? c : 0];
            const auto have = static_cast<uint32_t>(silent || !b.mData ? 0 : std::min<size_t>(frames, b.mDataByteSize / frame));
            if (have) read_pcm_samples(in, static_cast<const uint8_t*>(b.mData) + (planar ? 0 : static_cast<size_t>(c) * sample), frame, have, out);
            std::fill(out + have, out + frames, 0.0f);
        }
        rs_.commit(frames);
        return 0;
    }
    // One channel goes to all, others each to its own, as an AudioConverter does it.
    static void write(const StreamDesc& want, AudioBufferList* abl, uint32_t at, uint32_t n, float* const* in, uint32_t in_ch) {
        const bool planar = (want.mFormatFlags & kFmtFlagNonInterleaved) != 0;
        const uint32_t ch = want.mChannelsPerFrame;
        const uint32_t sample = pcm_sample_bytes(want);
        const size_t frame = planar ? sample : static_cast<size_t>(sample) * ch;
        const bool plain = (want.mFormatFlags & (kFmtFlagFloat | kFmtFlagBigEndian)) == kFmtFlagFloat && want.mBitsPerChannel == 32;
        for (uint32_t c = 0; c < ch; ++c) {
            if (planar && c >= abl->mNumberBuffers) break;
            uint8_t* p = static_cast<uint8_t*>(buffers_of(abl)[planar ? c : 0].mData) + at * frame + (planar ? 0 : static_cast<size_t>(c) * sample);
            const float* const from = in_ch == 1 ? in[0] : c < in_ch ? in[c] : nullptr;
            if (plain && from) {
                if (frame == sizeof(float)) std::memcpy(p, from, n * sizeof(float));
                else for (uint32_t f = 0; f < n; ++f, p += frame) std::memcpy(p, from + f, sizeof(float));
            } else {
                for (uint32_t f = 0; f < n; ++f, p += frame) put_pcm_sample(want, p, from ? from[f] : 0.0f);
            }
        }
    }

    static constexpr uint32_t kPart = 1024;  // frames of output made at once
    const Kind kind_;
    // Held for a few reads or writes only, never while a callback runs: a callback sets parameters of its own unit.
    mutable PiMutex mtx_;
    Settings set_;
    std::vector<CallbackStruct> notifies_;
    std::atomic<float> rate_{1.0f};
    std::atomic<bool> reset_{false};
    std::atomic<bool> rendering_{false};
    std::atomic<std::thread::id> thread_{};
    // The rendering thread's
    std::mutex render_mtx_;
    Resampler rs_;
    bool rs_ready_ = false;
    uint64_t seen_ = ~uint64_t{0};
    double sample_time_ = 0.0;
    uint32_t idle_ = 0;  // frames given since the input went silent
    std::vector<uint8_t> input_, own_;
    std::vector<float> planes_;
};

}  // namespace machlator::audio
