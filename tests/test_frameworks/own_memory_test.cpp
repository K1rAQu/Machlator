// runtime/core/own_memory.hpp: both ways of copying give the same answers, also at the edge of what can be read.
#include "core/own_memory.hpp"

#include <cstdio>
#include <thread>
#include <vector>

using namespace machlator::core;

static int g_checks, g_failed;
#define CHECK(x) \
    do { \
        ++g_checks; \
        if (!(x)) { \
            ++g_failed; \
            std::printf("FAILED line %d (%s): %s\n", __LINE__, own_memory::g_file_first ? "file" : "kernel", #x); \
        } \
    } while (0)

static void copies() {
    const size_t page = static_cast<size_t>(getpagesize()), n = 5 * own_memory::kSlot + 123;
    std::vector<uint8_t> a(n), b(n + 1, 0xEE);
    for (size_t i = 0; i < n; ++i) a[i] = static_cast<uint8_t>(i * 31 + i / 777);
    errno = 77;
    CHECK(read_own_memory(b.data(), a.data(), n) == n && std::memcmp(a.data(), b.data(), n) == 0 && b[n] == 0xEE);
    std::vector<uint8_t> c(n);
    CHECK(write_own_memory(c.data(), a.data(), n) == n && c == a);
    CHECK(read_own_memory(b.data(), nullptr, 0) == 0);

    // [two pages | nothing | one page that can only be read]
    auto* const m = static_cast<uint8_t*>(mmap(nullptr, 4 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    std::memset(m, 0x5A, 4 * page);
    mprotect(m + 2 * page, page, PROT_NONE);
    mprotect(m + 3 * page, page, PROT_READ);
    uint64_t v = 0;
    CHECK(read_own_memory(&v, m + 3 * page, 8) == 8 && v == 0x5A5A5A5A5A5A5A5Aull);
    CHECK(read_own_memory(&v, m + 2 * page, 8) == 0);
    CHECK(read_own_memory(&v, nullptr, 8) == 0);
    CHECK(read_own_memory(&v, reinterpret_cast<void*>(~uint64_t{0} << 13), 8) == 0);
    CHECK(write_own_memory(m + 2 * page, &v, 8) == 0);
    CHECK(write_own_memory(m + 3 * page, &v, 8) == 0);
    v = 0x1122334455667788ull;
    CHECK(write_own_memory(m + page, &v, 8) == 8 && std::memcmp(m + page, &v, 8) == 0);
    // Up to the edge, and no byte further.
    std::vector<uint8_t> d(4 * page, 0);
    const size_t got = read_own_memory(d.data(), m + 8, 4 * page - 8);
    CHECK(got == 2 * page - 8 && std::memcmp(d.data(), m + 8, got) == 0 && d[got] == 0);
    std::memset(d.data(), 0x33, d.size());
    const size_t put = write_own_memory(m + 8, d.data(), 4 * page - 8);
    CHECK(put == 2 * page - 8 && m[7] == 0x5A && m[8] == 0x33 && m[2 * page - 1] == 0x33);
    munmap(m, 4 * page);
    CHECK(read_own_memory(&v, m, 8) == 0);
    CHECK(errno == 77);
}

// Memory a driver put there: the kernel's own page of clocks ("[vvar]") is such a mapping, as a dma-buf's is.
static void drivers_pages() {
    uintptr_t at = 0;
    if (FILE* f = std::fopen("/proc/self/maps", "r")) {
        char line[512];
        while (!at && std::fgets(line, sizeof(line), f)) {
            unsigned long lo = 0;
            if (std::strstr(line, "[vvar]") && std::sscanf(line, "%lx-", &lo) == 1) at = lo;
        }
        std::fclose(f);
    }
    uint64_t v = 0;
    iovec local{&v, 8}, remote{reinterpret_cast<void*>(at), 8};
    if (!at || process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == 8) {
        std::printf("no such page here: not checked\n");
        return;
    }
    CHECK(read_own_memory(&v, reinterpret_cast<void*>(at), 8) == 8);
    CHECK(own_memory::g_file_first);
    CHECK(read_own_memory(&v, reinterpret_cast<void*>(at + 8), 8) == 8);
    own_memory::g_file_first = false;
}

// More threads than slots, each with a text of its own.
static void side_by_side() {
    std::atomic<int> wrong{0};
    std::vector<std::thread> all;
    for (int t = 0; t < 3 * own_memory::kSlots / 2; ++t) {
        all.emplace_back([&wrong, t] {
            std::vector<uint8_t> a(own_memory::kSlot + 500, static_cast<uint8_t>(t + 1)), b(a.size());
            for (int k = 0; k < 60; ++k) {
                const size_t n = k % 7 == 0 ? a.size() : 16 + static_cast<size_t>(k);
                std::memset(b.data(), 0, n);
                const bool ok = k % 2 ? read_own_memory(b.data(), a.data(), n) == n : write_own_memory(b.data(), a.data(), n) == n;
                if (!ok || std::memcmp(a.data(), b.data(), n) != 0) ++wrong;
            }
        });
    }
    for (std::thread& t : all) t.join();
    CHECK(wrong == 0);
}

int main() {
    copies();
    CHECK(!own_memory::g_file_first);  // what cannot be read by either is no reason to change over
    drivers_pages();
    side_by_side();
    own_memory::g_file_first = true;
    side_by_side();
    copies();
    std::printf("own memory: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
