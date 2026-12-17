// The SPIR-V disk cache (metal_shaders.cpp): functions with the same shader keep its words once, and everything reads them
// back, also from a file that was damaged. Usage: shader_cache_test <empty folder>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/logger.hpp"
#include "graphics/metal/metal_shaders.hpp"
#include "graphics/metal/msl_to_air.hpp"
#include "graphics/metal/shader_facts.hpp"

namespace machlator {
void log_msg(LogLevel, const char*, const char*, ...) {}
}  // namespace machlator

using namespace machlator::gfx::metal;
namespace fs = std::filesystem;

namespace {
int g_failed = 0;
void check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    if (!ok) ++g_failed;
}

// Three functions with one shader, and one with another.
const char kSource[] = R"(
#include <metal_stdlib>
using namespace metal;
struct In { float4 position [[position]]; float2 uv [[user(locn0)]]; float4 tint [[user(locn1)]]; };
fragment float4 one(In in [[stage_in]]) { return in.tint * in.uv.x; }
fragment float4 two(In in [[stage_in]]) { return in.tint * in.uv.x; }
fragment float4 three(In in [[stage_in]]) { return in.tint * in.uv.x; }
fragment float4 other(In in [[stage_in]]) { return in.tint * in.uv.y + 1.0; }
)";

struct Made {
    std::vector<uint32_t> words;
    ShaderTranslateInfo info;
    bool ok = false;
};
Made make(const MetallibFunction& f) {
    Made m;
    std::string err;
    m.ok = translate_air_to_spirv(f, m.words, err, &m.info) && !m.info.fallback;
    if (!m.ok) std::printf("   %s: %s %s\n", f.name.c_str(), err.c_str(), m.info.reason.c_str());
    return m;
}
uintmax_t size_of(const std::string& p) {
    std::error_code ec;
    const auto n = fs::file_size(p, ec);
    return ec ? 0 : n;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    fs::remove_all(argv[1]);
    std::vector<msl::MslEntryPoint> entries;
    std::string err;
    if (!msl::list_msl_entry_points(kSource, {}, entries, err) || entries.size() != 4) {
        std::printf("the source does not compile: %s\n", err.c_str());
        return 1;
    }
    std::vector<MetallibFunction> f(4);
    for (int i = 0; i < 4; ++i) msl::make_msl_function(kSource, {}, entries[static_cast<size_t>(i)], f[static_cast<size_t>(i)]);

    const std::string dir = init_shader_disk_cache(argv[1], "test");
    const Made one = make(f[0]), two = make(f[1]), other = make(f[3]);
    const auto entry = [&](int i) { return shader_cache_entry(f[static_cast<size_t>(i)].stage, shader_function_key(f[static_cast<size_t>(i)])); };
    check(one.ok && two.ok && other.ok && one.words == two.words && one.words != other.words, "two functions, one shader");
    check(one.info.cache_path == entry(0) && one.info.words_key == shader_function_key(f[0]), "the first has its words itself");
    check(two.info.cache_path == entry(0) && two.info.words_key == one.info.words_key && two.info.spirv_hash == one.info.spirv_hash,
          "the second names the first one's file");
    check(size_of(entry(1)) != 0 && size_of(entry(1)) < 120 && size_of(entry(0)) > one.words.size() * 4, "and its own is small");
    check(other.info.cache_path == entry(3) && other.info.spirv_hash != one.info.spirv_hash, "another shader has a file of its own");
    check(shader_stores_of_known_words() == 1, "which is counted");

    std::vector<uint32_t> back;
    check(read_cached_spirv(two.info.cache_path, back) && back == one.words, "the words are read by cache_path");
    back.clear();
    check(!read_cached_spirv(entry(1), back) && back.empty(), "an entry without words gives none");

    uint64_t hits = 0, stores = 0, hits2 = 0, stores2 = 0;
    get_shader_disk_cache_stats(hits, stores);
    const Made again = make(f[1]);
    get_shader_disk_cache_stats(hits2, stores2);
    check(again.ok && again.words == two.words && again.info.cache_path == entry(0) && again.info.words_key == one.info.words_key &&
          again.info.spirv_hash == one.info.spirv_hash && hits2 == hits + 1 && stores2 == stores, "asked for again: from the files");

    // Another run: nothing is known until the function index tells (note_cached_words). Here it does, for another key.
    note_cached_words(f[3].stage, shader_function_key(f[3]), 12345, 99);
    const Made third = make(f[2]);
    check(third.ok && third.words == one.words && third.info.cache_path == entry(0), "a third one names the same file");

    // The file with the words is damaged: whoever comes next translates again and the words are there once more.
    {
        std::fstream io(entry(0), std::ios::in | std::ios::out | std::ios::binary);
        io.seekp(60);
        io.put('\x55');
    }
    const Made healed = make(f[2]);
    check(healed.ok && healed.words == one.words, "damaged words: translated again");
    const Made first = make(f[0]);
    back.clear();
    check(first.ok && first.words == one.words && read_cached_spirv(entry(0), back) && back == one.words, "and written again by their own function");
    check(make(f[1]).words == one.words && make(f[2]).words == one.words, "the others read them");
    fs::remove(entry(0));
    const Made alone = make(f[1]);
    check(alone.ok && alone.words == one.words && size_of(alone.info.cache_path) > one.words.size() * 4, "words that are gone: the function gets them itself");

    const ShaderFacts facts = read_shader_facts(one.words, ShaderStage::Fragment, true);
    check(facts.varyings_scanned && facts.frag_input_mask != 0 && facts.frag_no_effects && !facts.writes_layer && !facts.skinned,
          "what the shader reads and writes");
    check(!read_shader_facts(one.words, ShaderStage::Fragment, false).frag_no_effects, "a stub is never left out");
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
