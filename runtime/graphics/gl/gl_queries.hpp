#pragma once

#include <ctime>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

#include "gl_host.hpp"

// A program that asks which of its objects can be seen (occlusion queries) and waits for the answers.
//
// An engine draws the boxes of its objects in the middle of a frame and reads at the beginning of the next one how much of each was
// seen. Mesa hands the GPU a frame's work when the frame is shown, so an engine whose drawing thread goes straight on to the next
// frame asks while the GPU has hardly begun, and stands there until it has done the whole frame: 4.6 - 5.1 ms of 18 a frame in
// Borderlands: The Pre-Sequel with its rendering thread, which waited with the GPU 40 % busy. So where such waits are seen, the work
// up to the queries is submitted as soon as the program goes on to another target after them: the GPU does it while the rest of the
// frame is still being recorded, and the answers are there in time. A target ends at that place anyway, so nothing is loaded or stored
// twice. It is tried for 120 frames and kept when the waits have become shorter by a fifth at least.
// MACHLATOR_GL_EARLY=0: never; 1: from the first frame on.
namespace machlator::gfx::gl {

class EarlySubmit {
public:
    // The program has ended a query on this thread.
    void ended(GLenum target) noexcept {
        constexpr GLenum kSamples = 0x8914, kAny = 0x8C2F, kAnyConservative = 0x8D6A;
        if (target == kSamples || target == kAny || target == kAnyConservative) open_ = true;
    }
    // It goes on to another target. True: what was drawn so far is to be submitted first.
    bool before_target() noexcept {
        if (!open_) return false;
        open_ = false;
        if (state_ != State::kTrying && state_ != State::kOn) return false;
        ++submitted_;
        return true;
    }
    void waited(int64_t ns) noexcept { waited_ += ns; }
    // For an answer that is asked for until it is there.
    void polled(bool there, int64_t now) noexcept {
        if (!there) {
            if (!asked_) asked_ = now;
        } else if (asked_) {
            waited_ += now - asked_, asked_ = 0;
        }
    }
    // The thread has shown a frame. What is to be said of it in the log, mostly nothing.
    std::string frame() {
        const int64_t ns = waited_;
        waited_ = 0;
        open_ = false;
        if (state_ == State::kUnknown) {
            const char* const want = std::getenv("MACHLATOR_GL_EARLY");
            state_ = want && !std::strcmp(want, "0") ? State::kNever : want && !std::strcmp(want, "1") ? State::kOn : State::kOff;
        }
        if (state_ == State::kNever || (state_ == State::kOn && !before_ns_)) return {};
        sum_ += ns;
        if (++frames_ < kFrames) return {};
        const int64_t mean = sum_ / kFrames;
        const uint32_t submitted = submitted_;
        sum_ = 0, frames_ = 0, submitted_ = 0;
        char b[240] = {};
        switch (state_) {
        case State::kOff:
            if (rest_ && --rest_) break;
            if (mean < kWorthNs) break;
            state_ = State::kTrying, before_ns_ = mean, settling_ = true;
            std::snprintf(b, sizeof(b), "the program waits %.1f ms a frame for what its visibility queries say: what is drawn up to them is "
                          "submitted at once from now on", static_cast<double>(mean) * 1e-6);
            break;
        case State::kTrying:
            if (settling_) {  // the first frames of it
                settling_ = false;
                break;
            }
            state_ = submitted && mean < before_ns_ - before_ns_ / 5 ? State::kOn : State::kOff;
            std::snprintf(b, sizeof(b), "submitting at the queries: %.1f ms a frame of waiting for them, %.1f before, %.1f submissions a frame: %s",
                          static_cast<double>(mean) * 1e-6, static_cast<double>(before_ns_) * 1e-6, static_cast<double>(submitted) / kFrames,
                          state_ == State::kOn ? "kept" : "no use, left off");
            if (state_ == State::kOff) rest_ = kRest;
            break;
        default: break;
        }
        return b;
    }

private:
    static constexpr int kFrames = 120;
    static constexpr int kRest = 30;  // times kFrames before it is tried once more
    static constexpr int64_t kWorthNs = 500'000;
    enum class State { kUnknown, kNever, kOff, kTrying, kOn };
    State state_ = State::kUnknown;
    bool open_ = false;      // queries have ended since the last target
    bool settling_ = false;
    int frames_ = 0, rest_ = 0;
    uint32_t submitted_ = 0;
    int64_t waited_ = 0, sum_ = 0, before_ns_ = 0, asked_ = 0;
};
inline thread_local EarlySubmit t_early;  // of the thread that draws

inline int64_t query_clock() noexcept {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return int64_t{t.tv_sec} * 1'000'000'000 + t.tv_nsec;
}

// Before another target is bound or an image of the bound one is changed.
inline void target_changes() {
    if (!t_early.before_target()) return;
    if (const Egl* const e = egl()) e->Flush();
}

template <int I>
struct QueryEnd {
    static inline void (*host)(GLenum) = nullptr;
    static void call(GLenum target) {
        host(target);
        t_early.ended(target);
    }
};
template <int I, typename T>
struct QueryAnswer {
    static inline void (*host)(GLuint, GLenum, T*) = nullptr;
    static void call(GLuint query, GLenum what, T* to) {
        constexpr GLenum kResult = 0x8866, kAvailable = 0x8867;
        if (what != kResult && what != kAvailable) return host(query, what, to);
        const int64_t from = query_clock();
        host(query, what, to);
        if (what == kAvailable) {
            if (to) t_early.polled(*to != 0, from);
            return;
        }
        const int64_t ns = query_clock() - from;
        if (ns > 20'000) t_early.waited(ns);
        t_early.polled(true, from);
    }
};
template <int I, typename F>
struct TargetImage;
template <int I, typename... A>
struct TargetImage<I, void(A...)> {
    static inline void (*host)(A...) = nullptr;
    static void call(A... a) {
        target_changes();
        host(a...);
    }
};
template <typename Call>
void* taken(void* fn) {
    Call::host = reinterpret_cast<decltype(Call::host)>(fn);
    return reinterpret_cast<void*>(&Call::call);
}

// What a program is to call for `host`: `host` itself for every function that is not one of these.
inline void* query_entry(std::string_view name, void* host) {
    if (!host) return host;
    if (name == "glEndQuery") return taken<QueryEnd<0>>(host);
    if (name == "glEndQueryARB") return taken<QueryEnd<1>>(host);
    if (name == "glGetQueryObjectiv") return taken<QueryAnswer<0, GLint>>(host);
    if (name == "glGetQueryObjectuiv") return taken<QueryAnswer<1, GLuint>>(host);
    if (name == "glGetQueryObjectui64v") return taken<QueryAnswer<2, uint64_t>>(host);
    if (name == "glGetQueryObjecti64v") return taken<QueryAnswer<3, int64_t>>(host);
    if (name == "glGetQueryObjectivARB") return taken<QueryAnswer<4, GLint>>(host);
    if (name == "glGetQueryObjectuivARB") return taken<QueryAnswer<5, GLuint>>(host);
    if (name == "glFramebufferTexture2D") return taken<TargetImage<0, void(GLenum, GLenum, GLenum, GLuint, GLint)>>(host);
    if (name == "glFramebufferTexture2DEXT") return taken<TargetImage<1, void(GLenum, GLenum, GLenum, GLuint, GLint)>>(host);
    if (name == "glFramebufferRenderbuffer") return taken<TargetImage<2, void(GLenum, GLenum, GLenum, GLuint)>>(host);
    if (name == "glFramebufferRenderbufferEXT") return taken<TargetImage<3, void(GLenum, GLenum, GLenum, GLuint)>>(host);
    return host;
}

}  // namespace machlator::gfx::gl
