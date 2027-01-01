// Memory at an address a Mac's process can have and a phone's cannot. macOS gives a program 128 TB; the kernels of many phones
// end a process at 512 GB. A program that asks for a fixed place beyond that (Tomb Raider: 4 GB at 0xf3200000000, 2027-01-01) was
// told that there is no memory and went on with a null pointer. What it gets is the same amount somewhere else, with the alignment
// of the address it named: a program that uses the answer runs, one that wants that very place sees that it is another.
#pragma once

#include <cstddef>
#include <cstdint>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <unistd.h>

namespace machlator::darwin::far_address {

// The highest address a process can have, rounded up: the program's stack lies right below it.
inline uintptr_t end_of_space() {
    static const uintptr_t s_end = [] {
        uintptr_t end = uintptr_t{1} << 39;
        while (end <= getauxval(AT_RANDOM)) end <<= 1;
        return end;
    }();
    return s_end;
}
// Past the phone's end and not past a Mac's.
inline bool beyond(uintptr_t addr, size_t len, uintptr_t end) {
    constexpr uintptr_t kMacsEnd = uintptr_t{1} << 47;
    return addr + len > end && addr < kMacsEnd && len <= kMacsEnd - addr;
}
inline void* map(uintptr_t addr, size_t len, int prot, int flags) {
    constexpr uintptr_t kMost = uintptr_t{1} << 32;
    uintptr_t align = addr & (~addr + 1);
    if (align == 0 || align > kMost) align = kMost;
    const auto page = static_cast<uintptr_t>(getpagesize());
    len = (len + page - 1) & ~(page - 1);
    if (align <= page) return ::mmap(nullptr, len, prot, flags, -1, 0);
    void* const raw = ::mmap(nullptr, len + align, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (raw == MAP_FAILED) return MAP_FAILED;
    const auto from = reinterpret_cast<uintptr_t>(raw);
    const uintptr_t at = (from + align - 1) & ~(align - 1);
    if (at > from) ::munmap(raw, at - from);
    if (from + align > at) ::munmap(reinterpret_cast<void*>(at + len), from + align - at);
    // in the place kept for it, so nothing else can be there
    return ::mmap(reinterpret_cast<void*>(at), len, prot, flags | MAP_FIXED, -1, 0);
}

}  // namespace machlator::darwin::far_address
