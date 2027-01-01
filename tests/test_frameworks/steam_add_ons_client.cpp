// A made-up Steam client for steam_add_ons_test.cpp: the two interfaces a game asks about its add-ons, with virtual
// functions in the places Valve's SDK gives them. The account owns the add-ons 10, 20 and 30; the client installed 40 and is
// downloading 50, both owned too. Nothing here is Valve's code.
#include <cstdint>
#include <cstring>

namespace {
struct Apps {
    virtual int f0() { return 100; }
    virtual int f1() { return 101; }
    virtual int f2() { return 102; }
    virtual int f3() { return 103; }
    virtual const char* f4() { return "english"; }
    virtual int f5() { return 105; }
    virtual bool subscribed(uint32_t app) { return app % 10 == 0 && app <= 50; }  // 6
    virtual bool dlc_installed(uint32_t app) { return app == 40; }                // 7
    virtual int f8() { return 108; }
    virtual int f9() { return 109; }
    virtual int dlc_count() { return 5; }  // 10
    virtual int f11() { return 111; }
    virtual int f12() { return 112; }
    virtual int f13() { return 113; }
    virtual int f14() { return 114; }
    virtual int f15() { return 115; }
    virtual int f16() { return 116; }
    virtual int f17() { return 117; }
    virtual int f18() { return 118; }
    virtual int f19() { return 119; }
    virtual int f20() { return 120; }
    virtual int f21() { return 121; }
    virtual bool progress(uint32_t app, uint64_t* done, uint64_t* total) {  // 22
        if (app != 50) return false;
        *done = 3;
        *total = 9;
        return true;
    }
    virtual int build() { return 777 + mine; }  // 23
    virtual int f24() { return 124; }
    int mine = 1;
};
Apps g_apps, g_old_apps;

struct Client {
    virtual int f0() { return 0; }
    virtual int f1() { return 1; }
    virtual int f2() { return 2; }
    virtual int f3() { return 3; }
    virtual int f4() { return 4; }
    virtual int f5() { return 5; }
    virtual int f6() { return 6; }
    virtual int f7() { return 7; }
    virtual int f8() { return 8; }
    virtual int f9() { return 9; }
    virtual int f10() { return 10; }
    virtual int f11() { return 11; }
    virtual void* generic(int32_t, int32_t, const char* version) { return give(version); }  // 12
    virtual int f13() { return 13; }
    virtual int f14() { return 14; }
    virtual void* apps(int32_t user, int32_t pipe, const char* version) { return user == 5 && pipe == 6 ? give(version) : nullptr; }  // 15
    virtual int f16() { return 16; }
    virtual int last() { return 17; }
    void* give(const char* version) {
        if (!std::strcmp(version, "STEAMAPPS_INTERFACE_VERSION008")) return &g_apps;
        if (!std::strcmp(version, "STEAMAPPS_INTERFACE_VERSION004")) return &g_old_apps;
        return nullptr;
    }
};
Client g_client;
}  // namespace

extern "C" void* CreateInterface(const char* version, int* rc) {
    const bool known = !std::strcmp(version, "SteamClient017");
    if (rc) *rc = known ? 0 : 1;
    return known ? &g_client : nullptr;
}
extern "C" bool Steam_BGetCallback(int32_t, void*) { return false; }
extern "C" bool Steam_FreeLastCallback(int32_t) { return false; }
extern "C" bool Steam_GetAPICallResult(int32_t, uint64_t, void*, int32_t, int32_t, bool*) { return false; }
