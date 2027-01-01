// The constants a function declares (runtime/graphics/metal/metal_runtime_function_constants.hpp): from a compiled library's
// public metadata and from a source. With a file's name as argument it lists that library's constants.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "graphics/metal/metal_runtime_function_constants.hpp"

using namespace machlator::gfx::metal;

static void check(bool ok, const char* what) {
    if (ok) return;
    std::printf("FAILED: %s\n", what);
    std::exit(1);
}

using Bytes = std::vector<uint8_t>;
template <typename T>
static void put(Bytes& b, T v) {
    const auto* p = reinterpret_cast<const uint8_t*>(&v);
    b.insert(b.end(), p, p + sizeof(T));
}
static void field(Bytes& b, const char* tag, const Bytes& data) {
    b.insert(b.end(), tag, tag + 4);
    put(b, static_cast<uint16_t>(data.size()));
    b.insert(b.end(), data.begin(), data.end());
}
static void end(Bytes& b) { b.insert(b.end(), {'E', 'N', 'D', 'T'}); }

struct C { const char* name; uint8_t type; uint16_t index; uint8_t required; };

// A library of functions with these constants, laid out as Apple's compiler does.
static Bytes library(const std::vector<std::vector<C>>& fns) {
    Bytes list, meta;
    for (const auto& constants : fns) {
        const uint64_t at = meta.size();
        Bytes own;
        if (!constants.empty()) {
            Bytes c;
            put(c, static_cast<uint16_t>(constants.size()));
            for (const C& k : constants) {
                c.insert(c.end(), k.name, k.name + std::string(k.name).size() + 1);
                put(c, k.type);
                put(c, k.index);
                put(c, k.required);
            }
            field(own, "VATT", {0, 0});
            field(own, "CNST", c);
        }
        end(own);
        put(meta, static_cast<uint32_t>(own.size()));
        meta.insert(meta.end(), own.begin(), own.end());
        Bytes entry, offsets;
        field(entry, "NAME", {'f', 0});
        put(offsets, at);
        put(offsets, uint64_t{0});
        put(offsets, uint64_t{0});
        field(entry, "OFFT", offsets);
        end(entry);
        put(list, static_cast<uint32_t>(entry.size() + 4));
        list.insert(list.end(), entry.begin(), entry.end());
    }
    Bytes out(88, 0);
    std::memcpy(out.data(), "MTLB", 4);
    const auto set = [&](size_t at, uint64_t v) { std::memcpy(out.data() + at, &v, 8); };
    set(24, 88);
    set(32, list.size());
    put(out, static_cast<uint32_t>(fns.size()));
    out.insert(out.end(), list.begin(), list.end());
    set(40, out.size());
    set(48, meta.size());
    out.insert(out.end(), meta.begin(), meta.end());
    return out;
}

int main(int argc, char** argv) {
    if (argc > 1) {
        std::ifstream f(argv[1], std::ios::binary);
        const Bytes b((std::istreambuf_iterator<char>(f)), {});
        for (const auto& l : fnconst::of_library(b.data(), b.size())) {
            for (const auto& c : l) std::printf("%s index %u type %u%s\n", c.name.c_str(), c.index, c.type, c.required ? " required" : "");
        }
        return 0;
    }

    const Bytes lib = library({{{"fits", 33, 223, 0}}, {}, {{"wide", 53, 220, 1}, {"scale", 6, 7, 0}}});
    const auto got = fnconst::of_library(lib.data(), lib.size());
    check(got.size() == 3 && got[0].size() == 1 && got[1].empty() && got[2].size() == 2, "one list for each function, in order");
    check(got[0][0].name == "fits" && got[0][0].index == 223 && got[0][0].type == 33 && !got[0][0].required, "name, index and type");
    check(got[2][0].name == "wide" && got[2][0].required && got[2][1].name == "scale" && got[2][1].index == 7 && got[2][1].type == 6,
          "several constants of one function");
    const Bytes none = library({{}, {}});
    check(fnconst::of_library(none.data(), none.size()).empty(), "a library without constants: nothing kept");
    check(fnconst::of_library(nullptr, 0).empty(), "no library");
    // Cut off or damaged anywhere: no reading outside the file (the copies lie in blocks of just their size).
    for (size_t n = 0; n <= lib.size(); ++n) {
        const Bytes cut(lib.begin(), lib.begin() + static_cast<std::ptrdiff_t>(n));
        fnconst::of_library(cut.data(), cut.size());
    }
    for (size_t i = 4; i < lib.size(); ++i) {
        for (const uint8_t v : {uint8_t{0}, uint8_t{0x7f}, uint8_t{0xff}}) {
            Bytes bad = lib;
            bad[i] = v;
            fnconst::of_library(bad.data(), bad.size());
        }
    }

    const auto src = fnconst::of_source(R"(
        // constant bool old [[function_constant(9)]];
        constant uint mask [[function_constant(0)]];
        constant bool wide [[ function_constant( 12 ) ]];  /* constant int x [[function_constant(3)]]; */
        constant float4 tint [[function_constant(4)]];
        constant bool by_macro [[function_constant(INDEX)]];
        constant bool has_mask = is_function_constant_defined(mask);
        fragment float4 f(texture2d<float> t [[texture(0), function_constant(wide)]], buffer b [[function_constant(wide)]]) {}
    )");
    check(src.size() == 3, "declarations with a number, not the uses and not the comments");
    check(src[0].name == "mask" && src[0].index == 0 && src[0].type == 33 && !src[0].required, "asked whether it is defined: not required");
    check(src[1].name == "wide" && src[1].index == 12 && src[1].type == 53 && src[1].required, "a bool");
    check(src[2].name == "tint" && src[2].type == 6, "a vector");
    check(fnconst::of_source("").empty() && fnconst::of_source("function_constant(1)").empty(), "nothing there");
    check(fnconst::data_type("ushort3") == 43 && fnconst::data_type("float5") == 0 && fnconst::data_type("sampler") == 0, "types");
    std::printf("function constants: ok\n");
    return 0;
}
