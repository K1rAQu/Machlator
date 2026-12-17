// runtime/engines/unity/unity_script_calls.hpp on real players: each argument is a UnityPlayer.dylib (read only). Prints
// where the player keeps "hidden surface removal" and fails when the search does not agree with itself. Without
// arguments only the search on made-up data runs.
#include "engines/unity/unity_script_calls.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace machlator::engines::unity;

namespace {
int g_failed = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failed;
}

template <typename T>
T get(const std::vector<uint8_t>& d, size_t at) {
    T v{};
    if (at + sizeof(T) <= d.size()) std::memcpy(&v, d.data() + at, sizeof(T));
    return v;
}
uint32_t be32(const std::vector<uint8_t>& d, size_t at) { return __builtin_bswap32(get<uint32_t>(d, at)); }

// A stored pointer of the file: the low bits of a chained fixup, or the plain address of an older image (base 0).
uint64_t stored_pointer(uint64_t raw) { return raw & 0xFFFFFFFFFull; }

bool load(const std::vector<uint8_t>& d, PlayerImage& out) {
    size_t base = 0;
    if (be32(d, 0) == 0xCAFEBABE) {
        for (uint32_t k = 0; k < be32(d, 4); ++k) {
            if (be32(d, 8 + 20 * k) == 0x0100000C) base = be32(d, 8 + 20 * k + 8);
        }
        if (base == 0) return false;
    }
    if (get<uint32_t>(d, base) != 0xFEEDFACF) return false;
    size_t at = base + 32;
    for (uint32_t c = 0; c < get<uint32_t>(d, base + 16); ++c, at += get<uint32_t>(d, at + 4)) {
        if (get<uint32_t>(d, at) != 0x19) continue;
        const std::string seg(reinterpret_cast<const char*>(d.data() + at + 8),
                              strnlen(reinterpret_cast<const char*>(d.data() + at + 8), 16));
        for (uint32_t k = 0; k < get<uint32_t>(d, at + 64); ++k) {
            const size_t s = at + 72 + 80 * k;
            const std::string sect(reinterpret_cast<const char*>(d.data() + s), strnlen(reinterpret_cast<const char*>(d.data() + s), 16));
            const uint32_t type = get<uint32_t>(d, s + 64) & 0xFF;
            if (type == 1 || type == 0x12) continue;
            const PlayerImage::Range r{get<uint64_t>(d, s + 32), d.data() + base + get<uint32_t>(d, s + 48), get<uint64_t>(d, s + 40)};
            if (seg == "__TEXT" && sect == "__text") out.text = r;
            if (seg == "__TEXT" && sect == "__cstring") out.strings = r;
            if (seg.rfind("__DATA", 0) == 0) out.data.push_back(r);
        }
    }
    out.pointer = &stored_pointer;
    return out.text.bytes && out.strings.bytes;
}

void real_player(const char* path) {
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    PlayerImage p;
    if (!load(d, p)) {
        check(false, path);
        return;
    }
    CapFlag hsr, reversed_z, fence;
    const uint64_t a = find_script_call(p, "UnityEngine.SystemInfo::HasHiddenSurfaceRemovalOnGPU");
    const uint64_t b = find_script_call(p, "UnityEngine.SystemInfo::UsesReversedZBuffer");
    const uint64_t c = find_script_call(p, "UnityEngine.SystemInfo::SupportsGPUFence");
    const bool read = a && b && c && read_cap_flag(p, a, hsr) && read_cap_flag(p, b, reversed_z) && read_cap_flag(p, c, fence);
    std::printf("%s\n  call %llx, capabilities from %llx, byte 0x%x (reversed_z 0x%x, fence 0x%x)\n", path,
                (unsigned long long)a, (unsigned long long)hsr.caps_fn, hsr.offset, reversed_z.offset, fence.offset);
    check(read && hsr.caps_fn == reversed_z.caps_fn && hsr.caps_fn == fence.caps_fn && hsr.offset != reversed_z.offset &&
              hsr.offset != fence.offset && reversed_z.offset != fence.offset,
          "three capabilities of one structure, three places");
    check(find_script_call(p, "UnityEngine.SystemInfo::NoSuchThing") == 0, "an unknown name is not found");
    CapFlag none;
    const uint64_t other = find_script_call(p, "UnityEngine.SystemInfo::GetGraphicsDeviceName");
    check(other == 0 || !read_cap_flag(p, other, none), "a call that is no yes / no capability is refused");
}

void made_up() {
    // Two tables of 200, names and functions; function k = k * 64 in the code.
    std::vector<uint8_t> strings(1, 0), data(8 * 500, 0), code(200 * 64 + 256, 0);
    std::vector<uint64_t> names;
    for (int k = 0; k < 200; ++k) {
        names.push_back(0x10000 + strings.size());
        const std::string s = "UnityEngine.Thing::Call" + std::to_string(k);
        strings.insert(strings.end(), s.begin(), s.end());
        strings.push_back(0);
    }
    auto put64 = [&](size_t i, uint64_t v) { std::memcpy(data.data() + 8 * i, &v, 8); };
    auto put32 = [&](uint64_t at, uint32_t v) { std::memcpy(code.data() + at, &v, 4); };
    for (size_t k = 0; k < 200; ++k) {
        put64(10 + k, names[k]);
        put64(210 + k, 0x100000 + 64 * k);
    }
    // call 7: bl +0x3000 -> there: bl caps; ldrb w0,[x0,#0x463]
    const uint64_t caps = 200 * 64, getter = caps + 32;
    put32(7 * 64 + 8, 0x94000000u | static_cast<uint32_t>((getter - (7 * 64 + 8)) / 4));
    put32(getter, 0x94000000u | (static_cast<uint32_t>((static_cast<int64_t>(caps) - static_cast<int64_t>(getter)) / 4) & 0x3FFFFFFu));
    put32(getter + 4, 0x39400000u | (0x463u << 10));
    put32(caps, 0x90000008u);      // adrp x8
    put32(caps + 4, 0xF9404100u);  // ldr x0,[x8,#0x80]
    put32(caps + 8, 0xD65F03C0u);  // ret
    PlayerImage p;
    p.text = {0x100000, code.data(), code.size()};
    p.strings = {0x10000, strings.data(), strings.size()};
    p.data.push_back({0x200000, data.data(), data.size()});
    const uint64_t call = find_script_call(p, "UnityEngine.Thing::Call7");
    CapFlag f;
    check(call == 0x100000 + 7 * 64, "a function found by its name");
    check(read_cap_flag(p, call, f) && f.offset == 0x463 && f.caps_fn == 0x100000 + caps, "its capability byte read");
    check(find_script_call(p, "UnityEngine.Thing::Call") == 0, "a part of a name does not count");
    CapFlag g;
    check(!read_cap_flag(p, find_script_call(p, "UnityEngine.Thing::Call8"), g), "an empty function is refused");
    put32(caps + 4, 0x94000010u);  // the structure's function calls something: not safe to call at any time
    check(!read_cap_flag(p, call, g), "a capabilities function that calls others is refused");
}
}  // namespace

int main(int argc, char** argv) {
    made_up();
    for (int i = 1; i < argc; ++i) real_player(argv[i]);
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
