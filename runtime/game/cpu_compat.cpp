#include "cpu_compat.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <vector>

#include "../core/logger.hpp"
#include "../loader/dyld_compat.hpp"
#include "verified_patch.hpp"

namespace machlator::game {
namespace {

constexpr const char* kTag = "MLR_RUN";

// CPUs without FEAT_SHA3 (no HWCAP_SHA3; the game is built for Apple M1, which has it): the main binary uses EOR3
// (three-way vector XOR, 91 sites, e.g. the hash loop at 0x101027eb8) unconditionally, so such a phone dies with
// SIGILL ILL_ILLOPC the first time one runs (2026-12-04 crash report, thread redDispatcher5). Each EOR3 becomes a
// branch to a stub of two plain EORs (or one ORR) that branches back to the next instruction: same result, same
// registers, no flags touched. The stubs live in one page allocated within branch range (+-128 MiB) of every site,
// just below the image (the game's __text is ~83 MiB). Sites are found by encoding in the image's instruction
// sections; the group is written whole or not at all (apply_patch_group compares every word first).
// CPUs without FEAT_FRINTTS (no HWCAP2_FRINT, ARMv8.2 cores such as Snapdragon 865 / 870 / 888): the main binary has 31
// vector FRINT32X (0x100fbc6bc.., 0x103f24aec..), each directly followed by FCVTZS to int32 (clang's lrintf). FRINT32X
// becomes FRINTX in place (same rounding mode and inexact flag, ARMv8.0): for values that fit in int32 the FCVTZS result
// is identical; outside int32 (undefined behaviour in the source) FCVTZS saturates instead of giving INT_MIN, and NaN
// gives 0 instead of INT_MIN. FRINT64X becomes FRINTX the same way. One word each, verified, no stubs.
void patch_frint_without_frintts(loader::LoadedImage* img) {
#if defined(__aarch64__)
#ifndef HWCAP2_FRINT
#define HWCAP2_FRINT (1 << 8)
#endif
    if ((getauxval(AT_HWCAP2) & HWCAP2_FRINT) != 0) return;
    const auto base = static_cast<uintptr_t>(img->base);
    std::vector<VerifiedInsnPatch> patches;
    for (const auto& seg : img->parsed.segments) {
        for (const auto& sec : seg.sections) {
            if ((sec.flags & 0x80000400u) == 0 || sec.size < 4) continue;
            auto* host = static_cast<const uint32_t*>(img->vm_to_host(sec.addr));
            if (!host) continue;
            const size_t n = static_cast<size_t>(sec.size / 4);
            for (size_t i = 0; i < n; ++i) {
                // FRINT32X / FRINT64X (vector, 2S / 4S / 2D): 0 Q 1 01110 0 sz 1 00001 1111o 10 Rn Rd
                if ((host[i] & 0xBFBFEC00u) == 0x2E21E800u) {
                    const auto addr = reinterpret_cast<uintptr_t>(host + i);
                    patches.push_back({"frint32x_to_frintx", addr - base, host[i], (host[i] & ~0xF000u) | 0x9000u});
                }
            }
        }
    }
    if (patches.empty()) return;
    const bool ok = apply_patch_group(base, patches.data(), patches.size(), "frint_without_frintts");
    MLR_LOGI(kTag, "CPU without FRINTTS: %zu FRINT32X/FRINT64X instructions of the game %s", patches.size(),
             ok ? "now run as FRINTX" : "NOT patched (the game will stop with SIGILL when it runs one)");
#else
    (void)img;
#endif
}

void patch_eor3_without_sha3(loader::LoadedImage* img) {
#if defined(__aarch64__)
#ifndef HWCAP_SHA3
#define HWCAP_SHA3 (1 << 17)
#endif
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
    if ((getauxval(AT_HWCAP) & HWCAP_SHA3) != 0) return;
    const auto base = static_cast<uintptr_t>(img->base);
    struct Site {
        uintptr_t addr;
        uint32_t word;
    };
    std::vector<Site> sites;
    for (const auto& seg : img->parsed.segments) {
        for (const auto& sec : seg.sections) {
            if ((sec.flags & 0x80000400u) == 0 || sec.size < 4) continue;  // S_ATTR_(PURE|SOME)_INSTRUCTIONS
            auto* host = static_cast<const uint32_t*>(img->vm_to_host(sec.addr));
            if (!host) continue;
            const size_t n = static_cast<size_t>(sec.size / 4);
            for (size_t i = 0; i < n; ++i) {
                if ((host[i] & 0xFFE08000u) == 0xCE000000u) {  // EOR3 Vd.16B, Vn.16B, Vm.16B, Va.16B
                    sites.push_back({reinterpret_cast<uintptr_t>(host + i), host[i]});
                }
            }
        }
    }
    if (sites.empty()) {
        MLR_LOGI(kTag, "CPU without SHA3: the game binary has no EOR3; nothing to patch");
        return;
    }
    uintptr_t lo = sites.front().addr, hi = sites.front().addr;
    for (const Site& s : sites) {
        lo = std::min(lo, s.addr);
        hi = std::max(hi, s.addr);
    }
    const uintptr_t page_sz = static_cast<uintptr_t>(getpagesize());
    const size_t bytes = ((sites.size() * 3 * 4) + page_sz - 1) & ~(page_sz - 1);
    constexpr intptr_t kRange = (128ll << 20) - (1 << 20);  // B reach, with a margin
    auto in_range = [&](uintptr_t p) {
        return static_cast<intptr_t>(hi - p) < kRange && static_cast<intptr_t>(p + bytes - lo) < kRange;
    };
    uint32_t* pool = nullptr;
    for (int k = 1; k <= 96 && !pool; ++k) {
        const uintptr_t want = (img->span_start - static_cast<uintptr_t>(k) * (1u << 20) - bytes) & ~(page_sz - 1);
        if (!in_range(want)) break;
        void* p = mmap(reinterpret_cast<void*>(want), bytes, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (p == MAP_FAILED) continue;
        if (reinterpret_cast<uintptr_t>(p) == want || in_range(reinterpret_cast<uintptr_t>(p))) {
            pool = static_cast<uint32_t*>(p);
        } else {
            munmap(p, bytes);  // an old kernel took the address as a hint and put it elsewhere
        }
    }
    if (!pool) {
        MLR_LOGE(kTag, "CPU without SHA3: no free memory within branch range of the game's %zu EOR3 instructions; "
                 "the game will stop with SIGILL when it runs one", sites.size());
        return;
    }
    auto vec_eor = [](uint32_t d, uint32_t n, uint32_t m) { return 0x6E201C00u | (m << 16) | (n << 5) | d; };
    auto branch = [](uintptr_t from, uintptr_t to) {
        return 0x14000000u | (static_cast<uint32_t>((static_cast<intptr_t>(to) - static_cast<intptr_t>(from)) >> 2) &
                              0x03FFFFFFu);
    };
    std::vector<VerifiedInsnPatch> patches;
    patches.reserve(sites.size());
    uint32_t* w = pool;
    for (const Site& s : sites) {
        const uint32_t d = s.word & 31u, n = (s.word >> 5) & 31u, a = (s.word >> 10) & 31u, m = (s.word >> 16) & 31u;
        uint32_t* stub = w;
        if (d != a) {  // d = n ^ m (d may be n or m), then d ^= a (a untouched)
            *w++ = vec_eor(d, n, m);
            *w++ = vec_eor(d, d, a);
        } else if (d != m) {  // d is a: d ^= n, then d ^= m (m untouched)
            *w++ = vec_eor(d, d, n);
            *w++ = vec_eor(d, d, m);
        } else {  // d = a = m: n ^ a ^ a = n
            *w++ = 0x4EA01C00u | (n << 16) | (n << 5) | d;  // ORR Vd.16B, Vn.16B, Vn.16B (MOV)
        }
        *w = branch(reinterpret_cast<uintptr_t>(w), s.addr + 4);
        ++w;
        patches.push_back({"eor3_to_stub", s.addr - base, s.word, branch(s.addr, reinterpret_cast<uintptr_t>(stub))});
    }
    __builtin___clear_cache(reinterpret_cast<char*>(pool), reinterpret_cast<char*>(w));
    if (mprotect(pool, bytes, PROT_READ | PROT_EXEC) != 0) {
        MLR_LOGE(kTag, "CPU without SHA3: making the EOR3 stubs executable failed (errno %d); not patched", errno);
        munmap(pool, bytes);
        return;
    }
#if defined(PR_SET_VMA) && defined(PR_SET_VMA_ANON_NAME)
    prctl(PR_SET_VMA, PR_SET_VMA_ANON_NAME, reinterpret_cast<uintptr_t>(pool), bytes,
          reinterpret_cast<uintptr_t>("machlator eor3 stubs"));
#endif
    const bool ok = apply_patch_group(base, patches.data(), patches.size(), "eor3_without_sha3");
    MLR_LOGI(kTag, "CPU without SHA3: %zu EOR3 instructions of the game %s (stubs at %p, %zu bytes)", sites.size(),
             ok ? "now run as two EORs" : "NOT patched (the game will stop with SIGILL when it runs one)",
             static_cast<void*>(pool), bytes);
#else
    (void)img;
#endif
}

}  // namespace

void apply_cpu_compat_patches(loader::LoadedImage* img) {
    patch_eor3_without_sha3(img);
    patch_frint_without_frintts(img);
}

}  // namespace machlator::game
