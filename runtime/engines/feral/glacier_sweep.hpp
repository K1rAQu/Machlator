// A loop of the Glacier engine (Deus Ex: Mankind Divided, x86-64) that may not end, and its repair.
//
// The engine moves one shape against another (a character against a triangle of the level) by narrowing a triangle in the
// difference of the two, in two phases that share one count of 20 rounds: "while (count--)" around another "while (count--)".
// When the inner one uses the count up, it leaves -1 behind, which the outer one takes for "go on": the first phase begins
// again in the middle of the second. Mostly that ends by itself after some rounds. A few times in a million it goes round
// until the count has come down through all 2^32 values, and the game stands still for minutes. It is the game's own fault:
// the same code run by an x86-64 processor itself does it as well.
//
// The repair changes three places: the count is 128, so the second phase comes to its end (26 to 61 rounds were seen where 20
// did not do), and a count used up means "they do not meet", which is what the function says after its outer loop.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>

namespace machlator::engines::feral {

struct SweepLoop {
    size_t count = 0;       // the four bytes of the number of rounds
    size_t second_end = 0;  // the second phase has used the count up: a short jump goes here
    size_t first_end = 0;   // the first one has: the same
    static constexpr uint32_t kRounds = 0x7f;
    static constexpr uint8_t kToMiss[2][2] = {{0xeb, 0x10}, {0xeb, 0x06}};  // from second_end, from first_end
};

// The loop in the program's code, found by what it is made of; none when it is not there exactly once or differs in anything.
inline std::optional<SweepLoop> find_sweep_loop(const uint8_t* code, size_t size) {
    //   neg ebx; mov r14d, ebx; jmp <outer>;  dec r14d; jmp <outer>;  xor eax, eax; add rsp, ...
    constexpr uint8_t kNeg[] = {0xf7, 0xdb, 0x41, 0x89, 0xde, 0xe9}, kDec[] = {0x41, 0xff, 0xce, 0xe9},
                      kMiss[] = {0x31, 0xc0, 0x48, 0x81, 0xc4};
    constexpr uint8_t kCount[] = {0x41, 0xbe, 0x13, 0x00, 0x00, 0x00};  // mov r14d, 19
    constexpr size_t kLength = 23, kBefore = 0x400;
    const std::string_view all(reinterpret_cast<const char*>(code), size);
    const auto text = [](const auto& bytes) { return std::string_view(reinterpret_cast<const char*>(bytes), sizeof(bytes)); };
    const auto target = [&](size_t jump) {  // of the five-byte jump there
        int32_t by = 0;
        std::memcpy(&by, code + jump + 1, 4);
        return static_cast<int64_t>(jump) + 5 + by;
    };
    std::optional<SweepLoop> found;
    for (size_t at = all.find(text(kNeg)); at != all.npos; at = all.find(text(kNeg), at + 1)) {
        if (size - at < kLength || all.substr(at + 10, 4) != text(kDec) || all.substr(at + 18, 5) != text(kMiss)) continue;
        const int64_t outer = target(at + 5);
        if (outer != target(at + 13) || outer < 0 || outer >= static_cast<int64_t>(at) || at - static_cast<size_t>(outer) > kBefore) continue;
        const size_t from = at > kBefore ? at - kBefore : 0;
        const std::string_view before = all.substr(from, static_cast<size_t>(outer) - from);
        const size_t count = before.find(text(kCount));
        if (count == before.npos || before.find(text(kCount), count + 1) != before.npos) continue;
        if (found) return std::nullopt;
        found = SweepLoop{from + count + 2, at, at + 10};
    }
    return found;
}

// `code` must be writable.
inline void bound_sweep_loop(uint8_t* code, const SweepLoop& l) {
    std::memcpy(code + l.count, &SweepLoop::kRounds, 4);
    std::memcpy(code + l.second_end, SweepLoop::kToMiss[0], 2);
    std::memcpy(code + l.first_end, SweepLoop::kToMiss[1], 2);
}

}  // namespace machlator::engines::feral
