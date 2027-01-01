// runtime/darwin/far_address.hpp: what a program gets that asks for memory where a phone's process does not reach.
#include <cstdio>
#include <cstring>

#include "../../runtime/darwin/far_address.hpp"

using namespace machlator::darwin;

static int g_failed = 0;
static void check(bool ok, const char* what) {
    if (!ok) ++g_failed, std::printf("FAIL %s\n", what);
}

int main() {
    constexpr uintptr_t kPhone = uintptr_t{1} << 39, kGiB = uintptr_t{1} << 30;
    check(far_address::beyond(0xf3200000000, 4 * kGiB + 0x10000, kPhone), "Tomb Raider's place is past 512 GB");
    check(!far_address::beyond(0xf3200000000, 4 * kGiB, uintptr_t{1} << 48), "but not where a process has more");
    check(!far_address::beyond(64 * kGiB, 4 * kGiB, kPhone), "an address the phone has is left alone");
    check(far_address::beyond(kPhone - kGiB, 2 * kGiB, kPhone), "one that begins below the end and goes past it");
    check(!far_address::beyond(uintptr_t{1} << 47, kGiB, kPhone) && !far_address::beyond(~uintptr_t{0} - 4095, 4096, kPhone) &&
              !far_address::beyond((uintptr_t{1} << 47) - kGiB, 2 * kGiB, kPhone),
          "what a Mac does not have either is refused as before");
    const uintptr_t end = far_address::end_of_space();
    check(end >= kPhone && (end & (end - 1)) == 0 && reinterpret_cast<uintptr_t>(&end) < end, "the end of this process");

    constexpr int kFlags = MAP_PRIVATE | MAP_ANONYMOUS;
    void* const large = far_address::map(0xf3200000000, 4 * kGiB + 0x10000, PROT_NONE, kFlags);
    check(large != MAP_FAILED && (reinterpret_cast<uintptr_t>(large) & (4 * kGiB - 1)) == 0, "4 GB, aligned to 4 GB");
    check(mprotect(static_cast<char*>(large) + 4 * kGiB, 0x10000, PROT_READ | PROT_WRITE) == 0, "to its end");
    std::memset(static_cast<char*>(large) + 4 * kGiB, 1, 0x10000);
    check(munmap(large, 4 * kGiB + 0x10000) == 0, "given back");
    void* const small = far_address::map(0xf3200010000, 100, PROT_READ | PROT_WRITE, kFlags);
    check(small != MAP_FAILED && (reinterpret_cast<uintptr_t>(small) & 0xffff) == 0, "a small one with its smaller alignment");
    std::memset(small, 1, 100);
    void* const page = far_address::map(0xf3200001000, 4096, PROT_READ, kFlags);
    check(page != MAP_FAILED && *static_cast<char*>(page) == 0, "a page");
    std::printf("far_address: %s\n", g_failed ? "FAILED" : "OK");
    return g_failed != 0;
}
