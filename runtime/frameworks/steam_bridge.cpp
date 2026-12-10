#include "steam_bridge.hpp"

#include <dlfcn.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../core/logger.hpp"

namespace machlator::frameworks {
namespace {

constexpr const char* kTag = "MLR_STEAM";
constexpr const char* kIpcName = "com.valvesoftware.steam.ipctool";
constexpr uint32_t kIpcPort = 0x57ea3;      // the name bootstrap_look_up gives for the ipctool service
constexpr uint32_t kIpcVersion = 0x68;      // what libsteam_api expects (it restarts Steam for an older answer)
constexpr uint32_t kCmdGetSteamPath = 14;
constexpr uint32_t kCmdVersion = 100001;
constexpr int kBootstrapUnknownService = 1102;

std::string g_lib_dir;
std::mutex g_mu;
std::map<uint32_t, std::vector<uint8_t>> g_replies;  // receive port -> the reply waiting there
uint32_t g_bootstrap_port = 0x0707;

// --- Valve's Android client, loaded when the game first opens steamclient.dylib ---------------------------------
std::once_flag g_load_once;
void* g_client = nullptr;
using CreateInterfaceFn = void* (*)(const char*, int*);
using BGetCallbackFn = bool (*)(int32_t, void*);
using FreeLastCallbackFn = bool (*)(int32_t);
using GetAPICallResultFn = bool (*)(int32_t, uint64_t, void*, int32_t, int32_t, bool*);
using ReleaseTlmFn = void (*)(bool);
using IsKnownInterfaceFn = bool (*)(const char*);
using NotifyMissingFn = void (*)(int32_t, const char*);
CreateInterfaceFn p_create_interface = nullptr;
BGetCallbackFn p_get_callback = nullptr;
FreeLastCallbackFn p_free_callback = nullptr;
GetAPICallResultFn p_get_call_result = nullptr;
ReleaseTlmFn p_release_tlm = nullptr;
IsKnownInterfaceFn p_is_known = nullptr;
NotifyMissingFn p_notify_missing = nullptr;

// The runtime's handlers for the signals a crash reporter takes: kept, put back if Valve's library replaced them.
constexpr int kGuarded[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP, SIGSYS};
struct sigaction g_saved[sizeof(kGuarded) / sizeof(kGuarded[0])];
std::atomic<int> g_guard_checks{0};

void save_signals() {
    for (size_t i = 0; i < sizeof(kGuarded) / sizeof(kGuarded[0]); ++i) sigaction(kGuarded[i], nullptr, &g_saved[i]);
}

void restore_signals(const char* where) {
    for (size_t i = 0; i < sizeof(kGuarded) / sizeof(kGuarded[0]); ++i) {
        struct sigaction now {};
        sigaction(kGuarded[i], nullptr, &now);
        if (now.sa_sigaction != g_saved[i].sa_sigaction || now.sa_flags != g_saved[i].sa_flags) {
            sigaction(kGuarded[i], &g_saved[i], nullptr);
            MLR_LOGW(kTag, "Steam client replaced the handler of signal %d (%s): the runtime's handler put back",
                     kGuarded[i], where);
        }
    }
}

void load_client() {
    std::call_once(g_load_once, [] {
        save_signals();
        for (const char* dep : {"libtier0_s.so", "libvstdlib_s.so", "libsteamnetworkingsockets.so"}) {
            const std::string p = g_lib_dir + "/" + dep;
            void* h = dlopen(p.c_str(), RTLD_NOW | RTLD_GLOBAL);
            if (!h) MLR_LOGE(kTag, "Steam: cannot load %s: %s", p.c_str(), dlerror());
        }
        const std::string path = g_lib_dir + "/libsteamclient.so";
        g_client = dlopen(path.c_str(), RTLD_NOW | RTLD_GLOBAL);
        restore_signals("dlopen");
        if (!g_client) {
            MLR_LOGE(kTag, "Steam: cannot load %s: %s - the game finds no Steam client", path.c_str(), dlerror());
            return;
        }
        p_create_interface = reinterpret_cast<CreateInterfaceFn>(dlsym(g_client, "CreateInterface"));
        p_get_callback = reinterpret_cast<BGetCallbackFn>(dlsym(g_client, "Steam_BGetCallback"));
        p_free_callback = reinterpret_cast<FreeLastCallbackFn>(dlsym(g_client, "Steam_FreeLastCallback"));
        p_get_call_result = reinterpret_cast<GetAPICallResultFn>(dlsym(g_client, "Steam_GetAPICallResult"));
        p_release_tlm = reinterpret_cast<ReleaseTlmFn>(dlsym(g_client, "Steam_ReleaseThreadLocalMemory"));
        p_is_known = reinterpret_cast<IsKnownInterfaceFn>(dlsym(g_client, "Steam_IsKnownInterface"));
        p_notify_missing = reinterpret_cast<NotifyMissingFn>(dlsym(g_client, "Steam_NotifyMissingInterface"));
        MLR_LOGI(kTag, "Steam: Valve's Android client loaded from %s (CreateInterface %p, BGetCallback %p, "
                 "GetAPICallResult %p) for the game's libsteam_api.dylib", path.c_str(),
                 reinterpret_cast<void*>(p_create_interface), reinterpret_cast<void*>(p_get_callback),
                 reinterpret_cast<void*>(p_get_call_result));
    });
}

// What the game's own Steam client sees, asked the public way (ISteamClient -> ISteamUser), some seconds after the game
// got its client: signed in or not, and as whom. "Steam offline" in a game (Civilization VI 1.4.6, 0.2.89) is then
// either the client's answer or the game's own check. Slots of the public, stable interfaces: ISteamClient
// 0 CreateSteamPipe, 1 BReleaseSteamPipe, 2 ConnectToGlobalUser, 4 ReleaseUser, 5 GetISteamUser; ISteamUser
// 1 BLoggedOn, 2 GetSteamID.
std::once_flag g_probe_once;
void probe_client_state(void* steam_client) {
    std::thread([steam_client] {
        for (int round = 0; round < 3; ++round) {
            std::this_thread::sleep_for(std::chrono::seconds(round == 0 ? 15 : 60));
            void** vt = *static_cast<void***>(steam_client);
            using CreatePipeFn = int32_t (*)(void*);
            using ReleasePipeFn = bool (*)(void*, int32_t);
            using ConnectFn = int32_t (*)(void*, int32_t);
            using ReleaseUserFn = void (*)(void*, int32_t, int32_t);
            using GetUserFn = void* (*)(void*, int32_t, int32_t, const char*);
            const int32_t pipe = reinterpret_cast<CreatePipeFn>(vt[0])(steam_client);
            if (!pipe) {
                MLR_LOGW(kTag, "Steam check: the game's client opens no pipe to the Steam host (host not reached)");
                continue;
            }
            const int32_t user = reinterpret_cast<ConnectFn>(vt[2])(steam_client, pipe);
            void* su = user ? reinterpret_cast<GetUserFn>(vt[5])(steam_client, user, pipe, "SteamUser021") : nullptr;
            if (!su) {
                MLR_LOGW(kTag, "Steam check: pipe %d, user %d: no ISteamUser (no signed-in user on the host)", pipe, user);
            } else {
                void** uvt = *static_cast<void***>(su);
                const bool on = reinterpret_cast<bool (*)(void*)>(uvt[1])(su);
                // CSteamID: 8 bytes, trivially copyable, so returned in x0 on Android's arm64.
                const uint64_t id = reinterpret_cast<uint64_t (*)(void*)>(uvt[2])(su);
                MLR_LOGI(kTag, "Steam check (%d s after start): the game's client is %s, Steam ID %llu", round == 0 ? 15 : 15 + 60 * round,
                         on ? "signed in (BLoggedOn yes)" : "NOT signed in (BLoggedOn no)", static_cast<unsigned long long>(id));
            }
            if (user) reinterpret_cast<ReleaseUserFn>(vt[4])(steam_client, pipe, user);
            reinterpret_cast<ReleasePipeFn>(vt[1])(steam_client, pipe);
        }
    }).detach();
}

// --- steamclient.dylib's exports ------------------------------------------------------------------------------------
void* sc_create_interface(const char* version, int* rc) {
    load_client();
    void* out = p_create_interface ? p_create_interface(version, rc) : nullptr;
    restore_signals("CreateInterface");
    MLR_LOGI(kTag, "Steam: CreateInterface(%s) -> %p", version ? version : "<null>", out);
    if (out && version && std::strncmp(version, "SteamClient", 11) == 0) {
        std::call_once(g_probe_once, [out] { probe_client_state(out); });
    }
    if (!out && rc) *rc = 1;
    return out;
}
bool sc_get_callback(int32_t pipe, void* msg) {
    if (!p_get_callback) return false;
    const bool r = p_get_callback(pipe, msg);
    // The client starts threads and may set up its crash reporter lazily: looked at during the first callbacks.
    if (g_guard_checks.fetch_add(1, std::memory_order_relaxed) < 600) restore_signals("callbacks");
    return r;
}
bool sc_free_last_callback(int32_t pipe) { return p_free_callback ? p_free_callback(pipe) : false; }
bool sc_get_api_call_result(int32_t pipe, uint64_t call, void* data, int32_t size, int32_t expected, bool* failed) {
    if (!p_get_call_result) { if (failed) *failed = true; return false; }
    return p_get_call_result(pipe, call, data, size, expected, failed);
}
void sc_release_tlm(bool all) { if (p_release_tlm) p_release_tlm(all); }
bool sc_is_known_interface(const char* v) { return p_is_known ? p_is_known(v) : false; }
void sc_notify_missing(int32_t pipe, const char* v) {
    MLR_LOGW(kTag, "Steam: the game asked for an interface the client does not know: %s", v ? v : "<null>");
    if (p_notify_missing) p_notify_missing(pipe, v);
}
// Crash reports are not sent from here (Breakpad would take the runtime's signal handlers).
void sc_breakpad_init(uint32_t, const char*, const char*) {}
void sc_breakpad_u32(uint32_t) {}
void sc_breakpad_u64(uint64_t) {}
void sc_breakpad_comment(const char*) {}
void sc_breakpad_write(uint32_t, void*, uint32_t) {}

// --- the ipctool Mach service -------------------------------------------------------------------------------------
int bootstrap_look_up(uint32_t, const char* name, uint32_t* port) {
    if (name && std::strcmp(name, kIpcName) == 0) {
        if (port) *port = kIpcPort;
        MLR_LOGI(kTag, "Steam: bootstrap_look_up(%s) -> the Steam host stands in", name);
        return 0;
    }
    MLR_LOGI(kTag, "bootstrap_look_up(%s): no such service here", name ? name : "<null>");
    if (port) *port = 0;
    return kBootstrapUnknownService;
}

void put32(std::vector<uint8_t>& b, size_t at, uint32_t v) { std::memcpy(b.data() + at, &v, 4); }

}  // namespace

bool steam_bridge_enabled() {
    const char* d = std::getenv("MACHLATOR_STEAM_LIBDIR");
    return d && *d;
}

bool steam_bridge_mach_msg(void* msg, int option, uint32_t send_size, uint32_t rcv_size, uint32_t rcv_name, int* rc) {
    if (g_lib_dir.empty() || !msg) return false;
    auto* h = static_cast<uint8_t*>(msg);
    bool handled = false;
    if (option & 0x1) {  // MACH_SEND_MSG
        uint32_t remote = 0, local = 0, id = 0, size = 0;
        std::memcpy(&size, h + 4, 4);
        std::memcpy(&remote, h + 8, 4);
        std::memcpy(&local, h + 12, 4);
        std::memcpy(&id, h + 20, 4);
        if (remote != kIpcPort) return false;
        uint32_t cmd = 0;
        if (send_size >= 28 || size >= 28) std::memcpy(&cmd, h + 24, 4);
        std::vector<uint8_t> reply(0x228, 0);
        put32(reply, 0, 0x12);  // MACH_MSG_TYPE_MOVE_SEND_ONCE
        put32(reply, 12, local);
        put32(reply, 20, id);
        if (cmd == kCmdVersion) {
            reply.resize(0x28);
            put32(reply, 4, 0x28);
            put32(reply, 0x1c, kIpcVersion);
            MLR_LOGI(kTag, "Steam: ipctool version query -> 0x%x", kIpcVersion);
        } else if (cmd == kCmdGetSteamPath) {
            put32(reply, 4, 0x228);
            put32(reply, 0x1c, static_cast<uint32_t>(getpid()));  // a live process: libsteam_api checks it with kill(pid, 0)
            const std::string path = g_lib_dir + "/steamclient.dylib";
            std::strncpy(reinterpret_cast<char*>(reply.data() + 0x20), path.c_str(), 0x200 - 1);
            MLR_LOGI(kTag, "Steam: ipctool asks for the client's path -> %s", path.c_str());
        } else {
            put32(reply, 4, 0x28);
            reply.resize(0x28);
            MLR_LOGW(kTag, "Steam: ipctool command %u not known here: an empty answer", cmd);
        }
        {
            std::lock_guard<std::mutex> lock(g_mu);
            g_replies[local] = std::move(reply);
        }
        handled = true;
        *rc = 0;
    }
    if (option & 0x2) {  // MACH_RCV_MSG
        std::vector<uint8_t> reply;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            auto it = g_replies.find(rcv_name);
            if (it == g_replies.end()) return handled;
            reply = std::move(it->second);
            g_replies.erase(it);
        }
        std::memcpy(h, reply.data(), std::min<size_t>(reply.size(), rcv_size ? rcv_size : reply.size()));
        *rc = 0;
        return true;
    }
    return handled;
}

bool register_steam_bridge(loader::SymbolResolver& resolver, loader::DyldRuntime& dyld) {
    if (!steam_bridge_enabled()) return false;
    g_lib_dir = std::getenv("MACHLATOR_STEAM_LIBDIR");
    const char* app = std::getenv("SteamAppId");
    MLR_LOGI(kTag, "Steam mode: the game's own libsteam_api.dylib is used, with Valve's Android client from %s "
             "(SteamAppId %s, Steam host at %s)", g_lib_dir.c_str(), app ? app : "<not set>",
             std::getenv("Steam3Master") ? std::getenv("Steam3Master") : "<not set>");
    auto reg = [&](const char* lib, const char* name, auto fn) {
        resolver.register_host_library_symbol(lib, name, reinterpret_cast<void*>(fn));
    };
    const char* sys = "libSystem.B.dylib";
    reg(sys, "_bootstrap_look_up", &bootstrap_look_up);
    reg(sys, "_bootstrap_port", &g_bootstrap_port);

    dyld.add_host_provided_dylib("steamclient.dylib");
    const char* sc = "steamclient.dylib";
    reg(sc, "_CreateInterface", &sc_create_interface);
    reg(sc, "_Steam_BGetCallback", &sc_get_callback);
    reg(sc, "_Steam_FreeLastCallback", &sc_free_last_callback);
    reg(sc, "_Steam_GetAPICallResult", &sc_get_api_call_result);
    reg(sc, "_Steam_ReleaseThreadLocalMemory", &sc_release_tlm);
    reg(sc, "_Steam_IsKnownInterface", &sc_is_known_interface);
    reg(sc, "_Steam_NotifyMissingInterface", &sc_notify_missing);
    reg(sc, "_Breakpad_SteamMiniDumpInit", &sc_breakpad_init);
    reg(sc, "_Breakpad_SteamSetAppID", &sc_breakpad_u32);
    reg(sc, "_Breakpad_SteamSetSteamID", &sc_breakpad_u64);
    reg(sc, "_Breakpad_SteamWriteMiniDumpSetComment", &sc_breakpad_comment);
    reg(sc, "_Breakpad_SteamWriteMiniDumpUsingExceptionInfoWithBuildId", &sc_breakpad_write);
    reg(sc, "_SteamMiniDumpInit", &sc_breakpad_init);
    reg(sc, "_SteamWriteMiniDumpSetComment", &sc_breakpad_comment);
    reg(sc, "_SteamWriteMiniDumpUsingExceptionInfoWithBuildId", &sc_breakpad_write);
    return true;
}

}  // namespace machlator::frameworks
