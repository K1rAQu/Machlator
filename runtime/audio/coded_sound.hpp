#pragma once

// Compressed sound in an AudioQueue: a program gives the queue packets as they lie in a file (AAC, MP3), and the queue
// decodes them itself. Feral's movie player does so with the sound of its .mov files (Sleeping Dogs' first movie): it
// reads the track's own packets with AVAssetReaderTrackOutput and hands them on. The pieces here know nothing of the
// queue; audio_shim.cpp has it.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace machlator::audio {

constexpr uint32_t kSoundAac = 0x61616320;  // 'aac '
constexpr uint32_t kSoundMp3 = 0x2e6d7033;  // '.mp3'
constexpr uint32_t kSoundPcm = 0x6c70636d;  // 'lpcm'

struct CodedPacket {  // AudioStreamPacketDescription
    int64_t start = 0;
    uint32_t frames = 0;  // 0: as many as the format says
    uint32_t bytes = 0;
};
static_assert(sizeof(CodedPacket) == 16);

// Sound frames in one packet; 0: not known.
inline uint32_t frames_in_packet(uint32_t format) { return format == kSoundAac ? 1024 : format == kSoundMp3 ? 1152 : 0; }
// No packet is longer (AAC: 6144 bits for each channel; MP3: 320 kbit/s at 32000 Hz with its padding).
inline uint32_t longest_packet(uint32_t format, uint32_t channels) {
    return format == kSoundAac ? 768 * std::max(1u, channels) : format == kSoundMp3 ? 1441 : 0;
}

// The magic cookie of AAC is the ES descriptor of its file, and what a decoder wants is the few bytes in it that name the
// profile, the rate and the channels (AudioSpecificConfig, `setup` here).
inline std::vector<uint8_t> aac_cookie(const std::vector<uint8_t>& setup, uint32_t channels, uint32_t bit_rate) {
    if (setup.empty() || setup.size() > 64) return {};
    const auto n = static_cast<uint8_t>(setup.size());
    const uint32_t room = longest_packet(kSoundAac, channels);
    const auto b = [](uint32_t v, int shift) { return static_cast<uint8_t>(v >> shift); };
    std::vector<uint8_t> out = {
        0x03, static_cast<uint8_t>(3 + 2 + 13 + 2 + n + 3), 0, 0, 0,                // ES descriptor: no id, no flags
        0x04, static_cast<uint8_t>(13 + 2 + n), 0x40, 0x15,                         // decoder: MPEG-4 audio
        b(room, 16), b(room, 8), b(room, 0),
        b(bit_rate, 24), b(bit_rate, 16), b(bit_rate, 8), b(bit_rate, 0),           // at most
        b(bit_rate, 24), b(bit_rate, 16), b(bit_rate, 8), b(bit_rate, 0),           // on average
        0x05, n,
    };
    out.insert(out.end(), setup.begin(), setup.end());
    out.insert(out.end(), {0x06, 0x01, 0x02});                                      // sync layer: as in an MP4 file
    return out;
}

// The setup out of a cookie: from the descriptor, with or without the atom ('esds') around it, or the bare setup.
inline std::vector<uint8_t> aac_setup(const uint8_t* p, size_t n) {
    if (!p || n < 2) return {};
    size_t at = 0;
    if (n > 12 && std::memcmp(p + 4, "esds", 4) == 0) at = 12;
    if (p[at] != 0x03) return at == 0 && n <= 64 ? std::vector<uint8_t>(p, p + n) : std::vector<uint8_t>{};
    // Tag, a length of up to four bytes with 7 bits each, body.
    const auto open = [&](uint8_t tag, size_t* size) {
        if (at >= n || p[at] != tag) return false;
        ++at;
        size_t len = 0;
        for (int i = 0; i < 4 && at < n; ++i) {
            const uint8_t c = p[at++];
            len = len << 7 | (c & 0x7f);
            if (!(c & 0x80)) break;
        }
        *size = len;
        return at < n;
    };
    size_t len = 0;
    if (!open(0x03, &len) || n - at < 3) return {};
    const uint8_t flags = p[at + 2];
    at += 3;
    if (flags & 0x80) at += 2;                                 // depends on another stream
    if ((flags & 0x40) && at < n) at += size_t{1} + p[at];     // an address
    if (flags & 0x20) at += 2;                                 // a clock of its own
    if (!open(0x04, &len) || n - at < 13) return {};
    at += 13;
    if (!open(0x05, &len) || len < 2 || len > n - at) return {};
    return {p + at, p + at + len};
}

// For a queue that was given no cookie: plain AAC (LC).
inline std::vector<uint8_t> aac_setup_for(double rate, uint32_t channels) {
    static constexpr int kRates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
    const int want = static_cast<int>(std::lround(rate));
    const auto* found = std::find(std::begin(kRates), std::end(kRates), want);
    if (found == std::end(kRates) || channels == 0 || channels > 8 || channels == 7) return {};
    const uint32_t bits = 2u << 11 | static_cast<uint32_t>(found - kRates) << 7 | (channels == 8 ? 7u : channels) << 3;
    return {static_cast<uint8_t>(bits >> 8), static_cast<uint8_t>(bits)};
}

// Sound as a decoder gives it -> interleaved float in the queue's channels, at its rate.
class SoundFitter {
public:
    SoundFitter(double rate, uint32_t channels) : rate_(rate), channels_(std::max(1u, channels)) {}
    void add(const float* in, size_t frames, uint32_t in_channels, double in_rate, std::vector<float>* out) {
        if (!frames || !in_channels) return;
        const size_t oc = channels_;
        fitted_.resize(frames * oc);
        for (size_t f = 0; f < frames; ++f) {
            const float* s = in + f * in_channels;
            float* o = fitted_.data() + f * oc;
            if (oc == 2 && in_channels >= 6) {  // FL FR FC LFE BL BR: a plain downmix
                const float middle = s[2] * 0.7071f;
                o[0] = (s[0] + middle + s[4] * 0.7071f) * 0.6f;
                o[1] = (s[1] + middle + s[5] * 0.7071f) * 0.6f;
            } else if (oc == 1 && in_channels > 1) {
                float sum = 0.0f;
                for (uint32_t c = 0; c < in_channels; ++c) sum += s[c];
                o[0] = sum / static_cast<float>(in_channels);
            } else {
                for (size_t c = 0; c < oc; ++c) o[c] = in_channels == 1 ? s[0] : c < in_channels ? s[c] : 0.0f;
            }
        }
        if (in_rate <= 0.0 || rate_ <= 0.0 || std::fabs(in_rate - rate_) < 0.5) {
            last_.clear();
            out->insert(out->end(), fitted_.begin(), fitted_.end());
            return;
        }
        // Linear interpolation, across the edges of what comes in. Place 0 is the last frame of the piece before.
        if (last_.size() != oc) {
            last_.assign(fitted_.begin(), fitted_.begin() + static_cast<ptrdiff_t>(oc));
            at_ = 1.0;
        }
        const auto frame = [&](size_t f) { return f == 0 ? last_.data() : fitted_.data() + (f - 1) * oc; };
        for (; at_ < static_cast<double>(frames); at_ += in_rate / rate_) {
            const auto f = static_cast<size_t>(at_);
            const auto part = static_cast<float>(at_ - static_cast<double>(f));
            for (size_t c = 0; c < oc; ++c) out->push_back(frame(f)[c] + (frame(f + 1)[c] - frame(f)[c]) * part);
        }
        at_ -= static_cast<double>(frames);
        last_.assign(fitted_.end() - static_cast<ptrdiff_t>(oc), fitted_.end());
    }
    void forget() { last_.clear(); }

private:
    const double rate_;
    const size_t channels_;
    std::vector<float> fitted_, last_;
    double at_ = 1.0;
};

// Decoded sound that waits for the output: whole frames in, whole frames out.
class SoundFifo {
public:
    explicit SoundFifo(uint32_t channels = 2) : channels_(std::max(1u, channels)) {}
    size_t frames() const { return (data_.size() - head_) / channels_; }
    void put(const std::vector<float>& more) {
        if (head_ > 0 && head_ >= data_.size() / 2) {
            data_.erase(data_.begin(), data_.begin() + static_cast<ptrdiff_t>(head_));
            head_ = 0;
        }
        data_.insert(data_.end(), more.begin(), more.end());
    }
    size_t take(float* out, size_t frames_wanted) {
        const size_t n = std::min(frames_wanted, frames());
        if (n) std::memcpy(out, data_.data() + head_, n * channels_ * sizeof(float));
        head_ += n * channels_;
        return n;
    }
    void clear() {
        data_.clear();
        head_ = 0;
    }

private:
    size_t channels_;
    std::vector<float> data_;
    size_t head_ = 0;
};

class CodedDecoder {
public:
    virtual ~CodedDecoder() = default;
    // One packet in; the sound that is ready is added to `out`. false: the decoder failed.
    virtual bool decode(const uint8_t* packet, size_t bytes, std::vector<float>* out) = 0;
    // No packet follows for now: what the decoder still holds. It may be used again afterwards.
    virtual void finish(std::vector<float>* out) = 0;
    // The packets so far do not matter any more.
    virtual void flush() = 0;
};
// The phone's decoder. null: there is none for this format (`why`). `cookie`: what the program set, may be empty.
std::unique_ptr<CodedDecoder> make_coded_decoder(uint32_t format, double rate, uint32_t channels, const std::vector<uint8_t>& cookie,
                                                 std::string* why);

}  // namespace machlator::audio
