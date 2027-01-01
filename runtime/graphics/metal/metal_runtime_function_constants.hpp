// The function constants a function declares: what -[MTLFunction functionConstantsDictionary] lists.
//
// A program that asks for them gives a function the values it has places for, and may count on those values: Resident Evil
// Requiem's engine binds a page of zeros instead of its table of buffer lengths once a constant tells the shader that
// every access fits. Told "no constants", it made the shaders without the value, every length read 0, a loop counter
// became 0 and was counted down through 2^32: the GPU was lost.
//
// A compiled library lists them in each function's public metadata ("CNST"), a source declares them. Nothing here needs
// Vulkan or Objective-C: tests/test_metal_logic/function_constants_test.cpp.
#pragma once

#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace machlator::gfx::metal::fnconst {

struct Constant {
    std::string name;
    uint32_t index = 0;
    uint32_t type = 0;      // MTLDataType
    bool required = false;  // the function reads it without asking whether it is defined
};
using List = std::vector<Constant>;

namespace detail {
template <typename T>
inline bool get(const uint8_t* data, uint64_t size, uint64_t at, T& v) {
    if (at > size || size - at < sizeof(T)) return false;
    std::memcpy(&v, data + at, sizeof(T));
    return true;
}

// `f(tag, bytes, length)` for each field from `at` to its "ENDT" or to `end`.
template <typename F>
void each_field(const uint8_t* data, uint64_t at, uint64_t end, F&& f) {
    while (end - at >= 6 && std::memcmp(data + at, "ENDT", 4) != 0) {
        uint16_t len = 0;
        std::memcpy(&len, data + at + 4, 2);
        if (end - at - 6 < len) return;
        f(reinterpret_cast<const char*>(data + at), data + at + 6, len);
        at += 6u + len;
    }
}
}  // namespace detail

// The constants of a library's functions, one list for each in the order parse_metallib gives them; empty when no
// function has any.
inline std::vector<List> of_library(const uint8_t* data, uint64_t size) {
    using namespace detail;
    std::vector<List> out;
    uint64_t fns = 0, fns_size = 0, meta = 0, meta_size = 0;
    uint32_t count = 0;
    if (!data || size < 88 || std::memcmp(data, "MTLB", 4) != 0 || !get(data, size, 24, fns) || !get(data, size, 32, fns_size) ||
        !get(data, size, 40, meta) || !get(data, size, 48, meta_size) || !get(data, size, fns, count) || meta > size) {
        return out;
    }
    meta_size = meta_size < size - meta ? meta_size : size - meta;
    // As parse_metallib walks it: the count is not part of the section's size.
    const uint64_t end = fns_size + 4 < size - fns ? fns + fns_size + 4 : size;
    bool any = false;
    uint64_t at = fns + 4;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t entry = 0;
        if (!get(data, end, at, entry) || entry < 4 || end - at < entry) break;
        uint64_t own = UINT64_MAX;  // where its public metadata begins
        each_field(data, at + 4, at + entry, [&](const char* tag, const uint8_t* p, uint32_t len) {
            if (std::memcmp(tag, "OFFT", 4) == 0 && len >= 8) std::memcpy(&own, p, 8);
        });
        at += entry;
        List& list = out.emplace_back();
        uint32_t own_size = 0;
        if (!get(data + meta, meta_size, own, own_size) || meta_size - own - 4 < own_size) continue;
        each_field(data, meta + own + 4, meta + own + 4 + own_size, [&](const char* tag, const uint8_t* p, uint32_t len) {
            if (std::memcmp(tag, "CNST", 4) != 0 || len < 2) return;
            uint16_t n = 0;
            std::memcpy(&n, p, 2);
            uint32_t q = 2;
            for (uint16_t k = 0; k < n; ++k) {
                const void* nul = std::memchr(p + q, 0, len - q);
                if (!nul) return;
                const auto name_end = static_cast<uint32_t>(static_cast<const uint8_t*>(nul) - p);
                if (len - name_end < 5) return;  // the 0, the type, the index and whether it is required
                uint16_t index = 0;
                std::memcpy(&index, p + name_end + 2, 2);
                list.push_back({std::string(reinterpret_cast<const char*>(p + q), name_end - q), index, p[name_end + 1],
                                p[name_end + 4] != 0});
                any = true;
                q = name_end + 5;
            }
        });
    }
    if (!any) out.clear();
    return out;
}

// MTLDataType of a type a function constant can have; 0 = not one.
inline uint32_t data_type(std::string_view t) {
    struct Kind { std::string_view name; uint32_t first; };
    static constexpr Kind kKinds[] = {{"float", 3}, {"half", 16}, {"int", 29},   {"uint", 33},  {"short", 37}, {"ushort", 41},
                                      {"char", 45}, {"uchar", 49}, {"bool", 53}, {"long", 81}, {"ulong", 85}};
    uint32_t n = 1;
    if (!t.empty() && t.back() >= '2' && t.back() <= '4') {
        n = static_cast<uint32_t>(t.back() - '0');
        t.remove_suffix(1);
    }
    for (const Kind& k : kKinds) {
        if (k.name == t) return k.first + n - 1;
    }
    return 0;
}

// The constants a source declares: `constant T name [[function_constant(n)]]`. A declaration whose index is not a plain
// number (a macro) is left out; `[[function_constant(name)]]` on a parameter is a use, not a declaration.
inline List of_source(std::string_view src) {
    std::vector<std::string_view> words;
    for (size_t i = 0; i < src.size();) {
        const char c = src[i];
        const auto word = [](char x) { return std::isalnum(static_cast<unsigned char>(x)) || x == '_'; };
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '/') {
            while (i < src.size() && src[i] != '\n') ++i;
        } else if (c == '/' && i + 1 < src.size() && src[i + 1] == '*') {
            const size_t e = src.find("*/", i + 2);
            i = e == std::string_view::npos ? src.size() : e + 2;
        } else if (word(c)) {
            const size_t from = i;
            while (i < src.size() && word(src[i])) ++i;
            words.push_back(src.substr(from, i - from));
        } else {
            if (!std::isspace(static_cast<unsigned char>(c))) words.push_back(src.substr(i, 1));
            ++i;
        }
    }
    List out;
    for (size_t i = 5; i + 3 < words.size(); ++i) {
        if (words[i] != "function_constant" || words[i + 1] != "(" || words[i + 3] != ")" || words[i - 1] != "[" || words[i - 2] != "[") continue;
        uint32_t index = 0;
        bool number = !words[i + 2].empty() && words[i + 2].size() < 6;
        for (const char d : words[i + 2]) {
            number = number && d >= '0' && d <= '9';
            index = index * 10 + static_cast<uint32_t>(d - '0');
        }
        const uint32_t type = data_type(words[i - 4]);
        const bool constant = words[i - 5] == "constant" || (words[i - 5] == "const" && i > 5 && words[i - 6] == "constant");
        if (!number || !type || !constant) continue;
        out.push_back({std::string(words[i - 3]), index, type, true});
    }
    for (Constant& c : out) {
        for (size_t i = 0; i + 2 < words.size() && c.required; ++i) {
            c.required = !(words[i] == "is_function_constant_defined" && words[i + 2] == c.name);
        }
    }
    return out;
}

}  // namespace machlator::gfx::metal::fnconst
