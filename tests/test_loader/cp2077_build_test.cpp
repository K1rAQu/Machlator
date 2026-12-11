// runtime/profiles/cp2077/cp2077_build.cpp on the GOG 2.5.0 executable (read only, argument 1) and on a copy of it in
// memory whose functions were moved and whose relative instructions were rewritten, as another store's build has them.
// Arguments 2...: every image offset the profile uses (run_cp2077_build_test.py reads them out of the sources).

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

#include "profiles/cp2077/cp2077_build.hpp"

namespace build = machlator::game::build;

namespace {
int g_failed = 0;
void check(bool ok, const char* what, unsigned long long v = 0) {
    if (ok) return;
    ++g_failed;
    std::printf("FAILED: %s (0x%llx)\n", what, v);
}

struct Func {
    uint64_t lo, hi;
};
// The functions that hold the profile's places (LC_FUNCTION_STARTS of the GOG build).
constexpr Func kFuncs[] = {
    {0x0000ee00, 0x0000eedc}, {0x03c56788, 0x03c5685c}, {0x012c3f30, 0x012c3fe0}, {0x00f9654c, 0x00f965ac},
    {0x00f9163c, 0x00f916c0}, {0x0104e490, 0x0104e514}, {0x03a71a08, 0x03a727a8}, {0x03a73618, 0x03a73630},
    {0x03a96518, 0x03a96a3c}, {0x043959f8, 0x04395a20}, {0x04395adc, 0x043972b0}, {0x043977a4, 0x04397d88},
    {0x0458c690, 0x0458cd08}, {0x04606c68, 0x04606c74}, {0x047bd45c, 0x047bd628}, {0x047c02ec, 0x047c0db0},
    {0x047bf7b0, 0x047bf990}, {0x047c2a2c, 0x047c3008}, {0x047d4660, 0x047d47a0}, {0x047d61f4, 0x047d74e4},
    {0x0160b704, 0x0160b780}, {0x00498f5c, 0x004990ec},
};
constexpr uint64_t kCtor = 0x012be4a4;
constexpr uint64_t kDataShift = 0x7a30;  // every global lies this much further in the moved build

uint64_t adrp_target(uint32_t w, uint64_t at) {
    const uint64_t imm = (static_cast<uint64_t>((w >> 5) & 0x7ffff) << 2) | ((w >> 29) & 3);
    return (at & ~0xfffULL) + static_cast<uint64_t>((static_cast<int64_t>(imm << 43) >> 43) * 4096);
}
uint32_t make_adrp(uint32_t w, uint64_t at, uint64_t target) {
    const auto pages = (static_cast<int64_t>(target & ~0xfffULL) - static_cast<int64_t>(at & ~0xfffULL)) >> 12;
    const auto imm = static_cast<uint32_t>(pages) & 0x1fffff;
    return (w & 0x9f00001fu) | ((imm & 3) << 29) | ((imm >> 2) << 5);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint64_t> sites;
    for (int i = 2; i < argc; ++i) sites.push_back(std::strtoull(argv[i], nullptr, 16));
    constexpr size_t kText = 0x52a4000, kSpan = 0x9d2c000;
    std::vector<uint32_t> gog(kSpan / 4);
    if (!f.read(reinterpret_cast<char*>(gog.data()), kText)) {
        std::printf("cannot read %s\n", argv[1]);
        return 2;
    }
    const auto word = [](const std::vector<uint32_t>& v, uint64_t off) { return v[off / 4]; };

    build::detect(reinterpret_cast<uintptr_t>(gog.data()), kText, kSpan);
    check(build::is_gog(), "the GOG build is recognised");
    for (uint64_t s : sites) {
        check(build::at(s) == s, "GOG offsets pass through", s);
        check(build::word(s, 0x12345678) == 0x12345678, "GOG words pass through", s);
    }

    // The moved build: each function 0x52a4000 + its own place further, in the reverse order, the old one erased.
    std::vector<uint32_t> own = gog;
    constexpr size_t kOwnText = kText + 0x40000;
    uint64_t next = kText + 0x1000;
    std::vector<uint64_t> moved(sizeof(kFuncs) / sizeof(kFuncs[0]));
    for (size_t k = moved.size(); k-- > 0;) {
        const Func& fn = kFuncs[k];
        moved[k] = next;
        for (uint64_t off = fn.lo; off < fn.hi; off += 4) {
            uint32_t w = word(gog, off);
            const uint64_t to = next + (off - fn.lo);
            if ((w & 0x9f000000u) == 0x90000000u) {
                // ADRP and the ADD / LDR / STR of the same register that follow it
                uint64_t page = adrp_target(w, off);
                const uint32_t user = word(gog, off + 4);
                const bool pair = ((user >> 5) & 31) == (w & 31) && ((user & 0xffc00000u) == 0x91000000u || (user & 0xffc00000u) == 0xf9400000u);
                if (pair) {
                    const bool ldr = (user & 0xffc00000u) == 0xf9400000u;
                    const uint64_t target = page + ((user >> 10) & 0xfff) * (ldr ? 8 : 1) + kDataShift;
                    own[to / 4] = make_adrp(w, to, target);
                    own[to / 4 + 1] = (user & 0xffc003ffu) | static_cast<uint32_t>((target & 0xfff) / (ldr ? 8 : 1)) << 10;
                    off += 4;
                    continue;
                }
                w = make_adrp(w, to, page + 0x5000);
            } else if ((w & 0x7c000000u) == 0x14000000u) {
                w = (w & 0xfc000000u) | ((w + 0x1234u) & 0x03ffffffu);
            }
            own[to / 4] = w;
        }
        for (uint64_t off = fn.lo; off < fn.hi; off += 4) own[off / 4] = 0xd4200000u;
        next += ((fn.hi - fn.lo + 0xfff) & ~0xfffULL) + 0x10 * (k + 1);
    }
    own[kCtor / 4] ^= 0x20u;  // not GOG's constructor
    check(next < kOwnText, "room for the moved functions", next);

    build::detect(reinterpret_cast<uintptr_t>(own.data()), kOwnText, kSpan);
    check(!build::is_gog(), "the moved build is not GOG's");
    std::printf("moved build: %s\n", build::summary().c_str());
    check(build::summary().find("not found") == std::string::npos, "every place is found");
    for (uint64_t s : sites) {
        uint64_t want = 0;
        for (size_t k = 0; k < moved.size(); ++k) {
            if (s >= kFuncs[k].lo && s < kFuncs[k].hi) want = moved[k] + (s - kFuncs[k].lo);
        }
        if (s >= 0x52a4000) want = s + kDataShift;  // a global
        check(build::at(s) == want, "offset in the moved build", s);
        if (s < 0x52a4000) {
            check(build::word_is(s, word(gog, s)), "word in the moved build", s);
            check(!build::word_is(s, word(gog, s) ^ 0x80000000u), "a wrong word is refused", s);
        }
    }
    check(build::at(0x1234560) == 0, "an offset outside every place", 0x1234560);

    // A place that occurs twice, and one whose code differs, are refused.
    std::memcpy(&own[0x1000000 / 4], &own[moved[0] / 4], kFuncs[0].hi - kFuncs[0].lo);
    own[(moved[1] + 0x64) / 4] ^= 1u << 10;  // inside the watchdog block (add x1 ... stays relative, so a kept word:)
    own[(moved[1] + 0x6c) / 4] ^= 1u << 5;   // mov w0, #2
    build::detect(reinterpret_cast<uintptr_t>(own.data()), kOwnText, kSpan);
    check(build::at(0x0000ee28) == 0, "a place found twice is not used");
    check(build::at(0x03c567ec) == 0, "changed code is not used");
    check(!build::word_is(0x0000ee28, 0xd2c00088u), "and no word matches there");
    std::printf("damaged build: %s\n", build::summary().c_str());

    // The Steam build's words of CyPort-Android pull request 29, found by its author on the real executable: each must
    // be the GOG word but for the bits the signature leaves out. Checked through a build whose words are Steam's.
    struct Steam {
        uint64_t off;
        uint32_t gog, steam;
    };
    static constexpr Steam kSteam[] = {
        {0x03a73618, 0xb002fda8u, 0xd0029c88u}, {0x03a7361c, 0xf940d508u, 0xf9473108u},
        {0x03c567ec, 0xf001cc61u, 0xf00145a1u}, {0x0458c6b4, 0xf002bcb7u, 0x90044837u},
        {0x0458c6b8, 0x9126a2f7u, 0x9107c2f7u}, {0x0458c88c, 0x9401e8f7u, 0x9401f107u},
        {0x047bf864, 0x94005a64u, 0x94005a65u}, {0x047d46dc, 0x9002aa49u, 0x90026989u},
        {0x047d46e0, 0x791b613fu, 0x790bf13fu}, {0x047d4750, 0x9002aa4au, 0x9002698au},
        {0x047d4754, 0x791b6149u, 0x790bf149u}, {0x047d73ec, 0x972bb6f4u, 0x97fcdc6cu},
        {0x047d7410, 0x972bf073u, 0x9712bbd0u},
    };
    std::vector<uint32_t> steam = gog;
    steam[kCtor / 4] = 0xd0016e68u;
    for (const Steam& s : kSteam) {
        check(steam[s.off / 4] == s.gog, "the pull request's GOG word", s.off);
        steam[s.off / 4] = s.steam;
    }
    build::detect(reinterpret_cast<uintptr_t>(steam.data()), kText, kSpan);
    std::printf("Steam's words: %s\n", build::summary().c_str());
    check(build::summary().find("not found") == std::string::npos, "every place is found with Steam's words");
    for (const Steam& s : kSteam) check(build::word(s.off, s.gog) == s.steam, "Steam's word", s.off);

    std::printf("%s (%zu offsets)\n", g_failed ? "cp2077 build: FAILED" : "cp2077 build: OK", sites.size());
    return g_failed ? 1 : 0;
}
