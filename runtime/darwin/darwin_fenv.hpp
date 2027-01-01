// <fenv.h> of an arm64 Mac: its fenv_t is the status register and then the control register, eight bytes each. Bionic's is the
// other way round and four bytes each, so a program that looks into one read its own stack there.
//
// The native recompilation of Resident Evil 2 looks: it wants the control register to be zero, and ended itself over what it
// found (0.6.90, 2027-01-01). An Intel program's environment is another one (third_party/aarchx/src/mlr_host.c).
#pragma once

#include <cstdint>
#include <fenv.h>

namespace machlator::darwin::fenv {

struct Environment {
    uint64_t status, control;
};
static_assert(sizeof(Environment) == 16);

constexpr uint64_t kFlags = 0x9f;             // what has happened, in the status register
constexpr uint64_t kTraps = kFlags << 8;      // and what of it is a trap, in the control register
constexpr uint64_t kFlushToZero = 1u << 24;
constexpr int kRounding = 3 << 22;            // a Mac's FE_UPWARD and the others are these two bits where they stand; Bionic's 0 to 3

inline constexpr Environment kDefault{0, 0};
inline constexpr Environment kNoDenormals{0, kFlushToZero};

#if defined(__aarch64__)
inline int get(Environment* to) {
    __asm__ volatile("mrs %0, fpsr" : "=r"(to->status));
    __asm__ volatile("mrs %0, fpcr" : "=r"(to->control));
    return 0;
}
inline int set(const Environment* from) {
    __asm__ volatile("msr fpsr, %0" : : "r"(from->status));
    __asm__ volatile("msr fpcr, %0" : : "r"(from->control));
    return 0;
}
inline int rounding() {
    Environment now;
    get(&now);
    return static_cast<int>(now.control) & kRounding;
}
inline int set_rounding(int mode) {
    if (mode & ~kRounding) return 1;
    Environment now;
    get(&now);
    now.control = (now.control & ~static_cast<uint64_t>(kRounding)) | static_cast<uint64_t>(mode);
    return set(&now);
}
#else  // the PC's tests compile this too
inline int get(Environment* to) {
    *to = {static_cast<uint64_t>(::fetestexcept(FE_ALL_EXCEPT)), static_cast<uint64_t>(::fegetround())};
    return 0;
}
inline int set(const Environment* from) {
    ::feclearexcept(FE_ALL_EXCEPT);
    ::feraiseexcept(static_cast<int>(from->status) & FE_ALL_EXCEPT);
    return ::fesetround(static_cast<int>(from->control));
}
inline int rounding() { return ::fegetround(); }
inline int set_rounding(int mode) { return ::fesetround(mode); }
#endif

// Keeps the environment, forgets what has happened and lets nothing be a trap.
inline int hold(Environment* to) {
    get(to);
    const Environment quiet{to->status & ~kFlags, to->control & ~kTraps};
    return set(&quiet);
}
// Goes back to one, with what has happened since.
inline int update(const Environment* from) {
    Environment now{};
    get(&now);
    const Environment both{from->status | (now.status & kFlags), from->control};
    return set(&both);
}

}  // namespace machlator::darwin::fenv
