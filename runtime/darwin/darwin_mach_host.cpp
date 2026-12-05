// Mach host and task statistics: mach_host_self, host_statistics, task_info.
//
// Unreal Engine 4 reads them when it starts and then at every memory-stats call (FMacPlatformMemory::GetStats /
// GetConstants). Evidence: Lies of P 1.5.0 calls mach_host_self, host_statistics(flavor 2) and task_info(flavor 20)
// from its static initializers (log machlator_20261206_004928: without them the engine computed a size from
// uninitialised numbers, failed an 8 EiB mmap and aborted in its error path); Stray's port needed the same.
// Carried over from the Lies of P port (frameworks_lop.cpp), where it ran the game.
//
// Flavors are answered from /proc; one that is not implemented returns KERN_INVALID_ARGUMENT and is logged with
// its caller, never filled with made-up data.

#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "../core/logger.hpp"

namespace {

constexpr const char* kTag = "MLR_MACH";
constexpr int kKernSuccess = 0, kKernInvalidArgument = 4;

// /proc/meminfo in KiB.
bool read_meminfo(uint64_t& total_kib, uint64_t& avail_kib) {
    total_kib = avail_kib = 0;
    FILE* f = std::fopen("/proc/meminfo", "re");
    if (!f) return false;
    char line[128];
    while (std::fgets(line, sizeof(line), f)) {
        unsigned long long v = 0;
        if (std::sscanf(line, "MemTotal: %llu", &v) == 1) total_kib = v;
        else if (std::sscanf(line, "MemAvailable: %llu", &v) == 1) avail_kib = v;
    }
    std::fclose(f);
    return total_kib != 0;
}

bool read_self_rss(uint64_t& rss_bytes, uint64_t& peak_bytes, uint64_t& vsize_bytes) {
    rss_bytes = peak_bytes = vsize_bytes = 0;
    FILE* f = std::fopen("/proc/self/status", "re");
    if (!f) return false;
    char line[128];
    while (std::fgets(line, sizeof(line), f)) {
        unsigned long long v = 0;
        if (std::sscanf(line, "VmRSS: %llu", &v) == 1) rss_bytes = v * 1024;
        else if (std::sscanf(line, "VmHWM: %llu", &v) == 1) peak_bytes = v * 1024;
        else if (std::sscanf(line, "VmSize: %llu", &v) == 1) vsize_bytes = v * 1024;
    }
    std::fclose(f);
    return rss_bytes != 0;
}

}  // namespace

// A send right to the host port: any non-zero name; nothing here can be sent to it.
extern "C" uint32_t darwin_mach_host_self() { return 0x0b03; }

// host_statistics(host, flavor, info, *count). HOST_VM_INFO (2): struct vm_statistics, 15 natural_t (free_count,
// active_count, inactive_count, wire_count, ...), in pages. HOST_CPU_LOAD_INFO (3): 4 tick counters.
extern "C" int darwin_host_statistics(uint32_t, int flavor, uint32_t* info, uint32_t* count) {
    if (!info || !count) return kKernInvalidArgument;
    if (flavor == 2) {
        uint32_t st[15] = {};
        uint64_t total = 0, avail = 0;
        read_meminfo(total, avail);
        const uint64_t page_kib = std::max<uint64_t>(1, static_cast<uint64_t>(getpagesize()) / 1024);
        st[0] = static_cast<uint32_t>(avail / page_kib);                             // free_count
        st[1] = static_cast<uint32_t>((total > avail ? total - avail : 0) / page_kib);  // active_count
        const uint32_t n = std::min<uint32_t>(*count, 15);
        std::memcpy(info, st, n * 4);
        *count = n;
        return kKernSuccess;
    }
    if (flavor == 3) {
        const uint32_t n = std::min<uint32_t>(*count, 4);
        std::memset(info, 0, n * 4);
        *count = n;
        return kKernSuccess;
    }
    MLR_LOGW(kTag, "host_statistics(flavor %d) called from %p: not supported (KERN_INVALID_ARGUMENT)", flavor,
             __builtin_return_address(0));
    return kKernInvalidArgument;
}

// task_info(task, flavor, info, *count), for this process.
extern "C" int darwin_task_info(uint32_t, int flavor, uint32_t* info, uint32_t* count) {
    if (!info || !count) return kKernInvalidArgument;
    uint64_t rss = 0, peak = 0, vsize = 0;
    read_self_rss(rss, peak, vsize);
    rusage ru{};
    ::getrusage(RUSAGE_SELF, &ru);
    auto put = [&](const void* src, size_t bytes, uint32_t natural_count) {
        const uint32_t n = std::min<uint32_t>(*count, natural_count);
        std::memset(info, 0, n * 4);
        std::memcpy(info, src, std::min<size_t>(bytes, n * 4));
        *count = n;
    };
    if (flavor == 20) {  // MACH_TASK_BASIC_INFO
        struct {
            uint64_t virtual_size, resident_size, resident_size_max;
            int32_t user_sec, user_usec, sys_sec, sys_usec;
            int32_t policy, suspend_count;
        } bi{vsize, rss, peak, static_cast<int32_t>(ru.ru_utime.tv_sec), static_cast<int32_t>(ru.ru_utime.tv_usec),
             static_cast<int32_t>(ru.ru_stime.tv_sec), static_cast<int32_t>(ru.ru_stime.tv_usec), 1, 0};
        static_assert(sizeof(bi) == 48);
        put(&bi, sizeof(bi), 12);
        return kKernSuccess;
    }
    if (flavor == 5) {  // TASK_BASIC_INFO_64 (packed 4)
#pragma pack(push, 4)
        struct {
            int32_t suspend_count;
            uint64_t virtual_size, resident_size;
            int32_t user_sec, user_usec, sys_sec, sys_usec;
            int32_t policy;
        } bi{0, vsize, rss, static_cast<int32_t>(ru.ru_utime.tv_sec), static_cast<int32_t>(ru.ru_utime.tv_usec),
             static_cast<int32_t>(ru.ru_stime.tv_sec), static_cast<int32_t>(ru.ru_stime.tv_usec), 1};
#pragma pack(pop)
        static_assert(sizeof(bi) == 40);
        put(&bi, sizeof(bi), 10);
        return kKernSuccess;
    }
    if (flavor == 22) {  // TASK_VM_INFO: virtual_size @0, page_size @12, resident @16, peak @24, phys_footprint @144
        uint8_t vi[93 * 4] = {};
        const uint32_t page = static_cast<uint32_t>(getpagesize());
        std::memcpy(vi + 0, &vsize, 8);
        std::memcpy(vi + 12, &page, 4);
        std::memcpy(vi + 16, &rss, 8);
        std::memcpy(vi + 24, &peak, 8);
        std::memcpy(vi + 48, &rss, 8);   // internal
        std::memcpy(vi + 56, &peak, 8);  // internal_peak
        std::memcpy(vi + 144, &rss, 8);  // phys_footprint
        put(vi, sizeof(vi), 93);
        return kKernSuccess;
    }
    if (flavor == 3) {  // TASK_THREAD_TIMES_INFO: user_time, system_time of live threads
        int32_t tt[4] = {static_cast<int32_t>(ru.ru_utime.tv_sec), static_cast<int32_t>(ru.ru_utime.tv_usec),
                         static_cast<int32_t>(ru.ru_stime.tv_sec), static_cast<int32_t>(ru.ru_stime.tv_usec)};
        put(tt, sizeof(tt), 4);
        return kKernSuccess;
    }
    MLR_LOGW(kTag, "task_info(flavor %d) called from %p: not supported (KERN_INVALID_ARGUMENT)", flavor,
             __builtin_return_address(0));
    return kKernInvalidArgument;
}
