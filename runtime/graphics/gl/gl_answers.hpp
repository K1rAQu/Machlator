#pragma once

#include <ctime>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <string>
#include <string_view>

#include "../../darwin/darwin_sync.hpp"
#include "gl_host.hpp"

// The OpenGL calls a program gets an answer from, or that take its memory before they return. Mesa works a program's calls off
// on a thread of its own (mesa_glthread), and at one of these the program stands until that thread is through with all the
// calls before it. With performance diagnostics on ("Thread waits", darwin::counting_waits) they are timed on the thread that
// shows the frames, and a line every 10 s says what they cost a frame. Otherwise a call costs one look at a flag more.
namespace machlator::gfx::gl {

struct AnswerCount {
    std::atomic<uint64_t> ns{0};
    std::atomic<uint32_t> calls{0};
};
inline thread_local bool t_shows_frames = false;

template <int I, typename F>
struct Answer;
template <int I, typename R, typename... A>
struct Answer<I, R(A...)> {
    static inline R (*host)(A...) = nullptr;
    static inline AnswerCount count;
    static R call(A... a) {
        if (!t_shows_frames || !darwin::counting_waits()) [[likely]] return host(a...);
        const Timer timer;
        return host(a...);
    }
    struct Timer {
        int64_t from = now();
        ~Timer() {
            count.ns.fetch_add(static_cast<uint64_t>(now() - from), std::memory_order_relaxed);
            count.calls.fetch_add(1, std::memory_order_relaxed);
        }
        static int64_t now() {
            timespec t{};
            clock_gettime(CLOCK_MONOTONIC, &t);
            return int64_t{t.tv_sec} * 1'000'000'000 + t.tv_nsec;
        }
    };
    static void* take(void* fn) {
        host = reinterpret_cast<R (*)(A...)>(fn);
        return reinterpret_cast<void*>(&call);
    }
};

struct AnswerEntry {
    const char* name;
    void* (*take)(void* host);
    AnswerCount* count;
};
template <int I, typename F>
constexpr AnswerEntry answer(const char* name) { return {name, &Answer<I, F>::take, &Answer<I, F>::count}; }

inline const AnswerEntry kAnswers[] = {
    answer<0, void*(GLenum, GLenum)>("glMapBuffer"),
    answer<1, void*(GLenum, intptr_t, intptr_t, GLbitfield)>("glMapBufferRange"),
    answer<2, void(GLenum, intptr_t, const void*, GLenum)>("glBufferData"),
    answer<3, void(GLenum, intptr_t, intptr_t, const void*)>("glBufferSubData"),
    answer<4, void(GLenum, intptr_t, intptr_t, void*)>("glGetBufferSubData"),
    answer<5, void*(GLenum, GLbitfield)>("glFenceSync"),
    answer<6, GLenum(void*, GLbitfield, uint64_t)>("glClientWaitSync"),
    answer<7, void(void*, GLenum, GLsizei, GLsizei*, GLint*)>("glGetSynciv"),
    answer<8, void(GLuint, GLenum, GLint*)>("glGetQueryObjectiv"),
    answer<9, void(GLuint, GLenum, GLuint*)>("glGetQueryObjectuiv"),
    answer<10, void(GLuint, GLenum, uint64_t*)>("glGetQueryObjectui64v"),
    answer<11, void(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*)>("glTexSubImage2D"),
    answer<12, void(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const void*)>("glCompressedTexSubImage2D"),
    answer<13, void(GLenum, GLint, GLenum, GLenum, void*)>("glGetTexImage"),
    answer<14, GLenum(GLenum)>("glCheckFramebufferStatus"),
    answer<15, GLint(GLuint, const char*)>("glGetUniformLocation"),
    answer<16, GLenum()>("glGetError"),
    answer<17, void()>("glFlush"),
    answer<18, void()>("glFinish"),
    answer<19, void(GLuint, GLenum, GLint*)>("glGetQueryObjectivARB"),
    answer<20, void(GLuint, GLenum, GLuint*)>("glGetQueryObjectuivARB"),
    answer<21, void*(GLenum, GLenum)>("glMapBufferARB"),
    answer<22, void(GLenum, intptr_t, const void*, GLenum)>("glBufferDataARB"),
    answer<23, void(GLenum, intptr_t, intptr_t, const void*)>("glBufferSubDataARB"),
};

// What a program is to call for `host`: `host` itself for every function that is not one of these.
inline void* answer_entry(std::string_view name, void* host) {
    for (const AnswerEntry& a : kAnswers) {
        if (host && name == a.name) return a.take(host);
    }
    return host;
}

// The calling thread shows a frame. The line for the log every 10 s, empty at other times.
inline std::string answers_of_frame() {
    if (!darwin::counting_waits()) return {};
    static std::atomic<int64_t> s_from{0};
    static std::atomic<uint32_t> s_frames{0};
    using Clock = Answer<16, GLenum()>::Timer;
    t_shows_frames = true;
    const uint32_t frames = s_frames.fetch_add(1, std::memory_order_relaxed) + 1;
    const int64_t now = Clock::now();
    int64_t from = s_from.load(std::memory_order_relaxed);
    if (now - from < 10'000'000'000 || !s_from.compare_exchange_strong(from, now)) return {};
    s_frames.store(0, std::memory_order_relaxed);
    std::string list;
    double all = 0;
    char b[160];
    for (const AnswerEntry& a : kAnswers) {
        const double ms = static_cast<double>(a.count->ns.exchange(0, std::memory_order_relaxed)) * 1e-6 / frames;
        const uint32_t calls = a.count->calls.exchange(0, std::memory_order_relaxed);
        all += ms;
        if (calls == 0 || (ms < 0.005 && calls < frames)) continue;
        std::snprintf(b, sizeof(b), " | %s %.2f in %.1f", a.name, ms, static_cast<double>(calls) / frames);
        list += b;
    }
    if (!from || list.empty()) return {};
    std::snprintf(b, sizeof(b), "OpenGL calls that wait %.1fs, ms per frame (in how many calls) on the thread that shows them: %.2f in all",
                  static_cast<double>(now - from) * 1e-9, all);
    return b + list;
}

}  // namespace machlator::gfx::gl
