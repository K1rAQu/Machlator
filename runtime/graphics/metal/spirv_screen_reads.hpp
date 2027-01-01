#pragma once

// Kernels that run over the whole screen and read a picture at their thread's place, one texel a thread, though the picture is
// smaller than the screen. A game gets there when its upscaler is put in from outside: everything after the upscale runs in the
// size of the screen, and what was not upscaled, the depth, keeps the size the scene was drawn in. Outside the picture a read
// gives 0, for a depth "infinitely far" with a reversed axis: a depth of field then blurs all but the corner the depth covers.
//
// Only for the functions a game's profile names (set_screen_size_reads, metal_api.hpp). The texel read becomes the one at the
// same place of the screen: (thread + 0.5) * size of the texture / size of the screen. With both sizes equal that is the
// thread's own texel again. The size of the screen is the one the kernel itself compares its threads with: two floats in a row
// in its constants, the first at the word `screen_word`.
//
// Applied to the finished module, behind the shader cache, which keeps the module as the game wrote it. Nothing made here is
// stored, so this file is in no translator number (tools/translator_id.py RUNTIME_ONLY).

#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace machlator::gfx::metal {

struct ScreenSizeReads {
    std::vector<std::string> functions;  // how the names of the functions begin
    uint32_t screen_word = 0;            // word of the constants with the width of the screen; the height is the next one
};

// Written before the game runs, only read after that.
inline ScreenSizeReads& screen_size_reads() {
    static ScreenSizeReads r;
    return r;
}

inline bool screen_size_reads_apply(const std::string& function) {
    for (const std::string& f : screen_size_reads().functions) {
        if (!f.empty() && function.compare(0, f.size(), f) == 0) return true;
    }
    return false;
}

// How many reads were changed; 0 = the module has another form than expected and was left alone.
inline uint32_t scale_screen_size_reads(std::vector<uint32_t>& words, uint32_t screen_word) {
    enum : uint32_t {
        kCapability = 17, kTypeInt = 21, kTypeFloat = 22, kConstant = 43, kFunction = 54, kLoad = 61, kAccessChain = 65,
        kCompositeConstruct = 80, kCompositeExtract = 81, kImageFetch = 95, kImageQuerySizeLod = 103, kConvertFToU = 109,
        kConvertUToF = 112, kBitcast = 124, kFAdd = 129, kFMul = 133, kFDiv = 136, kImageQueryCapability = 50,
    };
    if (words.size() < 5 || words[0] != 0x07230203u) return 0;
    struct Def {
        uint32_t op = 0;
        size_t at = 0;
    };
    std::unordered_map<uint32_t, Def> defs;
    uint32_t uint_type = 0, float_type = 0, word_const = 0;
    bool has_query = false;
    size_t functions_at = 0, capabilities_end = 0;
    std::vector<size_t> fetches;
    size_t width_at = 0;  // the bitcast that makes the screen's width a float
    for (size_t i = 5; i < words.size();) {
        const uint32_t op = words[i] & 0xFFFFu, n = words[i] >> 16;
        if (n == 0 || i + n > words.size()) return 0;
        if (op == kCapability && n == 2) {
            capabilities_end = i + n;
            has_query = has_query || words[i + 1] == kImageQueryCapability;
        } else if (op == kTypeInt && n == 4 && words[i + 2] == 32 && words[i + 3] == 0) {
            uint_type = words[i + 1];
        } else if (op == kTypeFloat && n >= 3 && words[i + 2] == 32) {
            float_type = words[i + 1];
        } else if (op == kConstant && n == 4 && words[i + 1] == uint_type && words[i + 3] == screen_word) {
            word_const = words[i + 2];
        } else if (op == kFunction && functions_at == 0) {
            functions_at = i;
        }
        if (op == kAccessChain || op == kLoad || op == kCompositeConstruct || op == kBitcast) defs[words[i + 2]] = {op, i};
        if (op == kBitcast && n == 4 && words[i + 1] == float_type && width_at == 0) {
            const auto load = defs.find(words[i + 3]);
            if (load != defs.end() && load->second.op == kLoad) {
                const auto chain = defs.find(words[load->second.at + 3]);
                if (chain != defs.end() && chain->second.op == kAccessChain) {
                    const size_t c = chain->second.at;
                    if (word_const != 0 && words[c + (words[c] >> 16) - 1] == word_const) width_at = i;
                }
            }
        }
        if (op == kImageFetch && n == 7 && words[i + 5] == 2 /* Lod */ && width_at != 0) {
            const auto co = defs.find(words[i + 4]);  // (x, y, layer), put together for this read
            if (co != defs.end() && co->second.op == kCompositeConstruct && (words[co->second.at] >> 16) == 6) fetches.push_back(i);
        }
        i += n;
    }
    if (fetches.empty() || uint_type == 0 || float_type == 0 || functions_at == 0 || capabilities_end == 0) return 0;

    uint32_t next = words[3];
    const uint32_t height_word = next++, half = next++, height = next++;
    const uint32_t width = words[width_at + 2];
    const std::unordered_set<size_t> change(fetches.begin(), fetches.end());
    std::vector<uint32_t> out;
    out.reserve(words.size() + 32 + 80 * fetches.size());
    const auto put = [&](uint32_t op, std::initializer_list<uint32_t> operands) {
        out.push_back(static_cast<uint32_t>(operands.size() + 1) << 16 | op);
        out.insert(out.end(), operands);
    };
    out.insert(out.end(), words.begin(), words.begin() + 5);
    for (size_t i = 5; i < words.size();) {
        const uint32_t n = words[i] >> 16;
        if (i == functions_at) {
            put(kConstant, {uint_type, height_word, screen_word + 1});
            put(kConstant, {float_type, half, std::bit_cast<uint32_t>(0.5f)});
        }
        uint32_t place = 0;
        if (change.count(i) != 0) {
            const size_t co = defs[words[i + 4]].at;
            const uint32_t size = next++;
            put(kImageQuerySizeLod, {words[co + 1], size, words[i + 3], words[i + 6]});  // (width, height, layers)
            uint32_t texel[2];
            for (uint32_t axis = 0; axis < 2; ++axis) {
                const uint32_t extent = next++, extent_f = next++, thread_f = next++, middle = next++, product = next++,
                               there = next++;
                texel[axis] = next++;
                put(kCompositeExtract, {uint_type, extent, size, axis});
                put(kConvertUToF, {float_type, extent_f, extent});
                put(kConvertUToF, {float_type, thread_f, words[co + 3 + axis]});
                put(kFAdd, {float_type, middle, thread_f, half});
                put(kFMul, {float_type, product, middle, extent_f});
                put(kFDiv, {float_type, there, product, axis == 0 ? width : height});
                put(kConvertFToU, {uint_type, texel[axis], there});
            }
            place = next++;
            put(kCompositeConstruct, {words[co + 1], place, texel[0], texel[1], words[co + 5]});
        }
        const size_t here = out.size();
        out.insert(out.end(), words.begin() + static_cast<std::ptrdiff_t>(i), words.begin() + static_cast<std::ptrdiff_t>(i + n));
        if (place != 0) out[here + 4] = place;
        if (i == width_at) {  // the height, read the way the width was, right behind it
            const size_t load = defs[words[i + 3]].at, chain = defs[words[load + 3]].at;
            const uint32_t chain_id = next++, load_id = next++;
            size_t at = out.size();
            out.insert(out.end(), words.begin() + static_cast<std::ptrdiff_t>(chain),
                       words.begin() + static_cast<std::ptrdiff_t>(chain + (words[chain] >> 16)));
            out[at + 2] = chain_id;
            out.back() = height_word;
            at = out.size();
            out.insert(out.end(), words.begin() + static_cast<std::ptrdiff_t>(load),
                       words.begin() + static_cast<std::ptrdiff_t>(load + (words[load] >> 16)));
            out[at + 2] = load_id;
            out[at + 3] = chain_id;
            put(kBitcast, {float_type, height, load_id});
        }
        i += n;
        if (i == capabilities_end && !has_query) put(kCapability, {kImageQueryCapability});
    }
    out[3] = next;
    words.swap(out);
    return static_cast<uint32_t>(fetches.size());
}

}  // namespace machlator::gfx::metal
