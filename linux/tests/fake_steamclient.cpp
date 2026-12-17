// A stand-in steamclient.so: ISteamClient017 and ISteamRemoteStorage016 at the vtable slots host_cloud.cpp calls,
// with the cloud as one file in $FAKE_CLOUD_DIR. FAKE_MODE: no_user, read_fail, damaged.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {
std::string mode() { const char* m = std::getenv("FAKE_MODE"); return m ? m : ""; }
std::string path(const char* name) { return std::string(std::getenv("FAKE_CLOUD_DIR")) + "/" + name; }
std::vector<char> load(const char* name) {
    std::ifstream f(path(name), std::ios::binary);
    return std::vector<char>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
bool exists(const char* name) { return std::ifstream(path(name)).good(); }

bool rs_write(void*, const char* name, const void* d, int32_t n) {
    std::ofstream(path(name), std::ios::binary | std::ios::trunc).write(static_cast<const char*>(d), n);
    return true;
}
int32_t rs_read(void*, const char* name, void* out, int32_t n) {
    if (mode() == "read_fail") return 0;
    std::vector<char> d = load(name);
    if (mode() == "damaged" && d.size() > 12) std::memset(d.data() + 8, 0xff, 4);
    const int32_t c = static_cast<int32_t>(d.size()) < n ? static_cast<int32_t>(d.size()) : n;
    std::memcpy(out, d.data(), c);
    return c;
}
bool rs_exists(void*, const char* name) { return exists(name); }
int32_t rs_size(void*, const char* name) { return static_cast<int32_t>(load(name).size()); }
bool rs_quota(void*, uint64_t* total, uint64_t* avail) { *total = 100 << 20; *avail = 90 << 20; return true; }
bool rs_true(void*) { return true; }

void* rs_vt[32] = {};
struct { void** vt; } rs{rs_vt};

int32_t c_pipe(void*) { return 1; }
bool c_release_pipe(void*, int32_t) { return true; }
int32_t c_user(void*, int32_t) { return mode() == "no_user" ? 0 : 1; }
void c_release_user(void*, int32_t, int32_t) {}
void* c_rs(void*, int32_t, int32_t, const char*) { return &rs; }
void* c_vt[32] = {};
struct { void** vt; } client{c_vt};
}  // namespace

extern "C" void* CreateInterface(const char*, int* rc) {
    rs_vt[0] = (void*)rs_write; rs_vt[1] = (void*)rs_read; rs_vt[13] = (void*)rs_exists; rs_vt[15] = (void*)rs_size;
    rs_vt[20] = (void*)rs_quota; rs_vt[21] = (void*)rs_true; rs_vt[22] = (void*)rs_true;
    c_vt[0] = (void*)c_pipe; c_vt[1] = (void*)c_release_pipe; c_vt[2] = (void*)c_user; c_vt[4] = (void*)c_release_user;
    c_vt[17] = (void*)c_rs;
    if (rc) *rc = 0;
    return &client;
}
