// What a game hears about its add-ons when it calls ISteamApps itself (runtime/frameworks/steam_bridge.cpp), with a made-up
// client in place of Valve's (steam_add_ons_client.cpp). Run by run_small_pieces_test.py: the client's folder is the argument.
#include "frameworks/steam_bridge.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

#include "core/logger.hpp"
#include "darwin/darwin_abi.hpp"

namespace {
int g_checks = 0, g_failed = 0;
std::map<std::string, void*> g_registered;
void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("FAIL  %s\n", what);
    }
}
}  // namespace

// The parts of the runtime the bridge leans on.
namespace machlator {
void log_msg(LogLevel, const char*, const char* fmt, ...) {
    if (!std::getenv("LOG")) return;
    va_list a;
    va_start(a, fmt);
    std::vprintf(fmt, a);
    va_end(a);
    std::puts("");
}
namespace loader {
void SymbolResolver::register_host_library_symbol(const std::string&, const std::string& name, void* addr) { g_registered[name] = addr; }
void DyldRuntime::add_host_provided_dylib(const std::string&) {}
LoadedImage* DyldRuntime::find_loaded(const std::string&) const { return nullptr; }
void* DyldRuntime::lookup_symbol(LoadedImage*, const std::string&) const { return nullptr; }
}  // namespace loader
namespace darwin {
void set_dlsym_hook(const std::string&, DlsymHookFn) {}
void add_moved_folder(const std::string&, const std::string&) {}
void add_told_folder(const std::string&) {}
}  // namespace darwin
}  // namespace machlator

namespace {
template <typename R, typename... A>
R call(void* object, int slot, A... a) {
    return reinterpret_cast<R (*)(void*, A...)>((*static_cast<void***>(object))[slot])(object, a...);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    setenv("MACHLATOR_STEAM_LIBDIR", argv[1], 1);
    // Installed: 10, 40 and 11, which the account does not own. Left out of the installation: 20, 50 and 21, not owned either.
    setenv("MACHLATOR_STEAM_DLC", "10,11,40", 1);
    setenv("MACHLATOR_STEAM_DLC_ABSENT", "20:123456789012,21:5,50:900,60:0", 1);
    alignas(16) static char resolver[sizeof(machlator::loader::SymbolResolver)], dyld[sizeof(machlator::loader::DyldRuntime)];
    check(machlator::frameworks::register_steam_bridge(reinterpret_cast<machlator::loader::SymbolResolver&>(resolver),
                                                       reinterpret_cast<machlator::loader::DyldRuntime&>(dyld)), "Steam mode is on");
    const auto create = reinterpret_cast<void* (*)(const char*, int*)>(g_registered["_CreateInterface"]);
    int rc = -1;
    void* client = create ? create("SteamClient017", &rc) : nullptr;
    check(client && rc == 0, "the client's interface");
    if (!client) return 1;
    check(!create("SteamClient999", &rc) && rc == 1, "one it does not have");
    check(create("SteamClient017", &rc) == client, "asked twice: the same");
    check(call<int>(client, 0) == 0 && call<int>(client, 11) == 11 && call<int>(client, 16) == 16 && call<int>(client, 17) == 17,
          "the client's other functions are its own");

    void* apps = call<void*>(client, 15, int32_t{5}, int32_t{6}, static_cast<const char*>("STEAMAPPS_INTERFACE_VERSION008"));
    check(apps && call<void*>(client, 12, int32_t{0}, int32_t{0}, static_cast<const char*>("STEAMAPPS_INTERFACE_VERSION008")) == apps,
          "ISteamApps, both ways");
    if (!apps) return 1;
    check(!call<void*>(client, 15, int32_t{1}, int32_t{6}, static_cast<const char*>("STEAMAPPS_INTERFACE_VERSION008")), "the user and the pipe reach the client");
    const auto owned = [&](uint32_t app) { return call<bool>(apps, 6, app); };
    const auto here = [&](uint32_t app) { return call<bool>(apps, 7, app); };
    uint64_t done = 77, total = 77;
    const auto progress = [&](uint32_t app) { done = total = 77; return call<bool>(apps, 22, app, &done, &total); };
    check(owned(20) && !owned(21) && !owned(60), "who owns what is Steam's word");
    check(here(10), "installed by the launcher and owned");
    check(!here(11), "installed by the launcher and not owned: no");
    check(here(40), "installed by the client");
    check(!here(20) && !here(30), "owned and not here");
    check(progress(20) && done == 0 && total == 123456789012ull, "owned, its files not here: nothing of it is downloaded yet");
    check(!progress(21) && done == 77 && total == 77, "not owned: nothing is downloaded");
    check(progress(50) && done == 3 && total == 9, "what the client says itself comes first");
    check(!progress(10) && !progress(30), "installed, or part of the game's own files: nothing to download");
    check(call<bool>(apps, 22, uint32_t{20}, static_cast<uint64_t*>(nullptr), static_cast<uint64_t*>(nullptr)), "a game that wants no numbers");
    check(call<int>(apps, 10) == 5 && call<int>(apps, 23) == 778 && call<int>(apps, 24) == 124 && call<int>(apps, 0) == 100,
          "the other functions are the client's own, with its object");
    void* old_apps = call<void*>(client, 15, int32_t{5}, int32_t{6}, static_cast<const char*>("STEAMAPPS_INTERFACE_VERSION004"));
    check(old_apps && old_apps != apps && !call<bool>(old_apps, 7, uint32_t{10}), "an older version, whose places are not known, is left alone");
    std::printf("Steam add-ons: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
