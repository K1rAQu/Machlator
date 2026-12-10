#include "av_media.hpp"

#include <aaudio/AAudio.h>
#include <fcntl.h>
#include <media/NdkImageReader.h>
#include <media/NdkMediaCodec.h>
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

// An opened file and its extractor (closed together).
struct Source {
    int fd = -1;
    AMediaExtractor* ex = nullptr;
    ~Source() {
        if (ex) AMediaExtractor_delete(ex);
        if (fd >= 0) close(fd);
    }
    bool open(const std::string& path, std::string* err) {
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

MediaInfo probe(const std::string& host_path) {
    MediaInfo info;
    Source src;
    if (!src.open(host_path, &info.error)) return info;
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
    if (asrc.open(host_path, nullptr) && asrc.select("audio/", &af, &info.audio_mime) >= 0) {
        int32_t rate = 0, ch = 0;
        AMediaFormat_getInt32(af, AMEDIAFORMAT_KEY_SAMPLE_RATE, &rate);
        AMediaFormat_getInt32(af, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &ch);
        int64_t adur = 0;
        if (AMediaFormat_getInt64(af, AMEDIAFORMAT_KEY_DURATION, &adur)) info.duration_us = std::max(info.duration_us, adur);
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

Playback::Playback(std::string host_path, MediaInfo info)
    : path_(std::move(host_path)),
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
    const int64_t t = clock_media_us_ + (now - clock_wall_us_);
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

void Playback::play() {
    std::lock_guard<std::mutex> lk(mu_);
    if (ended_) {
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
        want_play_.store(false, std::memory_order_release);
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
    if (!src.open(path_, &err) || src.select("video/", &fmt, nullptr) < 0) {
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
    if (!src.open(path_, &err) || src.select("audio/", &fmt, nullptr) < 0) {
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
    bool input_eos = false, output_eos = false;
    uint64_t gen = 0;
    int64_t discard_before = 0;
    while (!stop_.load(std::memory_order_acquire)) {
        bool running = false;
        {
            std::unique_lock<std::mutex> lk(mu_);
            if (seek_gen_ != gen) {
                gen = seek_gen_;
                discard_before = seek_target_us_;
                lk.unlock();
                AMediaCodec_flush(codec);
                AMediaExtractor_seekTo(src.ex, discard_before, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
                input_eos = output_eos = false;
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
                open_stream();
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
        if (frames && bi.presentationTimeUs >= discard_before && stream) {
            const int out_ch = std::min(in_ch, 2);
            const float gain = muted_.load(std::memory_order_relaxed) ? 0.0f : std::clamp(volume_.load(std::memory_order_relaxed), 0.0f, 1.0f);
            pcm.resize(frames * out_ch);
            auto sample = [&](size_t f, int c) -> float {
                if (c >= in_ch) return 0.0f;
                const uint8_t* p = out + bi.offset + (f * in_ch + c) * bytes_per;
                if (bytes_per == 4) {
                    float v;
                    std::memcpy(&v, p, 4);
                    return v;
                }
                int16_t v;
                std::memcpy(&v, p, 2);
                return v / 32768.0f;
            };
            for (size_t f = 0; f < frames; ++f) {
                float l = sample(f, 0), r = out_ch > 1 ? sample(f, 1) : 0.0f;
                if (in_ch > 2) {  // FL FR FC LFE BL BR ...: a plain downmix
                    const float c = sample(f, 2) * 0.7071f;
                    l = (l + c + sample(f, 4) * 0.7071f) * 0.6f;
                    r = (r + c + sample(f, 5) * 0.7071f) * 0.6f;
                }
                pcm[f * out_ch] = static_cast<int16_t>(std::clamp(l * gain, -1.0f, 1.0f) * 32767.0f);
                if (out_ch > 1) pcm[f * out_ch + 1] = static_cast<int16_t>(std::clamp(r * gain, -1.0f, 1.0f) * 32767.0f);
            }
            size_t done = 0;
            while (done < frames && !stop_.load(std::memory_order_acquire)) {
                const aaudio_result_t w = AAudioStream_write(stream, pcm.data() + done * out_ch, static_cast<int32_t>(frames - done), 50000000);
                if (w < 0) break;
                done += static_cast<size_t>(w);
                std::lock_guard<std::mutex> lk(mu_);
                if (seek_gen_ != gen || !clock_running_) break;
            }
        }
        AMediaCodec_releaseOutputBuffer(codec, static_cast<size_t>(oi), false);
    }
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
};
struct FormatDescObj : objc::ObjcObject {
    uint32_t fourcc = 0;
};
}  // namespace

void register_pixel_buffer_class(void* nsobject_class) {
    auto* base = static_cast<objc::ObjcClass*>(nsobject_class);
    g_pb_cls = objc::register_class("__CVPixelBuffer", base, sizeof(PixelBufferObj));
    g_fd_cls = objc::register_class("__CMFormatDescription", base, sizeof(FormatDescObj));
}

void* make_pixel_buffer(std::shared_ptr<VideoFrame> frame) {
    if (!g_pb_cls || !frame) return nullptr;
    auto* o = objc::make_object<PixelBufferObj>(g_pb_cls);
    o->frame = std::move(frame);
    return o;
}

VideoFrame* pixel_buffer_frame(const void* pb) {
    const auto* o = static_cast<const objc::ObjcObject*>(pb);
    if (!o || !g_pb_cls || o->isa != g_pb_cls) return nullptr;
    return static_cast<const PixelBufferObj*>(o)->frame.get();
}

void* make_format_description(uint32_t fourcc) {
    if (!g_fd_cls) return nullptr;
    auto* o = objc::make_object<FormatDescObj>(g_fd_cls);
    o->fourcc = fourcc;
    return objc::autorelease_object(o);
}

uint32_t format_description_subtype(const void* fd) {
    const auto* o = static_cast<const objc::ObjcObject*>(fd);
    if (!o || !g_fd_cls || o->isa != g_fd_cls) return 0;
    return static_cast<const FormatDescObj*>(o)->fourcc;
}

}  // namespace machlator::frameworks::av
