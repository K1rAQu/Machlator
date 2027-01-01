#include "coded_sound.hpp"

#ifdef __ANDROID__
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#endif

namespace machlator::audio {

#ifdef __ANDROID__
namespace {

class PhoneDecoder final : public CodedDecoder {
public:
    PhoneDecoder(AMediaCodec* codec, double rate, uint32_t channels)
        : codec_(codec), in_rate_(rate), in_channels_(channels), fitter_(rate, channels) {}
    ~PhoneDecoder() override {
        AMediaCodec_stop(codec_);
        AMediaCodec_delete(codec_);
    }
    bool decode(const uint8_t* packet, size_t bytes, std::vector<float>* out) override {
        for (int i = 0; i < 100; ++i) {  // a second at most
            drain(out, 0);
            const ssize_t at = AMediaCodec_dequeueInputBuffer(codec_, 10000);
            if (at < 0) continue;
            size_t room = 0;
            uint8_t* to = AMediaCodec_getInputBuffer(codec_, static_cast<size_t>(at), &room);
            const size_t n = to ? std::min(bytes, room) : 0;
            if (n) std::memcpy(to, packet, n);
            if (AMediaCodec_queueInputBuffer(codec_, static_cast<size_t>(at), 0, n, packets_++ * 20000, 0) != AMEDIA_OK) return false;
            drain(out, 0);
            return true;
        }
        return false;
    }
    void finish(std::vector<float>* out) override {
        const ssize_t at = AMediaCodec_dequeueInputBuffer(codec_, 100000);
        if (at >= 0) {
            AMediaCodec_queueInputBuffer(codec_, static_cast<size_t>(at), 0, 0, packets_ * 20000, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
            for (int i = 0; i < 50 && !drain(out, 10000); ++i) {}
        }
        flush();
    }
    void flush() override {
        AMediaCodec_flush(codec_);
        fitter_.forget();
    }

private:
    // true: the end of the sound came out.
    bool drain(std::vector<float>* out, int64_t wait_us) {
        for (;;) {
            AMediaCodecBufferInfo info{};
            const ssize_t at = AMediaCodec_dequeueOutputBuffer(codec_, &info, wait_us);
            if (at == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                if (AMediaFormat* f = AMediaCodec_getOutputFormat(codec_)) {
                    int32_t rate = 0, channels = 0, encoding = 0;
                    if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, &rate) && rate > 0) in_rate_ = rate;
                    if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &channels) && channels > 0) {
                        in_channels_ = static_cast<uint32_t>(channels);
                    }
                    if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_PCM_ENCODING, &encoding)) floats_ = encoding == 4;
                    AMediaFormat_delete(f);
                }
                continue;
            }
            if (at == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
            if (at < 0) return false;
            size_t room = 0;
            const uint8_t* from = AMediaCodec_getOutputBuffer(codec_, static_cast<size_t>(at), &room);
            const size_t frame = in_channels_ * (floats_ ? 4 : 2);
            const size_t frames = from && info.size > 0 && frame ? static_cast<size_t>(info.size) / frame : 0;
            if (frames) {
                from += info.offset;
                piece_.resize(frames * in_channels_);
                if (floats_) {
                    std::memcpy(piece_.data(), from, piece_.size() * sizeof(float));
                } else {
                    for (size_t i = 0; i < piece_.size(); ++i) {
                        int16_t v;
                        std::memcpy(&v, from + i * 2, 2);
                        piece_[i] = static_cast<float>(v) / 32768.0f;
                    }
                }
                fitter_.add(piece_.data(), frames, in_channels_, in_rate_, out);
            }
            AMediaCodec_releaseOutputBuffer(codec_, static_cast<size_t>(at), false);
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) return true;
        }
    }

    AMediaCodec* codec_;
    double in_rate_;
    uint32_t in_channels_;
    bool floats_ = false;
    uint64_t packets_ = 0;
    SoundFitter fitter_;
    std::vector<float> piece_;
};

}  // namespace
#endif

std::unique_ptr<CodedDecoder> make_coded_decoder(uint32_t format, double rate, uint32_t channels, const std::vector<uint8_t>& cookie,
                                                 std::string* why) {
#ifdef __ANDROID__
    const char* mime = format == kSoundAac ? "audio/mp4a-latm" : format == kSoundMp3 ? "audio/mpeg" : nullptr;
    if (!mime) {
        *why = "packets of this format are not decoded here";
        return nullptr;
    }
    std::vector<uint8_t> setup;
    if (format == kSoundAac) {
        setup = aac_setup(cookie.data(), cookie.size());
        if (setup.empty()) setup = aac_setup_for(rate, channels);
        if (setup.empty()) {
            *why = "no AAC setup for this rate and these channels";
            return nullptr;
        }
    }
    AMediaCodec* codec = AMediaCodec_createDecoderByType(mime);
    if (!codec) {
        *why = std::string("the phone has no decoder for ") + mime;
        return nullptr;
    }
    AMediaFormat* f = AMediaFormat_new();
    AMediaFormat_setString(f, AMEDIAFORMAT_KEY_MIME, mime);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, static_cast<int32_t>(std::lround(rate)));
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, static_cast<int32_t>(channels));
    if (!setup.empty()) AMediaFormat_setBuffer(f, "csd-0", setup.data(), setup.size());
    const bool runs = AMediaCodec_configure(codec, f, nullptr, nullptr, 0) == AMEDIA_OK && AMediaCodec_start(codec) == AMEDIA_OK;
    AMediaFormat_delete(f);
    if (!runs) {
        AMediaCodec_delete(codec);
        *why = std::string("the phone's decoder for ") + mime + " did not start";
        return nullptr;
    }
    return std::make_unique<PhoneDecoder>(codec, rate, channels);
#else
    (void)format, (void)rate, (void)channels, (void)cookie;
    *why = "no sound decoder in this build";
    return nullptr;
#endif
}

}  // namespace machlator::audio
