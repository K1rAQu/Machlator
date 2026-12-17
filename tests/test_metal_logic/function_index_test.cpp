// function_index.hpp: what the runtime knows of a game's functions from earlier runs, in memory and in its file.

#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "graphics/metal/function_index.hpp"

using namespace machlator::gfx::metal;

namespace {
int g_failed = 0;
void check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    if (!ok) ++g_failed;
}

FunctionRecord record(uint64_t key) {
    FunctionRecord r;
    r.key = key;
    r.air_hash = key * 3;
    r.air_bytes = static_cast<uint32_t>(key + 100);
    r.spirv_words = static_cast<uint32_t>(key + 5);
    r.spirv_hash = key * 7;
    r.words_key = key / 2 + 1;
    r.pack_key = key & 1 ? 0 : key;
    r.facts.vertex_input_mask = static_cast<uint32_t>(key) ^ 0xff;
    r.facts.frag_no_effects = (key & 1) != 0;
    r.facts.tess_cps = 3;
    r.stage = static_cast<uint8_t>(key % 3);
    r.id_size = 20;
    for (int i = 0; i < 20; ++i) r.id[i] = static_cast<uint8_t>(key + static_cast<uint64_t>(i));
    return r;
}
bool same(const FunctionRecord& a, const FunctionRecord& b) {
    return a.key == b.key && a.air_hash == b.air_hash && a.air_bytes == b.air_bytes && a.spirv_words == b.spirv_words &&
           a.spirv_hash == b.spirv_hash && a.words_key == b.words_key && a.pack_key == b.pack_key &&
           a.facts.vertex_input_mask == b.facts.vertex_input_mask && a.facts.frag_no_effects == b.facts.frag_no_effects &&
           a.facts.tess_cps == b.facts.tess_cps && a.stage == b.stage && a.id_size == b.id_size &&
           std::memcmp(a.id, b.id, sizeof(a.id)) == 0;
}
bool has(const FunctionIndex& x, uint64_t key) {
    const FunctionRecord r = record(key);
    FunctionRecord got;
    return x.find(key, r.air_hash, r.air_bytes, got) && same(got, r);
}
off_t size_of(const std::string& path) {
    struct stat st{};
    return ::stat(path.c_str(), &st) == 0 ? st.st_size : -1;
}
void write_at(const std::string& path, const char* mode, long at, const std::string& bytes) {
    FILE* f = std::fopen(path.c_str(), mode);
    std::fseek(f, at, at < 0 ? SEEK_END : SEEK_SET);
    std::fwrite(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
}

void test(const std::string& path) {
    ::unlink(path.c_str());
    FunctionRecord got;
    {
        FunctionIndex x;
        check(!x.is_open() && !x.find(1, 3, 101, got) && x.add(record(1)) && x.size() == 0, "one that is not open knows nothing");
        check(x.open(path) && x.is_open() && x.size() == 0, "a new file is made");
        for (uint64_t k = 1; k <= 50; ++k) x.add(record(k));
        check(x.size() == 50 && has(x, 1) && has(x, 50) && !has(x, 51), "what was added is known at once");
        check(!x.find(7, 22, 107, got) && !x.find(7, 21, 108, got), "not by its key alone: hash and length have to fit");
        FunctionRecord other = record(7);
        other.spirv_hash = 1;
        check(x.add(other) && has(x, 7), "a function that is there stays as it is");
    }
    const off_t whole = size_of(path);
    {
        FunctionIndex x;
        check(x.open(path) && x.size() == 50 && has(x, 1) && has(x, 7) && has(x, 50), "the next run knows them all");
        size_t n = 0;
        uint64_t sum = 0;
        x.each([&](const FunctionRecord& r) { ++n, sum += r.key; });
        check(n == 50 && sum == 1275, "each of them once");
        check(size_of(path) == whole, "and nothing was written");
    }
    // Killed in the middle of a record.
    write_at(path, "ab", 0, std::string(77, 'x'));
    {
        FunctionIndex x;
        check(x.open(path) && x.size() == 50 && size_of(path) == whole, "a record that was cut off is dropped");
        check(x.add(record(51)) && has(x, 51), "and the next one takes its place");
    }
    {
        FunctionIndex x;
        check(x.open(path) && x.size() == 51 && has(x, 51), "where the next run finds it");
    }
    // A record that changed on the disk: it and what follows are read again the long way.
    const long entry = static_cast<long>((size_of(path) - 16) / 51);
    write_at(path, "r+b", 16 + entry * 30 + 12, "\xEE\xEE");
    {
        FunctionIndex x;
        check(x.open(path) && x.size() == 30 && has(x, 30) && !has(x, 31) && size_of(path) == 16 + entry * 30,
              "nothing is taken from a damaged record on");
    }
    write_at(path, "r+b", 8, "\x7f");  // the version
    {
        FunctionIndex x;
        check(x.open(path) && x.size() == 0 && size_of(path) == 16 && x.add(record(9)), "a file of another version is started anew");
    }
    write_at(path, "wb", 0, "short");
    {
        FunctionIndex x;
        check(x.open(path) && x.size() == 0 && x.add(record(9)) && has(x, 9), "so is a foreign one");
        check(x.open(path) && x.size() == 1, "opening it again reads it again");
    }
    check(!FunctionIndex().open("/nonexistent/dir/x.idx"), "a path that cannot be made");
    // The game's loading threads all ask and add.
    {
        ::unlink(path.c_str());
        FunctionIndex x;
        x.open(path);
        std::vector<std::thread> t;
        for (uint64_t i = 0; i < 6; ++i) {
            t.emplace_back([&x, i] {
                FunctionRecord r;
                for (uint64_t k = 0; k < 300; ++k) {
                    const uint64_t key = 1000 + (k * 7 + i * 50) % 900;
                    if (!x.find(key, key * 3, key + 100, r)) x.add(record(key));
                }
            });
        }
        for (auto& th : t) th.join();
        FunctionIndex y;
        bool all = y.open(path) && y.size() == x.size();
        x.each([&](const FunctionRecord& r) { all = all && has(y, r.key); });
        check(all && x.size() >= 300 && size_of(path) == 16 + entry * static_cast<off_t>(x.size()), "six threads at once: each function is written once");
    }
    ::unlink(path.c_str());
}
}  // namespace

int main() {
    test("/tmp/mlr_function_index_test_" + std::to_string(::getpid()) + ".idx");
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
