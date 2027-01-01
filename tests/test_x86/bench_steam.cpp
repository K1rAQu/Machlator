// A made-up client of Steam for programs32/steam.c: what runtime/third_party/aarchx/src/mlr_m32_steam.c has to carry between a
// 32-bit program and the arm64 client. Nothing of Valve's is in it. An object is the address of a table of functions, as the
// compiler lays out a class; a place nobody filled answers 0, so a real program finds a Steam whose player owns nothing.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "loader/dyld_compat.hpp"
#include "loader/symbol_resolver.hpp"
#include "x86/guest.hpp"

namespace {
constexpr int kPlaces = 128;
struct Object {
    void** methods = places;
    void* places[kPlaces];
};
long nothing() { return 0; }

struct Made : Object {
    Made() {
        for (void*& p : places) p = reinterpret_cast<void*>(&nothing);
    }
    template <typename R, typename... A>
    Made& at(int place, R (*fn)(A...)) {
        places[place] = reinterpret_cast<void*>(fn);
        return *this;
    }
};

// --- SteamClient012 ---
Made g_client, g_user, g_friends, g_stats, g_matchmaking, g_servers, g_storage, g_controller, g_utilities, g_plain;
int create_pipe(Object*) { return 7; }
int connect_user(Object*, int pipe) { return pipe == 7 ? 5 : 0; }
void* interface(Object*, int user, int pipe, const char* version) {
    if (user != 5 || pipe != 7) return nullptr;
    const struct { const char* name; Object* object; } all[] = {
        {"SteamUser016", &g_user}, {"SteamFriends013", &g_friends}, {"STEAMUSERSTATS_INTERFACE_VERSION011", &g_stats},
        {"SteamMatchMaking005", &g_matchmaking}, {"SteamMatchMakingServers002", &g_servers},
        {"STEAMREMOTESTORAGE_INTERFACE_VERSION008", &g_storage}, {"SteamController003", &g_controller}};
    for (const auto& a : all) {
        if (!std::strcmp(a.name, version)) return a.object;
    }
    return &g_plain;
}

void* utilities(Object*, int pipe, const char*) { return pipe == 7 ? &g_utilities : nullptr; }
uint32_t app_id(Object*) { return static_cast<uint32_t>(std::atoi(std::getenv("SteamAppId") ? std::getenv("SteamAppId") : "0")); }

// --- SteamUser016 ---
bool logged_on(Object*) { return true; }
uint64_t steam_id(Object*) { return 0x0110000112345678ull; }
int initiate(Object* self, char* blob, int room, uint64_t server, uint32_t address, uint16_t port, bool secure) {
    return self == &g_user ? std::snprintf(blob, static_cast<size_t>(room), "%llx %x %u %d", static_cast<unsigned long long>(server),
                                           address, port, secure) : -1;
}

// --- SteamFriends013: the same address with another text in it, and a longer one ---
char g_name[64] = "Ann";
const char* persona(Object*) { return g_name; }
uint64_t set_persona(Object*, const char* name) {
    std::snprintf(g_name, sizeof g_name, "%s", name);
    return 0xfedcba9876543210ull;
}
const char* friend_name(Object*, uint64_t id) { return id == 0x0110000100000002ull ? "Bob" : nullptr; }

// --- STEAMUSERSTATS_INTERFACE_VERSION011 ---
bool get_float(Object*, const char* name, float* to) {
    *to = std::strcmp(name, "speed") ? -1.f : 2.5f;
    return true;
}
bool set_int(Object*, const char* name, int value) { return !std::strcmp(name, "kills") && value == -3; }
bool set_float(Object*, const char* name, float value) { return !std::strcmp(name, "speed") && value == 0.75f; }
bool average(Object*, const char* name, float count, double seconds) { return !std::strcmp(name, "rate") && count == 1.5f && seconds == 1e100; }

// --- SteamMatchMaking005: a method that answers a float ---
float distance(Object*, uint64_t lobby) { return lobby == 9 ? 12.25f : -1.f; }

// --- SteamMatchMakingServers002 ---
struct Server {
    char bytes[372];
} g_server;
struct Response {
    void* const* methods;
};
template <typename... A>
void answer(Response* to, int place, A... more) { reinterpret_cast<void (*)(Response*, A...)>(to->methods[place])(to, more...); }
int g_request;
void* request_list(Object*, uint32_t app, char** pairs, uint32_t count, Response* to) {
    if (app != 261640 || count != 2 || std::strcmp(pairs[0], "map") || std::strcmp(pairs[0] + 256, "town") ||
        std::strcmp(pairs[1], "full") || std::strcmp(pairs[1] + 256, "no")) return nullptr;
    answer(to, 0, static_cast<void*>(&g_request), 3);
    answer(to, 1, static_cast<void*>(&g_request), 4);
    answer(to, 2, static_cast<void*>(&g_request), 1);
    return &g_request;
}
Server* details(Object*, void* request, int which) {
    if (request != &g_request) return nullptr;
    g_server.bytes[0] = static_cast<char>(which);
    std::strcpy(g_server.bytes + 360, "the end");
    return &g_server;
}
int ping(Object*, uint32_t address, uint16_t port, Response* to) {
    if (address != 0x7f000001 || port != 27015) return -1;
    g_server.bytes[0] = 77;
    answer(to, 0, &g_server);
    answer(to, 1);
    return 21;
}
int players(Object*, uint32_t, uint16_t, Response* to) {
    answer(to, 0, "Carl", -12, 3.5f);
    answer(to, 1);
    answer(to, 2);
    return 22;
}
int rules(Object*, uint32_t, uint16_t, Response* to) {
    answer(to, 0, "gravity", "800");
    answer(to, 1);
    answer(to, 2);
    return 23;
}

// --- STEAMREMOTESTORAGE_INTERFACE_VERSION008 ---
struct Texts {
    const char** text;
    int32_t n;
};
bool ugc_details(Object*, uint64_t which, uint32_t* app, char** name, int32_t* size, uint64_t* owner) {
    static char s_name[] = "level.map";
    if (which != 0x1122334455667788ull) return false;
    if (app) *app = 70;
    if (name) *name = s_name;
    if (size) *size = -5;
    if (owner) *owner = 0x0110000100000003ull;
    return true;
}
char g_published[256];
uint64_t publish(Object*, const char* file, const char* preview, uint32_t app, const char* title, const char* text, int seen, const Texts* tags,
                 int kind) {
    std::snprintf(g_published, sizeof g_published, "%s %s %u %s %s %d %d:%s,%s %d", file, preview, app, title, text, seen, tags->n,
                  tags->text[0], tags->text[1], kind);
    return reinterpret_cast<uint64_t>(tags->text) ? 0x8877665544332211ull : 0;
}

// --- SteamController003: records by value, as Steam's input gives them ---
#pragma pack(push, 1)
struct Digital {
    bool state, active;
};
struct Analog {
    int mode;
    float x, y;
    bool active;
};
#pragma pack(pop)
Digital digital(Object*, uint64_t pad, uint64_t action) { return {pad == 1, action == 2}; }
Analog analog(Object*, uint64_t pad, uint64_t action) { return {static_cast<int>(action), 0.5f, -0.25f, pad == 1}; }

// --- the library's own functions ---
struct Message {
    int32_t user, number;
    uint8_t* record;
    int32_t size;
};
int g_left = 3, g_freed = 0;
bool get_callback(int pipe, Message* to) {
    static uint8_t s_record[40];
    if (pipe != 7 || !g_left) return false;
    // the second is one of Steam's browser, whose record holds addresses: a 32-bit program does not get it
    *to = {5, g_left == 2 ? 4502 : 1000 + g_left, s_record, static_cast<int32_t>(sizeof s_record)};
    std::memset(s_record, g_left, sizeof s_record);
    return true;
}
bool free_callback(int pipe) {
    ++g_freed;
    --g_left;
    return pipe == 7;
}
bool call_result(int pipe, uint64_t call, void* to, int size, int expected, bool* failed) {
    if (pipe != 7 || call != 0xfedcba9876543210ull || expected != 347) return false;
    std::memset(to, 0x5a, static_cast<size_t>(size));
    *failed = false;
    return true;
}
void release_memory(bool) {}
void* create_interface(const char* version, int* code) {
    if (code) *code = 0;
    if (!std::strncmp(version, "SteamClient", 11) && std::strcmp(version, "SteamClient999")) return &g_client;
    if (!std::strcmp(version, "NotInTheTable001")) return &g_plain;
    if (code) *code = 1;
    return nullptr;
}
}  // namespace

void register_bench_steam(machlator::loader::SymbolResolver& resolver, machlator::loader::DyldRuntime& dyld) {
    g_client.at(0, &create_pipe).at(2, &connect_user);
    for (int place : {5, 6, 8, 10, 11, 12, 13, 14, 15, 16, 17, 18, 23, 24, 25, 26}) g_client.at(place, &interface);
    g_client.at(9, &utilities);
    g_utilities.at(9, &app_id);
    g_user.at(1, &logged_on).at(2, &steam_id).at(3, &initiate);
    g_friends.at(0, &persona).at(1, &set_persona).at(7, &friend_name);
    g_stats.at(1, &get_float).at(3, &set_int).at(4, &set_float).at(5, &average);
    g_matchmaking.at(30, &distance);
    g_servers.at(0, &request_list).at(7, &details).at(13, &ping).at(14, &players).at(15, &rules);
    g_storage.at(23, &ugc_details).at(27, &publish);
    g_controller.at(9, &digital).at(12, &analog);
    dyld.add_host_provided_dylib("steamclient.dylib");
    const auto reg = [&](const char* name, auto fn) { resolver.register_host_library_symbol("steamclient.dylib", name, machlator::x86::host_fn(fn)); };
    reg("_CreateInterface", &create_interface);
    reg("_Steam_BGetCallback", +[](int pipe, void* to) -> bool { return get_callback(pipe, static_cast<Message*>(to)); });
    reg("_Steam_FreeLastCallback", &free_callback);
    reg("_Steam_GetAPICallResult", &call_result);
    reg("_Steam_ReleaseThreadLocalMemory", &release_memory);
    resolver.register_host_symbol("_bench_steam_said", machlator::x86::host_fn(+[](char* to) { std::strcpy(to, g_published); }));
}
