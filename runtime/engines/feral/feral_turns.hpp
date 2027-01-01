// The turns Feral's Direct3D takes with its OpenGL context (x86-64 programs), found in the program.
//
// Feral's ports draw through a Direct3D of their own over OpenGL, and each call of it takes the context and leaves it again:
// a level of Sleeping Dogs 3300 to 5500 times a frame. The two functions for it are methods of the class CMacOpenGLContext, one
// after the other in its table of virtual functions, and do little themselves: they call CGL and the thread's own values, ten
// functions of the system for one turn. For translated code each of them is a way over the border and back.
//
// The class is found by its name (C++ run-time type information), the two functions by the fields they use. What they do is
//   take:  nothing without a context; CGLLockContext; a count one up; the first time CGLSetCurrentContext, and two values of
//          the thread: the context and the object
//   leave: the count one down; CGLUnlockContext; the last time CGLSetCurrentContext(NULL), and both values NULL
// Which two values is not read from the code but seen in the program's own first turn (TurnKeys).

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <optional>

namespace machlator::engines::feral {

// Where the object keeps what a turn needs.
struct TurnFields {
    uint32_t ready = 0;    // 8 bytes: 0 = there is no context
    uint32_t context = 0;  // the CGLContextObj
    uint32_t depth = 0;    // 4 bytes: how often this thread has taken it
    bool operator==(const TurnFields&) const = default;
};

namespace detail {
struct Head {  // of a function
    const uint8_t* code;
    size_t size, at = 0;
    // goes behind the next place with these bytes, at most `within` further on
    bool find(std::initializer_list<uint8_t> bytes, size_t within) {
        for (size_t i = at; i <= at + within && i + bytes.size() <= size; ++i) {
            if (std::memcmp(code + i, bytes.begin(), bytes.size()) != 0) continue;
            at = i + bytes.size();
            return true;
        }
        return false;
    }
    bool number(uint32_t& out) {
        if (size - at < 4) return false;
        std::memcpy(&out, code + at, 4);
        at += 4;
        return true;
    }
    bool same(uint32_t value) {
        uint32_t here = 0;
        return number(here) && here == value;
    }
};
}  // namespace detail

// `code`: a function's first bytes. The object is in rbx.
inline std::optional<TurnFields> fields_of_take(const uint8_t* code, size_t size) {
    detail::Head h{code, size};
    TurnFields f;
    const bool ok = h.find({0x48, 0x83, 0xbb}, 16) && h.number(f.ready) && h.find({0x00, 0x74}, 0) &&  // cmp [ready], 0; je
                    h.find({0x48, 0x8b, 0xbb}, 1) && h.number(f.context) && h.find({0xe8}, 0) &&       // mov rdi, [context]; call
                    h.find({0x8b, 0x8b}, 8) && h.number(f.depth) &&                                    // mov ecx, [depth]
                    h.find({0xff, 0xc1, 0x89, 0x8b}, 0) && h.same(f.depth);                            // inc ecx; mov [depth], ecx
    return ok ? std::optional(f) : std::nullopt;
}
inline std::optional<TurnFields> fields_of_leave(const uint8_t* code, size_t size) {
    detail::Head h{code, size};
    TurnFields f;
    const bool ok = h.find({0x48, 0x83, 0xbb}, 16) && h.number(f.ready) && h.find({0x00, 0x74}, 0) &&
                    h.find({0xff, 0x8b}, 1) && h.number(f.depth) &&                                    // dec [depth]
                    h.find({0x48, 0x8b, 0xbb}, 12) && h.number(f.context) && h.find({0xe8}, 0);
    return ok ? std::optional(f) : std::nullopt;
}

// Which of the thread's values a turn sets, seen in one of the program's own: the table before it, while it lasts and after.
struct TurnKeys {
    static constexpr size_t kNone = ~size_t{0};
    size_t context = kNone, object = kNone;

    // False when anything else has changed, or not exactly one value became each of the two.
    bool taken(void* const* before, void* const* now, size_t count, const void* c, const void* o) {
        *this = {};
        if (c == o) return false;
        for (size_t i = 0; i < count; ++i) {
            if (before[i] == now[i]) continue;
            size_t& key = now[i] == c ? context : object;
            if ((now[i] != c && now[i] != o) || before[i] || key != kNone) return *this = {}, false;
            key = i;
        }
        return known();
    }
    bool known() const { return context != kNone && object != kNone; }
};

}  // namespace machlator::engines::feral
