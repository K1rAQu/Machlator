#include "av_media.hpp"

#include <aaudio/AAudio.h>
#include <arm_neon.h>
#include <fcntl.h>
#include <media/NdkImageReader.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaDataSource.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <pthread.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <unordered_map>

#include "../core/logger.hpp"
#include "../objc/objc_runtime.hpp"

namespace machlator::frameworks::av {
namespace {

constexpr const char* kTag = "MLR_AV";
constexpr size_t kMaxQueuedFrames = 6;

int64_t now_us() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

uint32_t fourcc_for_mime(const std::string& mime) {
    auto cc = [](const char* s) {
        return (uint32_t(uint8_t(s[0])) << 24) | (uint32_t(uint8_t(s[1])) << 16) | (uint32_t(uint8_t(s[2])) << 8) | uint8_t(s[3]);
    };
    if (mime == "video/avc") return cc("avc1");
    if (mime == "video/hevc") return cc("hvc1");
    if (mime == "video/x-vnd.on2.vp9") return cc("vp09");
    if (mime == "video/av01") return cc("av01");
    if (mime == "video/mp4v-es") return cc("mp4v");
    return 0;
}

uint32_t audio_fourcc_for_mime(const std::string& mime) {
    if (mime == "audio/mp4a-latm") return 0x61616320;                          // 'aac '
    if (mime == "audio/mpeg") return 0x2e6d7033;                               // '.mp3'
    if (mime == "audio/ac3") return 0x61632d33;                                // 'ac-3'
    if (mime == "audio/alac") return 0x616c6163;                               // 'alac'
    if (mime == "audio/raw") return 0x6c70636d;                                // 'lpcm'
    if (mime == "audio/opus") return 0x6f707573;                               // 'opus'
    return 0;
}

// Byte sources open in extractors. The media framework copies a data source's callbacks and may still call them from
// one of its own threads after the extractor is deleted, so what they get is a key into this table and not a pointer:
// once the entry is gone they answer "failed".
struct OpenBytes {
    std::shared_ptr<ByteSource> bytes;
    std::shared_ptr<std::atomic<bool>> stop;
};
std::mutex g_open_bytes_mu;
std::unordered_map<uintptr_t, std::shared_ptr<OpenBytes>> g_open_bytes;
std::shared_ptr<OpenBytes> open_bytes(void* key) {
    std::lock_guard<std::mutex> lk(g_open_bytes_mu);
    const auto it = g_open_bytes.find(reinterpret_cast<uintptr_t>(key));
    return it == g_open_bytes.end() ? nullptr : it->second;
}

// An opened movie and its extractor (closed together).
struct Source {
    int fd = -1;
    AMediaExtractor* ex = nullptr;
    AMediaDataSource* ds = nullptr;
    uintptr_t ds_key = 0;
    ~Source() {
        if (ds_key) {
            std::lock_guard<std::mutex> lk(g_open_bytes_mu);
            g_open_bytes.erase(ds_key);
        }
        if (ex) AMediaExtractor_delete(ex);
        if (ds) AMediaDataSource_delete(ds);
        if (fd >= 0) close(fd);
    }
    bool open(const MediaLocation& where, const std::shared_ptr<std::atomic<bool>>& stop, std::string* err) {
        return where.bytes ? open_source(where.bytes, stop, err) : open_file(where.path, err);
    }
    bool open_source(const std::shared_ptr<ByteSource>& bytes, const std::shared_ptr<std::atomic<bool>>& stop, std::string* err) {
        if (bytes->size(stop.get()) <= 0) {
            if (err) *err = "the game's resource loader gave no contents";
            return false;
        }
        {
            static uintptr_t s_next = 0;
            std::lock_guard<std::mutex> lk(g_open_bytes_mu);
            ds_key = ++s_next;
            g_open_bytes[ds_key] = std::make_shared<OpenBytes>(OpenBytes{bytes, stop});
        }
        ds = AMediaDataSource_new();
        ex = AMediaExtractor_new();
        if (!ds || !ex) {
            if (err) *err = "no media extractor";
            return false;
        }
        AMediaDataSource_setUserdata(ds, reinterpret_cast<void*>(ds_key));
        AMediaDataSource_setReadAt(ds, +[](void* key, off64_t at, void* buf, size_t n) -> ssize_t {
            if (n == 0) return 0;
            const auto o = open_bytes(key);
            if (!o || at < 0) return -1;
            const int64_t got = o->bytes->read_at(at, buf, n, o->stop.get());
            return got > 0 ? static_cast<ssize_t>(got) : -1;  // -1: the end as well (NdkMediaDataSource.h)
        });
        AMediaDataSource_setGetSize(ds, +[](void* key) -> ssize_t {
            const auto o = open_bytes(key);
            return o ? static_cast<ssize_t>(o->bytes->size(o->stop.get())) : -1;
        });
        AMediaDataSource_setClose(ds, +[](void*) {});
        const media_status_t s = AMediaExtractor_setDataSourceCustom(ex, ds);
        if (s != AMEDIA_OK) {
            if (err) *err = "AMediaExtractor_setDataSourceCustom failed (" + std::to_string(int(s)) + ")";
            return false;
        }
        return true;
    }
    bool open_file(const std::string& path, std::string* err) {
        fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            if (err) *err = "cannot open the file: " + std::string(strerror(errno));
            return false;
        }
        struct stat st{};
        fstat(fd, &st);
        ex = AMediaExtractor_new();
        const media_status_t s = ex ? AMediaExtractor_setDataSourceFd(ex, fd, 0, st.st_size) : AMEDIA_ERROR_UNKNOWN;
        if (s != AMEDIA_OK) {
            if (err) *err = "AMediaExtractor_setDataSourceFd failed (" + std::to_string(int(s)) + ")";
            return false;
        }
        return true;
    }
    // The first track whose MIME type starts with `prefix` ("video/", "audio/"), selected; -1 if none.
    int select(const char* prefix, AMediaFormat** fmt_out, std::string* mime_out) {
        const size_t n = AMediaExtractor_getTrackCount(ex);
        for (size_t i = 0; i < n; ++i) {
            AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, i);
            const char* mime = nullptr;
            if (f && AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &mime) && mime && std::strncmp(mime, prefix, std::strlen(prefix)) == 0) {
                if (mime_out) *mime_out = mime;
                AMediaExtractor_selectTrack(ex, i);
                *fmt_out = f;
                return static_cast<int>(i);
            }
            if (f) AMediaFormat_delete(f);
        }
        return -1;
    }
};

// Feeds one sample to the decoder; false once the input has ended.
bool feed_decoder(AMediaCodec* codec, AMediaExtractor* ex, bool* input_eos) {
    if (*input_eos) return false;
    const ssize_t ii = AMediaCodec_dequeueInputBuffer(codec, 2000);
    if (ii < 0) return true;
    size_t cap = 0;
    uint8_t* buf = AMediaCodec_getInputBuffer(codec, static_cast<size_t>(ii), &cap);
    const ssize_t n = buf ? AMediaExtractor_readSampleData(ex, buf, cap) : -1;
    if (n < 0) {
        AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(ii), 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
        *input_eos = true;
        return false;
    }
    AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(ii), 0, static_cast<size_t>(n),
                                 static_cast<uint64_t>(std::max<int64_t>(0, AMediaExtractor_getSampleTime(ex))), 0);
    AMediaExtractor_advance(ex);
    return true;
}

std::shared_ptr<VideoFrame> new_frame(int w, int h, int64_t pts) {
    auto f = std::make_shared<VideoFrame>();
    f->width = w;
    f->height = h;
    f->pts_us = pts;
    f->y_stride = static_cast<size_t>(w);
    f->uv_stride = static_cast<size_t>(w);
    f->data.resize(f->y_stride * h + f->uv_stride * ((h + 1) / 2));
    return f;
}

// A YUV_420_888 image (any plane layout) to NV12.
std::shared_ptr<VideoFrame> frame_from_image(AImage* img, int w, int h, int64_t pts, std::string* why) {
    int32_t iw = 0, ih = 0, ifmt = 0, planes = 0;
    AImage_getWidth(img, &iw);
    AImage_getHeight(img, &ih);
    AImage_getFormat(img, &ifmt);
    AImage_getNumberOfPlanes(img, &planes);
    w = std::min(w, iw);
    h = std::min(h, ih);
    uint8_t* p[3] = {};
    int len[3] = {};
    int32_t row[3] = {}, pix[3] = {};
    for (int i = 0; i < 3; ++i) {
        const media_status_t st = AImage_getPlaneData(img, i, &p[i], &len[i]);
        if (st != AMEDIA_OK || !p[i]) {
            if (why) {
                char b[160];
                std::snprintf(b, sizeof(b), "image %dx%d format 0x%x with %d planes: plane %d not readable (status %d)", iw,
                              ih, ifmt, planes, i, static_cast<int>(st));
                *why = b;
            }
            return nullptr;
        }
        AImage_getPlaneRowStride(img, i, &row[i]);
        AImage_getPlanePixelStride(img, i, &pix[i]);
    }
    auto f = new_frame(w & ~1, h & ~1, pts);
    w = f->width;
    h = f->height;
    for (int y = 0; y < h; ++y) std::memcpy(f->plane(0) + f->y_stride * y, p[0] + static_cast<size_t>(row[0]) * y, w);
    uint8_t* uv = f->plane(1);
    const bool nv12 = pix[1] == 2 && pix[2] == 2 && p[2] == p[1] + 1 && row[1] == row[2];
    for (int y = 0; y < h / 2; ++y) {
        uint8_t* d = uv + f->uv_stride * y;
        const uint8_t* u = p[1] + static_cast<size_t>(row[1]) * y;
        if (nv12) {
            std::memcpy(d, u, w);
            continue;
        }
        const uint8_t* v = p[2] + static_cast<size_t>(row[2]) * y;
        for (int x = 0; x < w / 2; ++x) {
            d[2 * x] = u[x * pix[1]];
            d[2 * x + 1] = v[x * pix[2]];
        }
    }
    return f;
}

// A decoder's byte-buffer picture to NV12: YUV420Planar (19), YUV420SemiPlanar (21) and Qualcomm's semi-planar
// variants (NV12 with the stride and slice height the output format names).
std::shared_ptr<VideoFrame> frame_from_bytes(const uint8_t* src, size_t size, int color, int stride, int slice, int w, int h,
                                             int64_t pts) {
    if (stride < w) stride = w;
    if (slice < h) slice = h;
    auto f = new_frame(w & ~1, h & ~1, pts);
    w = f->width;
    h = f->height;
    const bool planar = color == 19;
    const size_t need = static_cast<size_t>(stride) * slice + (planar ? 2 * (stride / 2) * (slice / 2) : stride * (slice / 2));
    if (size < need - (static_cast<size_t>(stride) - w)) return nullptr;
    for (int y = 0; y < h; ++y) std::memcpy(f->plane(0) + f->y_stride * y, src + static_cast<size_t>(stride) * y, w);
    const uint8_t* c = src + static_cast<size_t>(stride) * slice;
    for (int y = 0; y < h / 2; ++y) {
        uint8_t* d = f->plane(1) + f->uv_stride * y;
        if (!planar) {
            std::memcpy(d, c + static_cast<size_t>(stride) * y, w);
            continue;
        }
        const uint8_t* u = c + static_cast<size_t>(stride / 2) * y;
        const uint8_t* v = c + static_cast<size_t>(stride / 2) * (slice / 2) + static_cast<size_t>(stride / 2) * y;
        for (int x = 0; x < w / 2; ++x) {
            d[2 * x] = u[x];
            d[2 * x + 1] = v[x];
        }
    }
    return f;
}

bool byte_layout_known(int color) {
    return color == 19 || color == 21 || color == 0x7FA30C04 || color == 0x7FA30C06 || color == 0x7FA30C09 ||
           color == 0x7F420888;
}

}  // namespace

// BT.601 / 709 / 2020 YCbCr to BGRA, 16 pixels at a time. Fixed point: 1/32 of an 8-bit step (vqrdmulh with a quarter
// of each coefficient on values shifted left by 7).
void make_bgra(VideoFrame& f) {
    if (!f.bgra.empty() || f.width <= 0 || f.height <= 0) return;
    const int w = f.width, h = f.height;
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 4);
    struct K { float ky, rv, gu, gv, bu; };
    K k = f.matrix == 601    ? K{1.16438f, 1.59603f, 0.39176f, 0.81297f, 2.01723f}
          : f.matrix == 2020 ? K{1.16438f, 1.67867f, 0.18733f, 0.65042f, 2.14177f}
                             : K{1.16438f, 1.79274f, 0.21325f, 0.53291f, 2.11240f};
    if (f.full_range) {
        const float c = 224.0f / 255.0f;
        k = K{1.0f, k.rv * c, k.gu * c, k.gv * c, k.bu * c};
    }
    const int y0 = f.full_range ? 0 : 16;
    auto q = [](float v) { return static_cast<int16_t>(std::lround(v * 8192.0f)); };  // v / 4 in Q15
    const int16_t ky = q(k.ky), rv = q(k.rv), gu = q(k.gu), gv = q(k.gv), bu = q(k.bu);
    const uint8x8_t voff = vdup_n_u8(static_cast<uint8_t>(y0)), v128 = vdup_n_u8(128);
    for (int y = 0; y < h; ++y) {
        const uint8_t* py = f.plane(0) + f.y_stride * y;
        const uint8_t* pc = f.plane(1) + f.uv_stride * (y / 2);
        uint8_t* d = out.data() + static_cast<size_t>(w) * 4 * y;
        int x = 0;
        for (; x + 16 <= w; x += 16) {
            const uint8x16_t yy = vld1q_u8(py + x);
            const uint8x8x2_t c = vld2_u8(pc + x);
            const int16x8_t u = vshlq_n_s16(vreinterpretq_s16_u16(vsubl_u8(c.val[0], v128)), 7);
            const int16x8_t v = vshlq_n_s16(vreinterpretq_s16_u16(vsubl_u8(c.val[1], v128)), 7);
            const int16x8_t cr = vqrdmulhq_n_s16(v, rv);
            const int16x8_t cg = vaddq_s16(vqrdmulhq_n_s16(u, gu), vqrdmulhq_n_s16(v, gv));
            const int16x8_t cb = vqrdmulhq_n_s16(u, bu);
            const int16x8_t yl = vqrdmulhq_n_s16(vshlq_n_s16(vreinterpretq_s16_u16(vsubl_u8(vget_low_u8(yy), voff)), 7), ky);
            const int16x8_t yh = vqrdmulhq_n_s16(vshlq_n_s16(vreinterpretq_s16_u16(vsubl_u8(vget_high_u8(yy), voff)), 7), ky);
            uint8x16x4_t px;
            px.val[0] = vcombine_u8(vqrshrun_n_s16(vaddq_s16(yl, vzip1q_s16(cb, cb)), 5), vqrshrun_n_s16(vaddq_s16(yh, vzip2q_s16(cb, cb)), 5));
            px.val[1] = vcombine_u8(vqrshrun_n_s16(vsubq_s16(yl, vzip1q_s16(cg, cg)), 5), vqrshrun_n_s16(vsubq_s16(yh, vzip2q_s16(cg, cg)), 5));
            px.val[2] = vcombine_u8(vqrshrun_n_s16(vaddq_s16(yl, vzip1q_s16(cr, cr)), 5), vqrshrun_n_s16(vaddq_s16(yh, vzip2q_s16(cr, cr)), 5));
            px.val[3] = vdupq_n_u8(255);
            vst4q_u8(d + 4 * x, px);
        }
        for (; x < w; ++x) {
            const float l = k.ky * (py[x] - y0), u = pc[x & ~1] - 128.0f, v = pc[(x & ~1) + 1] - 128.0f;
            auto b8 = [](float t) { return static_cast<uint8_t>(std::clamp(t + 0.5f, 0.0f, 255.0f)); };
            d[4 * x] = b8(l + k.bu * u);
            d[4 * x + 1] = b8(l - k.gu * u - k.gv * v);
            d[4 * x + 2] = b8(l + k.rv * v);
            d[4 * x + 3] = 255;
        }
    }
    f.bgra = std::move(out);
}

MediaInfo probe(const MediaLocation& where, const std::shared_ptr<std::atomic<bool>>& stop) {
    MediaInfo info;
    Source src;
    if (!src.open(where, stop, &info.error)) return info;
    AMediaFormat* vf = nullptr;
    if (src.select("video/", &vf, &info.video_mime) < 0) {
        info.error = "no video track";
        return info;
    }
    int32_t w = 0, h = 0;
    AMediaFormat_getInt32(vf, AMEDIAFORMAT_KEY_WIDTH, &w);
    AMediaFormat_getInt32(vf, AMEDIAFORMAT_KEY_HEIGHT, &h);
    int32_t dw = 0, dh = 0;
    if (AMediaFormat_getInt32(vf, AMEDIAFORMAT_KEY_DISPLAY_WIDTH, &dw) && AMediaFormat_getInt32(vf, AMEDIAFORMAT_KEY_DISPLAY_HEIGHT, &dh) &&
        dw > 0 && dh > 0) {
        w = dw;
        h = dh;
    }
    info.width = w;
    info.height = h;
    int64_t dur = 0;
    if (AMediaFormat_getInt64(vf, AMEDIAFORMAT_KEY_DURATION, &dur)) info.duration_us = dur;
    float fps = 0.0f;
    int32_t ifps = 0;
    if (AMediaFormat_getFloat(vf, AMEDIAFORMAT_KEY_FRAME_RATE, &fps) && fps > 0.0f) {
        info.fps = fps;
    } else if (AMediaFormat_getInt32(vf, AMEDIAFORMAT_KEY_FRAME_RATE, &ifps) && ifps > 0) {
        info.fps = static_cast<float>(ifps);
    } else {
        // From the timestamps of the first samples.
        int64_t first = -1, last = -1;
        int n = 0;
        for (; n < 61 && AMediaExtractor_getSampleTime(src.ex) >= 0; ++n) {
            const int64_t t = AMediaExtractor_getSampleTime(src.ex);
            if (first < 0 || t < first) first = t;
            last = std::max(last, t);
            AMediaExtractor_advance(src.ex);
        }
        info.fps = (n > 1 && last > first) ? static_cast<float>((n - 1) * 1e6 / double(last - first)) : 30.0f;
    }
    int32_t bit_rate = 0;
    if (AMediaFormat_getInt32(vf, AMEDIAFORMAT_KEY_BIT_RATE, &bit_rate) && bit_rate > 0) info.video_bit_rate = static_cast<float>(bit_rate);
    AMediaFormat_delete(vf);
    info.video_fourcc = fourcc_for_mime(info.video_mime);

    // A decoder for it.
    AMediaCodec* dec = AMediaCodec_createDecoderByType(info.video_mime.c_str());
    if (!dec) {
        info.error = "no decoder for " + info.video_mime;
        return info;
    }
    AMediaCodec_delete(dec);

    Source asrc;
    AMediaFormat* af = nullptr;
    if (asrc.open(where, stop, nullptr) && asrc.select("audio/", &af, &info.audio_mime) >= 0) {
        int32_t rate = 0, ch = 0;
        AMediaFormat_getInt32(af, AMEDIAFORMAT_KEY_SAMPLE_RATE, &rate);
        AMediaFormat_getInt32(af, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &ch);
        int64_t adur = 0;
        if (AMediaFormat_getInt64(af, AMEDIAFORMAT_KEY_DURATION, &adur)) info.duration_us = std::max(info.duration_us, adur);
        if (AMediaFormat_getInt32(af, AMEDIAFORMAT_KEY_BIT_RATE, &bit_rate) && bit_rate > 0) info.audio_bit_rate = static_cast<float>(bit_rate);
        const char* lang = nullptr;
        info.audio_language = AMediaFormat_getString(af, AMEDIAFORMAT_KEY_LANGUAGE, &lang) && lang && *lang ? lang : "und";
        info.audio_fourcc = audio_fourcc_for_mime(info.audio_mime);
        AMediaFormat_delete(af);
        AMediaCodec* adec = AMediaCodec_createDecoderByType(info.audio_mime.c_str());
        if (adec && rate > 0 && ch > 0) {
            info.has_audio = true;
            info.audio_rate = rate;
            info.audio_channels = ch;
        }
        if (adec) AMediaCodec_delete(adec);
    }
    info.ok = info.width > 0 && info.height > 0;
    if (!info.ok) info.error = "the video track has no picture size";
    return info;
}

Playback::Playback(MediaLocation where, MediaInfo info)
    : where_(std::move(where)),
      path_(where_.path),
      info_(std::move(info)),
      frame_us_(info_.fps > 0.0f ? static_cast<int64_t>(1e6 / info_.fps) : 33333) {
    video_ = std::thread([this] { video_thread(); });
    if (info_.ok && info_.has_audio) audio_ = std::thread([this] { audio_thread(); });
}

Playback::~Playback() { shutdown(); }

void Playback::shutdown() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        on_end_ = nullptr;
    }
    stop_.store(true, std::memory_order_release);
    stop_reads_->store(true, std::memory_order_release);
    cv_.notify_all();
    if (video_.joinable()) video_.join();
    if (audio_.joinable()) audio_.join();
}

void Playback::set_end_callback(std::function<void()> cb) {
    std::lock_guard<std::mutex> lk(mu_);
    on_end_ = std::move(cb);
}

int64_t Playback::time_locked(int64_t now) const {
    if (!clock_running_) return clock_media_us_;
    const double v = speed();
    const int64_t wall = now - clock_wall_us_;
    const int64_t t = clock_media_us_ + (v == 1.0 ? wall : static_cast<int64_t>(static_cast<double>(wall) * v));
    return info_.duration_us > 0 ? std::min(t, info_.duration_us) : t;
}

int64_t Playback::time_us() const {
    std::lock_guard<std::mutex> lk(mu_);
    return time_locked(now_us());
}

void Playback::start_clock_locked(int64_t now) {
    if (clock_running_ || ended_) return;
    clock_running_ = true;
    clock_wall_us_ = now;
    cv_.notify_all();
}

void Playback::rebase_clock_locked() {
    if (!clock_running_) return;
    const int64_t now = now_us();
    clock_media_us_ = time_locked(now);
    clock_wall_us_ = now;
}

void Playback::play() { set_rate(1.0f); }

void Playback::set_rate(float r) {
    if (!(r > 0.0f)) return pause();
    std::lock_guard<std::mutex> lk(mu_);
    if (r != rate_.load(std::memory_order_relaxed)) {
        rebase_clock_locked();
        rate_.store(r, std::memory_order_relaxed);
        if (r != 1.0f) MLR_LOGI(kTag, "movie: rate %.2f (the sound's pitch follows the rate)", r);
    }
    play_locked();
}

void Playback::set_time_scale(double s) {
    if (!(s > 0.0) || !std::isfinite(s)) return;
    std::lock_guard<std::mutex> lk(mu_);
    if (s == scale_.load(std::memory_order_relaxed)) return;
    rebase_clock_locked();
    scale_.store(s, std::memory_order_relaxed);
}

void Playback::set_mix(float volume, std::shared_ptr<AudioTap> tap) {
    mix_volume_.store(volume, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(mu_);
    tap_ = std::move(tap);
    ++tap_gen_;
    cv_.notify_all();
}

void Playback::play_locked() {
    if (ended_) {
        if (keep_rate_at_end_.load(std::memory_order_relaxed)) {
            want_play_.store(true, std::memory_order_release);
            return;
        }
        MLR_LOGI(kTag, "movie: -play at the end of the movie (it stays at the end until a seek)");
        return;
    }
    want_play_.store(true, std::memory_order_release);
    play_asked_us_ = now_us();
    // Started at once when there is a picture to show (or none will come); else by the decoder with its first one.
    if (!frames_.empty() || video_eos_ || !info_.ok) start_clock_locked(play_asked_us_);
}

void Playback::pause() {
    std::lock_guard<std::mutex> lk(mu_);
    want_play_.store(false, std::memory_order_release);
    if (clock_running_) {
        const int64_t now = now_us();
        clock_media_us_ = time_locked(now);
        clock_running_ = false;
        cv_.notify_all();
    }
}

int Playback::time_control_status() const {
    std::lock_guard<std::mutex> lk(mu_);
    if (clock_running_) return 2;
    if (ended_) return want_play_.load(std::memory_order_acquire) ? 2 : 0;
    return want_play_.load(std::memory_order_acquire) ? 1 : 0;
}

void Playback::seek(int64_t us) {
    std::lock_guard<std::mutex> lk(mu_);
    if (info_.duration_us > 0) us = std::min(us, info_.duration_us);
    us = std::max<int64_t>(0, us);
    ++seek_gen_;
    seek_target_us_ = us;
    clock_media_us_ = us;
    clock_running_ = false;  // restarted with the first picture at the new place
    frames_.clear();
    video_eos_ = false;
    ended_ = false;
    play_asked_us_ = now_us();  // the wait for a first picture (check_end) starts over
    if (!info_.ok && want_play_.load(std::memory_order_acquire)) start_clock_locked(now_us());
    cv_.notify_all();
}

void Playback::drop_stale_locked(int64_t t) {
    const int64_t slack = frame_us_ / 2;
    bool dropped = false;
    while (frames_.size() >= 2 && frames_[1]->pts_us <= t + slack) {
        frames_.pop_front();
        dropped = true;
    }
    if (dropped) cv_.notify_all();
}

bool Playback::has_new_frame(int64_t t) {
    std::lock_guard<std::mutex> lk(mu_);
    drop_stale_locked(t);
    return !frames_.empty() && frames_.front()->pts_us <= t + frame_us_ / 2;
}

std::shared_ptr<VideoFrame> Playback::frame_for(int64_t t, int64_t* pts) {
    std::lock_guard<std::mutex> lk(mu_);
    drop_stale_locked(t);
    if (!frames_.empty() && frames_.front()->pts_us <= t + frame_us_ / 2) {
        last_ = frames_.front();
        frames_.pop_front();
        if (want_bgra_.load(std::memory_order_relaxed)) make_bgra(*last_);  // decoded before the output asked for it
        cv_.notify_all();
    }
    if (pts) *pts = last_ ? last_->pts_us : 0;
    return last_;
}

void Playback::check_end() {
    std::function<void()> cb;
    {
        std::lock_guard<std::mutex> lk(mu_);
        const int64_t now = now_us();
        // A decoder that gives nothing for a second does not hold the movie (and the game) back.
        if (want_play_.load(std::memory_order_acquire) && !clock_running_ && !ended_ && now - play_asked_us_ > 1000000 && play_asked_us_ > 0) {
            MLR_LOGW(kTag, "movie: no picture a second after -play: the clock starts without one");
            start_clock_locked(now);
        }
        if (!clock_running_ || ended_) return;
        const int64_t t = time_locked(now);
        const bool at_end = info_.duration_us > 0 ? t >= info_.duration_us : (video_eos_ && frames_.empty());
        if (!at_end) return;
        clock_media_us_ = info_.duration_us > 0 ? info_.duration_us : t;
        clock_running_ = false;
        ended_ = true;
        if (!keep_rate_at_end_.load(std::memory_order_relaxed)) want_play_.store(false, std::memory_order_release);
        cb = on_end_;
        cv_.notify_all();
    }
    MLR_LOGI(kTag, "movie: played to the end (%.2f s)", info_.duration_us / 1e6);
    if (cb) cb();
}

void Playback::video_thread() {
    pthread_setname_np(pthread_self(), "mlr-movie-video");
    auto idle = [this] {
        while (!stop_.load(std::memory_order_acquire)) {
            {
                std::unique_lock<std::mutex> lk(mu_);
                video_eos_ = true;
                cv_.wait_for(lk, std::chrono::milliseconds(10));
            }
            check_end();
        }
    };
    if (!info_.ok) return idle();

    Source src;
    std::string err;
    AMediaFormat* fmt = nullptr;
    if (!src.open(where_, stop_reads_, &err) || src.select("video/", &fmt, nullptr) < 0) {
        MLR_LOGE(kTag, "movie '%s': video track not opened (%s): no pictures", path_.c_str(), err.c_str());
        return idle();
    }
    AMediaCodec* codec = AMediaCodec_createDecoderByType(info_.video_mime.c_str());
    // To an AImageReader first (YUV_420_888 hands out any decoder's layout through its plane strides); decoders that
    // cannot draw into one decode to byte buffers.
    AImageReader* reader = nullptr;
    ANativeWindow* window = nullptr;
    bool to_surface = false;
    if (codec && AImageReader_new(info_.width, info_.height, AIMAGE_FORMAT_YUV_420_888, 4, &reader) == AMEDIA_OK &&
        AImageReader_getWindow(reader, &window) == AMEDIA_OK &&
        AMediaCodec_configure(codec, fmt, window, nullptr, 0) == AMEDIA_OK) {
        to_surface = true;
    } else if (codec) {
        if (reader) AImageReader_delete(reader);
        reader = nullptr;
        AMediaCodec_delete(codec);
        codec = AMediaCodec_createDecoderByType(info_.video_mime.c_str());
        AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_COLOR_FORMAT, 21);  // COLOR_FormatYUV420SemiPlanar
        if (codec && AMediaCodec_configure(codec, fmt, nullptr, nullptr, 0) != AMEDIA_OK) {
            AMediaCodec_delete(codec);
            codec = nullptr;
        }
    }
    if (!codec || AMediaCodec_start(codec) != AMEDIA_OK) {
        MLR_LOGE(kTag, "movie '%s': the %s decoder did not start: no pictures", path_.c_str(), info_.video_mime.c_str());
        if (codec) AMediaCodec_delete(codec);
        if (reader) AImageReader_delete(reader);
        AMediaFormat_delete(fmt);
        return idle();
    }
    char name_buf[128] = {};
    {
        char* n = nullptr;
        if (AMediaCodec_getName(codec, &n) == AMEDIA_OK && n) {
            std::snprintf(name_buf, sizeof(name_buf), "%s", n);
            AMediaCodec_releaseName(codec, n);
        }
    }
    MLR_LOGI(kTag, "movie '%s': %dx%d %.2f fps %.2f s, %s on %s (%s)%s", path_.c_str(), info_.width, info_.height, info_.fps,
             info_.duration_us / 1e6, info_.video_mime.c_str(), name_buf[0] ? name_buf : "?",
             to_surface ? "to an image reader" : "to byte buffers", info_.has_audio ? ", with sound" : "");

    int color = 21, stride = info_.width, slice = info_.height;
    // Colour of the pictures, as the decoder names it; a stream that says nothing is BT.709 from 720 lines up.
    int matrix = info_.height >= 720 ? 709 : 601;
    bool full_range = false;
    bool input_eos = false;
    uint64_t gen = 0;
    int64_t discard_before = 0;
    uint32_t frames_out = 0, lost = 0, surface_lost = 0;
    while (!stop_.load(std::memory_order_acquire)) {
        // The image reader gave nothing three times in a row (0.2.50, c2.qti.avc.decoder: every picture lost): the
        // decoder is set up again to byte buffers, from the key frame before the first picture not shown.
        if (to_surface && surface_lost >= 3 && frames_out == 0) {
            MLR_LOGW(kTag, "movie: the image reader gives no pictures; decoding to byte buffers from %.3f s",
                     discard_before / 1e6);
            AMediaCodec_stop(codec);
            AMediaCodec_delete(codec);
            AImageReader_delete(reader);
            reader = nullptr;
            to_surface = false;
            AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_COLOR_FORMAT, 21);  // COLOR_FormatYUV420SemiPlanar
            codec = AMediaCodec_createDecoderByType(info_.video_mime.c_str());
            if (!codec || AMediaCodec_configure(codec, fmt, nullptr, nullptr, 0) != AMEDIA_OK ||
                AMediaCodec_start(codec) != AMEDIA_OK) {
                MLR_LOGE(kTag, "movie: the decoder did not start to byte buffers either: no pictures");
                if (codec) AMediaCodec_delete(codec);
                AMediaFormat_delete(fmt);
                return idle();
            }
            AMediaExtractor_seekTo(src.ex, discard_before, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
            input_eos = false;
            color = 21;
            stride = info_.width;
            slice = info_.height;
            continue;
        }
        {
            std::unique_lock<std::mutex> lk(mu_);
            if (seek_gen_ != gen) {
                gen = seek_gen_;
                discard_before = seek_target_us_;
                lk.unlock();
                AMediaCodec_flush(codec);
                AMediaExtractor_seekTo(src.ex, discard_before, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
                input_eos = false;
                if (reader) {
                    AImage* img = nullptr;
                    while (AImageReader_acquireLatestImage(reader, &img) == AMEDIA_OK && img) AImage_delete(img);
                }
                MLR_LOGI(kTag, "movie: seek to %.3f s", discard_before / 1e6);
                continue;
            }
            if (frames_.size() >= kMaxQueuedFrames || video_eos_) {
                cv_.wait_for(lk, std::chrono::milliseconds(10));
                lk.unlock();
                check_end();
                continue;
            }
        }
        feed_decoder(codec, src.ex, &input_eos);
        AMediaCodecBufferInfo bi{};
        const ssize_t oi = AMediaCodec_dequeueOutputBuffer(codec, &bi, 5000);
        if (oi == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat* of = AMediaCodec_getOutputFormat(codec);
            if (of) {
                AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_COLOR_FORMAT, &color);
                AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_STRIDE, &stride);
                AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_SLICE_HEIGHT, &slice);
                int32_t standard = 0, range = 0;
                if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_COLOR_STANDARD, &standard) && standard > 0) {
                    matrix = standard == 1 ? 709 : standard == 6 ? 2020 : 601;  // BT709, BT2020, BT601_PAL / _NTSC
                }
                if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_COLOR_RANGE, &range)) full_range = range == 1;
                MLR_LOGI(kTag, "movie: decoder output %s", AMediaFormat_toString(of));
                AMediaFormat_delete(of);
            }
        } else if (oi >= 0) {
            const bool eos = (bi.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
            const int64_t pts = bi.presentationTimeUs;
            std::shared_ptr<VideoFrame> frame;
            std::string why;
            const bool picture = !(eos && bi.size <= 0) && pts + frame_us_ / 2 >= discard_before;
            if (picture && to_surface) {
                AMediaCodec_releaseOutputBuffer(codec, static_cast<size_t>(oi), true);
                AImage* img = nullptr;
                media_status_t st = AMEDIA_OK;
                for (int i = 0; i < 200 && !stop_.load(std::memory_order_acquire); ++i) {
                    st = AImageReader_acquireNextImage(reader, &img);
                    if (st == AMEDIA_OK && img) break;
                    img = nullptr;
                    usleep(1000);
                }
                if (img) {
                    frame = frame_from_image(img, info_.width, info_.height, pts, &why);
                    AImage_delete(img);
                } else {
                    why = "no image in 200 ms (last status " + std::to_string(static_cast<int>(st)) + ")";
                }
                if (!frame && frames_out == 0) {
                    if (surface_lost++ == 0) discard_before = std::max<int64_t>(discard_before, pts);
                }
            } else if (picture) {
                size_t cap = 0;
                const uint8_t* out = AMediaCodec_getOutputBuffer(codec, static_cast<size_t>(oi), &cap);
                if (out && byte_layout_known(color)) {
                    frame = frame_from_bytes(out + bi.offset, static_cast<size_t>(bi.size), color, stride, slice, info_.width,
                                             info_.height, pts);
                } else if (lost == 0) {
                    MLR_LOGE(kTag, "movie: decoder colour format 0x%x is not one this reads", color);
                }
                AMediaCodec_releaseOutputBuffer(codec, static_cast<size_t>(oi), false);
            } else {
                AMediaCodec_releaseOutputBuffer(codec, static_cast<size_t>(oi), false);
            }
            if (picture && !frame && ++lost <= 4) {
                MLR_LOGW(kTag, "movie: picture at %.3f s lost (%s)", pts / 1e6, why.empty() ? "no image from the decoder" : why.c_str());
            }
            if (frame) {
                frame->matrix = matrix;
                frame->full_range = full_range;
                if (want_bgra_.load(std::memory_order_relaxed)) make_bgra(*frame);
            }
            std::lock_guard<std::mutex> lk(mu_);
            if (frame && gen == seek_gen_) {
                if (frames_out++ == 0) MLR_LOGI(kTag, "movie: first picture (%.3f s)", pts / 1e6);
                frames_.push_back(std::move(frame));
                if (want_play_.load(std::memory_order_acquire)) start_clock_locked(now_us());
            }
            if (eos && gen == seek_gen_) {
                video_eos_ = true;
                if (want_play_.load(std::memory_order_acquire)) start_clock_locked(now_us());
            }
        }
        check_end();
    }
    AMediaCodec_stop(codec);
    AMediaCodec_delete(codec);
    if (reader) AImageReader_delete(reader);
    AMediaFormat_delete(fmt);
    MLR_LOGI(kTag, "movie: video decoder closed (%u pictures, %u lost)", frames_out, lost);
}

void Playback::audio_thread() {
    pthread_setname_np(pthread_self(), "mlr-movie-audio");
    Source src;
    std::string err;
    AMediaFormat* fmt = nullptr;
    if (!src.open(where_, stop_reads_, &err) || src.select("audio/", &fmt, nullptr) < 0) {
        MLR_LOGW(kTag, "movie: sound track not opened (%s)", err.c_str());
        return;
    }
    AMediaCodec* codec = AMediaCodec_createDecoderByType(info_.audio_mime.c_str());
    if (!codec || AMediaCodec_configure(codec, fmt, nullptr, nullptr, 0) != AMEDIA_OK || AMediaCodec_start(codec) != AMEDIA_OK) {
        MLR_LOGW(kTag, "movie: the %s decoder did not start: no sound", info_.audio_mime.c_str());
        if (codec) AMediaCodec_delete(codec);
        AMediaFormat_delete(fmt);
        return;
    }
    AMediaFormat_delete(fmt);

    int rate = info_.audio_rate, channels = info_.audio_channels, encoding = 2;  // kAudioEncodingPcm16bit
    AAudioStream* stream = nullptr;
    bool started = false;
    auto open_stream = [&] {
        if (stream) AAudioStream_close(stream);
        stream = nullptr;
        started = false;
        AAudioStreamBuilder* b = nullptr;
        if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return;
        AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
        AAudioStreamBuilder_setChannelCount(b, std::min(channels, 2));
        AAudioStreamBuilder_setSampleRate(b, rate);
        AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
        AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
        AAudioStreamBuilder_setContentType(b, AAUDIO_CONTENT_TYPE_MOVIE);
        const aaudio_result_t r = AAudioStreamBuilder_openStream(b, &stream);
        AAudioStreamBuilder_delete(b);
        if (r != AAUDIO_OK) {
            MLR_LOGW(kTag, "movie: sound stream not opened (%s)", AAudio_convertResultToText(r));
            stream = nullptr;
        }
    };
    open_stream();

    std::vector<int16_t> pcm;
    std::vector<float> samples, resampled, last_frame;  // interleaved, the track's channels
    double resample_at = 0.0;                           // next output sample, in input frames after last_frame
    constexpr int kTapFrames = 4096;
    std::shared_ptr<AudioTap> tap;
    uint64_t tap_gen = 0;
    bool tap_start = true;
    std::chrono::steady_clock::time_point reopened_at{};
    bool input_eos = false, output_eos = false;
    uint64_t gen = 0;
    int64_t discard_before = 0;
    while (!stop_.load(std::memory_order_acquire)) {
        bool running = false;
        {
            std::unique_lock<std::mutex> lk(mu_);
            if (tap_gen_ != tap_gen) {
                // A new mix: its tap is prepared at once, whether the movie plays or not (Unity's player starts the
                // movie only after its taps' prepare callbacks).
                tap_gen = tap_gen_;
                std::shared_ptr<AudioTap> next = tap_;
                lk.unlock();
                if (next != tap) {
                    if (tap) tap->unprepare();
                    tap = std::move(next);
                    if (tap) tap->prepare(rate, std::max(1, channels), kTapFrames);
                    tap_start = true;
                }
                continue;
            }
            if (seek_gen_ != gen) {
                gen = seek_gen_;
                discard_before = seek_target_us_;
                lk.unlock();
                AMediaCodec_flush(codec);
                AMediaExtractor_seekTo(src.ex, discard_before, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
                input_eos = output_eos = false;
                last_frame.clear();
                tap_start = true;
                if (stream && started) {
                    AAudioStream_requestPause(stream);
                    AAudioStream_requestFlush(stream);
                    started = false;
                }
                continue;
            }
            running = clock_running_;
            if (!running || output_eos) {
                if (stream && started && !running) {
                    AAudioStream_requestPause(stream);
                    started = false;
                }
                cv_.wait_for(lk, std::chrono::milliseconds(20));
                continue;
            }
        }
        if (!stream && reopened_at.time_since_epoch().count() != 0 &&
            std::chrono::steady_clock::now() - reopened_at >= std::chrono::milliseconds(500)) {
            reopened_at = std::chrono::steady_clock::now();
            open_stream();
        }
        if (stream && !started) started = AAudioStream_requestStart(stream) == AAUDIO_OK;
        feed_decoder(codec, src.ex, &input_eos);
        AMediaCodecBufferInfo bi{};
        const ssize_t oi = AMediaCodec_dequeueOutputBuffer(codec, &bi, 5000);
        if (oi == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat* of = AMediaCodec_getOutputFormat(codec);
            int32_t r = rate, c = channels, e = encoding;
            if (of) {
                AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_SAMPLE_RATE, &r);
                AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &c);
                AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_PCM_ENCODING, &e);
                AMediaFormat_delete(of);
            }
            encoding = e;
            if (r != rate || c != channels) {
                rate = r;
                channels = c;
                last_frame.clear();
                open_stream();
                if (tap) {
                    tap->unprepare();
                    tap->prepare(rate, std::max(1, channels), kTapFrames);
                    tap_start = true;
                }
            }
            MLR_LOGI(kTag, "movie: sound %d Hz, %d channel(s), %s", rate, channels, encoding == 4 ? "float" : "16-bit");
            continue;
        }
        if (oi < 0) continue;
        if (bi.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) output_eos = true;
        size_t cap = 0;
        const uint8_t* out = AMediaCodec_getOutputBuffer(codec, static_cast<size_t>(oi), &cap);
        const int in_ch = std::max(1, channels);
        const size_t bytes_per = encoding == 4 ? 4 : 2;
        const size_t frames = out && bi.size > 0 ? static_cast<size_t>(bi.size) / (bytes_per * in_ch) : 0;
        if (frames && bi.presentationTimeUs >= discard_before && (stream || tap)) {
            const int out_ch = std::min(in_ch, 2);
            samples.resize(frames * in_ch);
            const uint8_t* in = out + bi.offset;
            if (bytes_per == 4) {
                std::memcpy(samples.data(), in, frames * in_ch * 4);
            } else {
                for (size_t i = 0; i < frames * in_ch; ++i) {
                    int16_t v;
                    std::memcpy(&v, in + 2 * i, 2);
                    samples[i] = v / 32768.0f;
                }
            }
            // A rate other than 1: fewer (or more) samples for the same stretch of the movie, so the sound keeps step
            // with the clock. Plain linear interpolation, across the edges of the decoder's buffers.
            const double v = speed();
            std::vector<float>* play = &samples;
            size_t play_frames = frames;
            if (std::fabs(v - 1.0) > 1e-3) {
                if (last_frame.size() != static_cast<size_t>(in_ch)) {
                    last_frame.assign(samples.begin(), samples.begin() + in_ch);
                    resample_at = 1.0;
                }
                resampled.clear();
                auto at = [&](size_t f) { return f == 0 ? last_frame.data() : samples.data() + (f - 1) * in_ch; };
                while (resample_at < static_cast<double>(frames)) {
                    const auto f = static_cast<size_t>(resample_at);
                    const float t = static_cast<float>(resample_at - static_cast<double>(f));
                    const float *p0 = at(f), *p1 = at(f + 1);
                    for (int c = 0; c < in_ch; ++c) resampled.push_back(p0[c] + (p1[c] - p0[c]) * t);
                    resample_at += v;
                }
                resample_at -= static_cast<double>(frames);
                last_frame.assign(samples.end() - in_ch, samples.end());
                play = &resampled;
                play_frames = resampled.size() / in_ch;
            } else {
                last_frame.clear();
            }
            const bool audible = audio_enabled_.load(std::memory_order_relaxed);
            if (tap && audible) {
                const double scale = scale_.load(std::memory_order_relaxed);
                const double r = std::max(0.01f, rate_.load(std::memory_order_relaxed));
                for (size_t f = 0; f < play_frames; f += kTapFrames) {
                    const int n = static_cast<int>(std::min<size_t>(kTapFrames, play_frames - f));
                    tap->process(play->data() + f * in_ch, n, in_ch,
                                 static_cast<int64_t>(bi.presentationTimeUs / scale + f * 1e6 * r / rate),
                                 static_cast<int64_t>(n * 1e6 * r / rate), tap_start);
                    tap_start = false;
                }
            }
            const float gain = muted_.load(std::memory_order_relaxed) || !audible
                                   ? 0.0f
                                   : std::clamp(volume_.load(std::memory_order_relaxed), 0.0f, 1.0f) *
                                         std::clamp(mix_volume_.load(std::memory_order_relaxed), 0.0f, 1.0f);
            pcm.resize(play_frames * out_ch);
            for (size_t f = 0; f < play_frames; ++f) {
                const float* p = play->data() + f * in_ch;
                auto ch = [&](int c) { return c < in_ch ? p[c] : 0.0f; };
                float l = p[0], r = ch(1);
                if (in_ch > 2) {  // FL FR FC LFE BL BR ...: a plain downmix
                    const float c = ch(2) * 0.7071f;
                    l = (l + c + ch(4) * 0.7071f) * 0.6f;
                    r = (r + c + ch(5) * 0.7071f) * 0.6f;
                }
                pcm[f * out_ch] = static_cast<int16_t>(std::clamp(l * gain, -1.0f, 1.0f) * 32767.0f);
                if (out_ch > 1) pcm[f * out_ch + 1] = static_cast<int16_t>(std::clamp(r * gain, -1.0f, 1.0f) * 32767.0f);
            }
            // No output stream: a tap still gets the sound at the pace of the movie.
            if (!stream) std::this_thread::sleep_for(std::chrono::microseconds(static_cast<int64_t>(play_frames * 1000000 / std::max(1, rate))));
            size_t done = 0;
            while (stream && done < play_frames && !stop_.load(std::memory_order_acquire)) {
                const aaudio_result_t w = AAudioStream_write(stream, pcm.data() + done * out_ch, static_cast<int32_t>(play_frames - done), 50000000);
                if (w < 0) {
                    // The output device changed (headphones, Bluetooth): the stream is dead, the rest of the movie
                    // plays on a new one. A failed open is tried again at most twice a second.
                    const auto now = std::chrono::steady_clock::now();
                    if (now - reopened_at >= std::chrono::milliseconds(500)) {
                        reopened_at = now;
                        MLR_LOGW(kTag, "movie: sound stream error (%s): reopening it", AAudio_convertResultToText(w));
                        open_stream();
                    }
                    break;
                }
                done += static_cast<size_t>(w);
                std::lock_guard<std::mutex> lk(mu_);
                if (seek_gen_ != gen || !clock_running_) break;
            }
        }
        AMediaCodec_releaseOutputBuffer(codec, static_cast<size_t>(oi), false);
    }
    if (tap) tap->unprepare();
    if (stream) {
        AAudioStream_requestStop(stream);
        AAudioStream_close(stream);
    }
    AMediaCodec_stop(codec);
    AMediaCodec_delete(codec);
}

// --- CVPixelBuffer / CMFormatDescription ----------------------------------------------------------------------------
namespace {
objc::ObjcClass* g_pb_cls = nullptr;
objc::ObjcClass* g_fd_cls = nullptr;
struct PixelBufferObj : objc::ObjcObject {
    std::shared_ptr<VideoFrame> frame;
    uint32_t format = kPixelFormatNv12;
};
struct FormatDescObj : objc::ObjcObject {
    FormatDescription d;
};
}  // namespace

void register_pixel_buffer_class(void* nsobject_class) {
    auto* base = static_cast<objc::ObjcClass*>(nsobject_class);
    g_pb_cls = objc::register_class("__CVPixelBuffer", base, sizeof(PixelBufferObj));
    g_fd_cls = objc::register_class("__CMFormatDescription", base, sizeof(FormatDescObj));
}

void* make_pixel_buffer(std::shared_ptr<VideoFrame> frame, uint32_t pixel_format) {
    if (!g_pb_cls || !frame) return nullptr;
    if (pixel_format == kPixelFormatBgra) make_bgra(*frame);
    auto* o = objc::make_object<PixelBufferObj>(g_pb_cls);
    o->frame = std::move(frame);
    o->format = pixel_format;
    return o;
}

bool pixel_buffer_view(const void* pb, PixelBufferView* out) {
    const auto* o = static_cast<const objc::ObjcObject*>(pb);
    if (!o || !g_pb_cls || o->isa != g_pb_cls) return false;
    const auto* p = static_cast<const PixelBufferObj*>(o);
    VideoFrame* f = p->frame.get();
    if (!f) return false;
    *out = PixelBufferView{};
    out->width = f->width;
    out->height = f->height;
    out->format = p->format;
    if (p->format == kPixelFormatBgra) {
        out->base[0] = f->bgra.data();
        out->stride[0] = static_cast<size_t>(f->width) * 4;
        out->plane_width[0] = f->width;
        out->plane_height[0] = f->height;
        out->bytes = f->bgra.size();
        return true;
    }
    out->planes = 2;
    for (int i = 0; i < 2; ++i) {
        out->base[i] = f->plane(i);
        out->stride[i] = i == 0 ? f->y_stride : f->uv_stride;
        out->plane_width[i] = i == 0 ? f->width : f->width / 2;
        out->plane_height[i] = i == 0 ? f->height : f->height / 2;
    }
    out->bytes = f->data.size();
    return true;
}

void* make_format_description(const MediaInfo& info, bool video) {
    if (!g_fd_cls) return nullptr;
    auto* o = objc::make_object<FormatDescObj>(g_fd_cls);
    o->d.video = video;
    if (video) {
        o->d.fourcc = info.video_fourcc;
        o->d.width = info.width;
        o->d.height = info.height;
    } else {
        o->d.fourcc = info.audio_fourcc;
        AudioStreamDescription& a = o->d.audio.asbd;
        a.sample_rate = info.audio_rate;
        a.format_id = info.audio_fourcc;
        a.frames_per_packet = info.audio_fourcc == 0x61616320 ? 1024 : 0;
        a.channels = static_cast<uint32_t>(info.audio_channels);
        // kAudioChannelLayoutTag_Mono / _Stereo / _DiscreteInOrder | channels
        o->d.audio.layout_tag = a.channels == 1 ? (100u << 16) | 1 : a.channels == 2 ? (101u << 16) | 2 : (147u << 16) | a.channels;
    }
    return o;
}

const FormatDescription* format_description(const void* fd) {
    const auto* o = static_cast<const objc::ObjcObject*>(fd);
    if (!o || !g_fd_cls || o->isa != g_fd_cls) return nullptr;
    return &static_cast<const FormatDescObj*>(o)->d;
}

}  // namespace machlator::frameworks::av
