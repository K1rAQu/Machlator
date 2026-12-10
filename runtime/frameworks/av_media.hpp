#pragma once

// Movie playback for the AVFoundation shim (AVURLAsset / AVPlayerItem / AVPlayer / AVPlayerItemVideoOutput):
// demuxing with the NDK's AMediaExtractor, decoding with AMediaCodec (the phone's hardware decoders), video frames
// handed out as NV12 (kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, what games ask their video output for), the
// sound played through an AAudio stream of its own. No Objective-C here: frameworks_core.cpp wraps it.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace machlator::frameworks::av {

// What a movie file holds (one video track, at most one sound track are used).
struct MediaInfo {
    bool ok = false;           // the file opened and has a video track some decoder here takes
    std::string error;         // why not
    std::string video_mime;    // "video/avc", "video/hevc", ...
    std::string audio_mime;
    uint32_t video_fourcc = 0; // CoreMedia media subtype: 'avc1', 'hvc1', ...
    int width = 0;             // picture size (display size, without the decoder's padding)
    int height = 0;
    float fps = 0.0f;
    int64_t duration_us = 0;
    bool has_audio = false;
    int audio_rate = 0;
    int audio_channels = 0;
};
MediaInfo probe(const std::string& host_path);

// One decoded picture: NV12, plane 0 luma (width x height), plane 1 interleaved CbCr (width x height / 2).
struct VideoFrame {
    int width = 0;
    int height = 0;
    int64_t pts_us = 0;
    size_t y_stride = 0;
    size_t uv_stride = 0;
    std::vector<uint8_t> data;  // luma rows, then chroma rows
    uint8_t* plane(int i) { return i == 0 ? data.data() : data.data() + y_stride * static_cast<size_t>(height); }
};

// One movie being played: its clock, the decoding threads and the sound stream.
class Playback {
public:
    Playback(std::string host_path, MediaInfo info);
    ~Playback();
    Playback(const Playback&) = delete;
    Playback& operator=(const Playback&) = delete;

    const MediaInfo& info() const { return info_; }
    // AVPlayer -play / -pause / -setRate: the clock starts once the first picture is decoded.
    void play();
    void pause();
    bool wants_play() const { return want_play_.load(std::memory_order_acquire); }
    // AVPlayerTimeControlStatus: 0 paused, 1 waiting (play asked, no picture yet), 2 playing.
    int time_control_status() const;
    void seek(int64_t us);
    int64_t time_us() const;
    void set_volume(float v) { volume_.store(v, std::memory_order_relaxed); }
    float volume() const { return volume_.load(std::memory_order_relaxed); }
    void set_muted(bool m) { muted_.store(m, std::memory_order_relaxed); }
    bool muted() const { return muted_.load(std::memory_order_relaxed); }
    // Called once each time the clock reaches the end (from a decoding thread).
    void set_end_callback(std::function<void()> cb);

    // AVPlayerItemVideoOutput: a picture for item time `t` that was not handed out yet (half a frame of slack: games
    // step their item time by 1 / round(fps), the file's timestamps are rounded differently).
    bool has_new_frame(int64_t t_us);
    // The newest picture for `t` (a new one if there is, else the last one handed out); nullptr before the first.
    std::shared_ptr<VideoFrame> frame_for(int64_t t_us, int64_t* pts_us);

    // Stops the threads and forgets the end callback (the owner is going away); frames already decoded stay readable.
    void shutdown();

private:
    void video_thread();
    void audio_thread();
    void start_clock_locked(int64_t now_us);
    int64_t time_locked(int64_t now_us) const;
    void drop_stale_locked(int64_t t_us);
    void check_end();

    const std::string path_;
    const MediaInfo info_;
    const int64_t frame_us_;

    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::shared_ptr<VideoFrame>> frames_;
    std::shared_ptr<VideoFrame> last_;
    bool clock_running_ = false;
    int64_t clock_media_us_ = 0;  // media time at clock_wall_us_ (the time while the clock stands)
    int64_t clock_wall_us_ = 0;
    uint64_t seek_gen_ = 0;
    int64_t seek_target_us_ = 0;
    bool video_eos_ = false;
    bool ended_ = false;
    int64_t play_asked_us_ = 0;
    std::function<void()> on_end_;

    std::atomic<bool> want_play_{false};
    std::atomic<bool> stop_{false};
    std::atomic<float> volume_{1.0f};
    std::atomic<bool> muted_{false};
    std::thread video_;
    std::thread audio_;
};

// CVPixelBuffer (a host Objective-C object, so CFRetain / CFRelease / CVBufferRelease work on it) around a frame.
void register_pixel_buffer_class(void* nsobject_class);
void* make_pixel_buffer(std::shared_ptr<VideoFrame> frame);  // +1
VideoFrame* pixel_buffer_frame(const void* pb);               // nullptr: not one of ours
// CMFormatDescription of a video track: its media subtype.
void* make_format_description(uint32_t fourcc);              // autoreleased
uint32_t format_description_subtype(const void* fd);         // 0: not one of ours

}  // namespace machlator::frameworks::av
