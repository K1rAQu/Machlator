#pragma once

#include <atomic>
#include <cstdint>

// The system the program is told it runs on, in every place a program can ask: sysctl and uname, SystemVersion.plist, sw_vers,
// NSProcessInfo and Gestalt.
//
// A program for Apple silicon is told macOS 15.5. An old Intel one is told what a Mac tells it: macOS answers 10.16 to a program
// linked with an SDK before 11, as so many of them compare the second number alone. DiRT 3 wants "10.6.4 or later", took the 5 of
// 15.5 for less than its 6 and ended with a message. The last system with 32-bit programs was 10.14, so they are told that one.
namespace machlator::darwin {

struct SystemVersion {
    int major, minor, patch;
    const char* name;     // ProductName
    const char* version;  // ProductVersion
    const char* build;
    const char* release;  // of the kernel
    const char* kernel;   // kern.version up to the processor's name
};

inline constexpr SystemVersion kSystemNow{15, 5, 0, "macOS", "15.5", "24F74", "24.5.0",
                                          "Darwin Kernel Version 24.5.0: Thu Apr 17 11:00:00 PDT 2025; root:xnu-11417.121.6~2/"};
inline constexpr SystemVersion kSystemForOldPrograms{10, 16, 0, "Mac OS X", "10.16", "24F74", "24.5.0",
                                                     "Darwin Kernel Version 24.5.0: Thu Apr 17 11:00:00 PDT 2025; root:xnu-11417.121.6~2/"};
inline constexpr SystemVersion kSystemFor32Bit{10, 14, 6, "Mac OS X", "10.14.6", "18G9323", "18.7.0",
                                               "Darwin Kernel Version 18.7.0: Tue Jun 22 19:37:08 PDT 2021; root:xnu-4903.278.70~1/"};

inline std::atomic<const SystemVersion*> g_system_version{&kSystemNow};

inline const SystemVersion& system_version() noexcept { return *g_system_version.load(std::memory_order_acquire); }

// Before any of the program's code runs. sdk: what the program was linked with, major << 16 | minor << 8 | patch; 0: it does not say.
inline void system_version_for_intel(uint32_t sdk, bool bits32) noexcept {
    g_system_version.store(bits32 ? &kSystemFor32Bit : sdk < (11u << 16) ? &kSystemForOldPrograms : &kSystemNow, std::memory_order_release);
}

}  // namespace machlator::darwin
