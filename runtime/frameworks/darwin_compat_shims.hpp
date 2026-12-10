#pragma once

#include "../loader/dyld_compat.hpp"
#include "../loader/symbol_resolver.hpp"

namespace machlator::frameworks {

// Host implementations of what macOS arm64 games import beyond the core's first set. Carried over from the Lies of P
// port (UE4 4.27, LiesofP 1.5.0), where they ran that game: libSystem calls Cyberpunk 2077 never makes (Mach ports and
// exception ports of PLCrashReporter, malloc zones, posix_spawn, a few BSD socket calls, vm_page_size and friends), dyld
// image queries, CoreVideo (CVDisplayLink), IOKit HID and power sources, Carbon keyboard layout, Security code signing,
// and the Steam API: libsteam_api.dylib is registered as host-provided and never mapped, so the game runs offline
// without a Steam client.
//
// Core code since 0.1.68 (it was the UE4 module's ue4_shims.cpp; nothing in it is Unreal's): the UE module registers it
// for its games, and the runner registers it for a game that has neither an engine module nor a profile (Control,
// 0.1.67 log 174258), after every other core shim. Cyberpunk 2077 (a profile, no module) keeps the set it was tested
// with: these registrations replace some of the core's own per library.
void register_darwin_compat_shims(loader::SymbolResolver& resolver, loader::DyldRuntime& dyld);

// The text of an os_log message (_os_log_impl's format string and its packed argument buffer, libtrace's layout), as
// the shims write it to the run's log. For tests.
std::string format_os_log_message(const char* fmt, const uint8_t* buf, uint32_t size);

}  // namespace machlator::frameworks
