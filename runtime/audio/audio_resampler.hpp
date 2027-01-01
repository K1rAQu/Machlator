#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// Sample rate change for the mixer unit and AudioConverter: a windowed sinc of 16 taps. The step (input frames per output
// frame) may change between calls, as a sound's playback rate does. At a step of 1 the samples pass unchanged.

namespace machlator::audio {

class SincTables {
public:
    static constexpr int kTaps = 16;
    static constexpr int kBefore = kTaps / 2 - 1;  // taps before the input frame the output lies at or after
    static constexpr int kAfter = kTaps / 2;       // and after it
    static constexpr int kPhases = 256;
    static constexpr int kCutoffs = 8;  // 1, 7/8 ... 1/8 of the input's band: a step above 1 must lose what cannot be kept

    // Built at the first use: get() once on an ordinary thread before the audio thread needs it.
    static const SincTables& get() {
        static const SincTables t;
        return t;
    }
    static int cutoff_for(double step) {
        if (step <= 1.0) return 0;
        return std::clamp(static_cast<int>(std::ceil((1.0 - 1.0 / step) * kCutoffs - 1e-9)), 0, kCutoffs - 1);
    }
    const float* taps(int cutoff, int phase) const {
        return data_.data() + (static_cast<size_t>(cutoff) * (kPhases + 1) + static_cast<size_t>(phase)) * kTaps;
    }

private:
    SincTables() : data_(static_cast<size_t>(kCutoffs) * (kPhases + 1) * kTaps) {
        constexpr double kPi = 3.14159265358979323846;
        for (int c = 0; c < kCutoffs; ++c) {
            const double cut = 1.0 - static_cast<double>(c) / kCutoffs;
            for (int p = 0; p <= kPhases; ++p) {
                const double frac = static_cast<double>(p) / kPhases;
                double w[kTaps];
                double sum = 0.0;
                for (int k = 0; k < kTaps; ++k) {
                    const double x = static_cast<double>(k - kBefore) - frac;  // distance from the output's place
                    const double s = std::fabs(x) < 1e-9 ? cut : std::sin(kPi * x * cut) / (kPi * x);
                    const double a = x / (kTaps / 2);
                    // Blackman window over the taps' width.
                    const double win = std::fabs(a) >= 1.0 ? 0.0 : 0.42 + 0.5 * std::cos(kPi * a) + 0.08 * std::cos(2 * kPi * a);
                    w[k] = s * win;
                    sum += w[k];
                }
                float* out = data_.data() + (static_cast<size_t>(c) * (kPhases + 1) + static_cast<size_t>(p)) * kTaps;
                for (int k = 0; k < kTaps; ++k) out[k] = static_cast<float>(w[k] / sum);  // a constant stays as loud
            }
        }
    }
    std::vector<float> data_;
};

// Input frames go in with space() / commit(), output frames come out with pull(). At the end of the input finish() lets
// the last frames out.
class Resampler {
public:
    void init(uint32_t channels) {
        ch_.assign(channels, {});
        reset();
    }
    uint32_t channels() const { return static_cast<uint32_t>(ch_.size()); }
    void reset() {
        for (auto& c : ch_) c.assign(SincTables::kBefore, 0.0f);
        end_ = SincTables::kBefore;
        pos_ = SincTables::kBefore;
        finished_ = false;
    }
    void release() {
        for (auto& c : ch_) std::vector<float>().swap(c);
        end_ = 0;
    }

    // How many more input frames `out_frames` output frames need at this step.
    uint32_t frames_needed(uint32_t out_frames, double step) const {
        if (out_frames == 0 || finished_) return 0;
        const double last = pos_ + step * (out_frames - 1);
        const size_t need = static_cast<size_t>(last) + 1 + (straight(step) ? 0 : SincTables::kAfter);
        return need > end_ ? static_cast<uint32_t>(need - end_) : 0;
    }
    // Room for `frames` input frames of one channel, valid until commit(). Call it for every channel.
    float* space(uint32_t channel, uint32_t frames) {
        auto& c = ch_[channel];
        c.resize(end_ + frames);
        return c.data() + end_;
    }
    void commit(uint32_t frames) {
        end_ += frames;
        for (auto& c : ch_) c.resize(end_);
    }
    void finish() {
        if (finished_) return;
        finished_ = true;
        for (auto& c : ch_) c.resize(end_ + SincTables::kAfter + 1, 0.0f);
    }
    // Writes up to `frames` output frames, channel by channel; returns how many there were.
    uint32_t pull(float* const* out, uint32_t frames, double step) {
        const bool copy = straight(step);
        const double limit = static_cast<double>(end_) - (copy || finished_ ? 0 : SincTables::kAfter);
        uint32_t n = 0;
        if (pos_ < limit) n = static_cast<uint32_t>(std::min<double>(frames, std::ceil((limit - pos_) / step - 1e-9)));
        // Counted as frames_needed counts: a last frame a rounding below the limit is one its input was asked for. Without it
        // one frame in some ten thousand was missing, a click (2026-12-31).
        if (!finished_) {
            while (n < frames && pos_ + step * n < limit) ++n;
            while (n > 0 && pos_ + step * (n - 1) >= limit) --n;
        }
        if (copy) {
            const size_t at = static_cast<size_t>(pos_);
            for (size_t c = 0; c < ch_.size(); ++c) std::memcpy(out[c], ch_[c].data() + at, n * sizeof(float));
        } else {
            const SincTables& t = SincTables::get();
            const int cutoff = SincTables::cutoff_for(step);
            for (size_t c = 0; c < ch_.size(); ++c) {
                const float* in = ch_[c].data();
                double p = pos_;
                for (uint32_t f = 0; f < n; ++f, p = pos_ + step * f) {
                    const auto i = static_cast<size_t>(p);
                    const double ph = (p - static_cast<double>(i)) * SincTables::kPhases;
                    const int phase = static_cast<int>(ph);
                    const float mix = static_cast<float>(ph - phase);
                    const float* a = t.taps(cutoff, phase);
                    const float* b = t.taps(cutoff, std::min(phase + 1, SincTables::kPhases));
                    const float* x = in + i - SincTables::kBefore;
                    float sa = 0.0f, sb = 0.0f;
                    for (int k = 0; k < SincTables::kTaps; ++k) {
                        sa += x[k] * a[k];
                        sb += x[k] * b[k];
                    }
                    out[c][f] = sa + (sb - sa) * mix;
                }
            }
        }
        pos_ += step * n;
        drop_used();
        return n;
    }

private:
    bool straight(double step) const { return step == 1.0 && pos_ == std::floor(pos_); }
    void drop_used() {
        const auto at = static_cast<size_t>(pos_);
        if (at <= SincTables::kBefore) return;
        const size_t drop = std::min(at - SincTables::kBefore, end_);
        for (auto& c : ch_) c.erase(c.begin(), c.begin() + static_cast<std::ptrdiff_t>(std::min(drop, c.size())));
        end_ -= drop;
        pos_ -= static_cast<double>(drop);
    }

    std::vector<std::vector<float>> ch_;  // kBefore frames already used, then those still to play
    size_t end_ = 0;                      // frames of real input in ch_ (finish() adds silence past them)
    double pos_ = 0.0;                    // place of the next output frame in ch_
    bool finished_ = false;
};

}  // namespace machlator::audio
