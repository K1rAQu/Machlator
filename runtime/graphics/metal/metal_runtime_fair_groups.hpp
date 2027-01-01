// The mark of a kernel whose threadgroups wait for each other (air_waiting_loops.hpp), and when it has to go again.
//
// Turnip lets the waves of a marked kernel take turns. On Adreno 6xx and 7xx the hardware does that right for no more than eight
// waves at a time, so Turnip runs no more of them there; and a marked kernel with a barrier and a group of more than eight waves
// it does not run at all: it ends the program (Mesa 27, ir3.c, "requires forward progress but uses more than 8 waves"). Such a
// group is compiled without the mark, as every kernel was before there was one.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace machlator::gfx::metal::fair_groups {

inline constexpr uint32_t kWaves = 8, kLanes = 64;

// Whether a group of so many threads may be more than such hardware takes turns with.
inline bool too_many(uint32_t threads) { return threads > kWaves * kLanes; }

// Takes the mark out of a module. Returns whether there was one.
inline bool drop_mark(std::vector<uint32_t>& words) {
    static constexpr char kSet[] = "NonSemantic.dxil-spirv.quirks";
    constexpr uint32_t kImport = 11, kExtInst = 12, kFunction = 54, kMark = 15;
    if (words.size() < 5 || words[0] != 0x07230203u) return false;
    uint32_t set = 0;
    for (size_t i = 5; i < words.size();) {
        const uint32_t count = words[i] >> 16, op = words[i] & 0xffffu;
        if (count == 0 || count > words.size() - i || op == kFunction) return false;  // the mark stands before the functions
        if (op == kImport && count >= 2 + (sizeof(kSet) + 3) / 4 && std::memcmp(&words[i + 2], kSet, sizeof(kSet)) == 0) {
            set = words[i + 1];
        } else if (op == kExtInst && count == 5 && set != 0 && words[i + 3] == set && words[i + 4] == kMark) {
            words.erase(words.begin() + static_cast<std::ptrdiff_t>(i), words.begin() + static_cast<std::ptrdiff_t>(i + count));
            return true;
        }
        i += count;
    }
    return false;
}

}  // namespace machlator::gfx::metal::fair_groups
