#pragma once

#include "../../loader/dyld_compat.hpp"
#include "../../loader/symbol_resolver.hpp"

namespace machlator::frameworks {

// Host implementations of what Unreal Engine 4 games for macOS arm64 import beyond what the core provides. Carried
// over from the Lies of P port (UE4 4.27, LiesofP 1.5.0), where they ran that game: libSystem calls Cyberpunk 2077
// never makes (Mach ports and exception ports of PLCrashReporter, malloc zones, posix_spawn, a few BSD socket calls,
// vm_page_size and friends), dyld image queries, CoreVideo (CVDisplayLink), IOKit HID and power sources, Carbon
// keyboard layout, Security code signing, and the Steam API: libsteam_api.dylib is registered as host-provided and
// never mapped, so the game runs offline without a Steam client.
//
// Registered after every core shim: it only fills names nobody else provides.
void register_ue4_shims(loader::SymbolResolver& resolver, loader::DyldRuntime& dyld);

}  // namespace machlator::frameworks
