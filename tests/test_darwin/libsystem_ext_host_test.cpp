// GoogleTest tests of the system-independent parts of the Control import work, built for this PC:
//   UCKeyTranslate over the U.S. 'uchr' layout (runtime/frameworks/carbon_keylayout.cpp), dead keys included;
//   libarchive's tar.bz2 writer and the bzip2 encoder (runtime/darwin/darwin_libarchive.cpp). The archives are also
//   written to MLR_LIBARCHIVE_OUT (a folder), where run_libsystem_ext_test.py opens them with Python's bz2 / tarfile.

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

#include "darwin/darwin_libarchive.hpp"
#include "frameworks/carbon_keylayout.hpp"

using machlator::frameworks::uc_key_translate;
using machlator::frameworks::us_keyboard_uchr;

namespace {

constexpr uint16_t kDown = 0, kUp = 1;
constexpr uint32_t kShift = 1u << 9 >> 8, kOption = 1u << 11 >> 8;  // modifierKeyState: (EventModifiers >> 8) & 0xff
constexpr uint32_t kNoDeadKeys = 1;
constexpr uint16_t kVkA = 0, kVkE = 14, kVkN = 45, kVkSpace = 49, kVk1 = 18;

std::u16string translate(uint16_t key, uint32_t mods, uint32_t* state, uint32_t options = 0, uint16_t action = kDown) {
    uint16_t chars[8] = {};
    unsigned long len = 0;
    EXPECT_EQ(uc_key_translate(us_keyboard_uchr().data(), key, action, mods, 0, options, state, 8, &len, chars), 0);
    return std::u16string(chars, chars + len);
}

void write_file(const std::string& name, const std::vector<uint8_t>& bytes) {
    const char* dir = std::getenv("MLR_LIBARCHIVE_OUT");
    if (!dir || !*dir) return;
    const std::string path = std::string(dir) + "/" + name;
    if (FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fwrite(bytes.data(), 1, bytes.size(), f);
        std::fclose(f);
    }
}

}  // namespace

TEST(UCKeyTranslate, PlainShiftAndKeyUp) {
    uint32_t st = 0;
    EXPECT_EQ(translate(kVkA, 0, &st), u"a");
    EXPECT_EQ(translate(kVkA, kShift, &st), u"A");
    EXPECT_EQ(translate(kVk1, kShift, &st), u"!");
    EXPECT_EQ(translate(kVkA, 0, &st, 0, kUp), u"");  // key up makes no character
    EXPECT_EQ(st, 0u);
}

TEST(UCKeyTranslate, DeadKeyComposes) {
    uint32_t st = 0;
    EXPECT_EQ(translate(kVkE, kOption, &st), u"");  // option-e: dead acute
    EXPECT_NE(st, 0u);
    EXPECT_EQ(translate(kVkA, 0, &st), u"á");  // á
    EXPECT_EQ(st, 0u);
    EXPECT_EQ(translate(kVkN, kOption, &st), u"");  // option-n: dead tilde
    EXPECT_EQ(translate(kVkN, 0, &st), u"ñ");  // ñ
}

TEST(UCKeyTranslate, DeadKeyThenSpaceOrOtherKey) {
    uint32_t st = 0;
    translate(kVkE, kOption, &st);
    EXPECT_EQ(translate(kVkSpace, 0, &st), u"´");  // the accent alone
    EXPECT_EQ(st, 0u);
    translate(kVkE, kOption, &st);
    EXPECT_EQ(translate(kVk1, 0, &st), u"´1");  // no composition: the accent, then the key
    EXPECT_EQ(st, 0u);
}

TEST(UCKeyTranslate, NoDeadKeysOption) {
    uint32_t st = 0;
    EXPECT_EQ(translate(kVkE, kOption, &st, kNoDeadKeys), u"´");
    EXPECT_EQ(st, 0u);
}

TEST(UCKeyTranslate, NotUchrData) {
    const uint8_t junk[16] = {};
    uint32_t st = 0;
    unsigned long len = 0;
    uint16_t c[4];
    EXPECT_EQ(uc_key_translate(junk, kVkA, kDown, 0, 0, 0, &st, 4, &len, c), -50);
}

// --- libarchive / bzip2 -------------------------------------------------------------------------------------------

namespace {

std::vector<uint8_t> make_archive(const std::vector<std::pair<std::string, std::string>>& files, bool bzip2) {
    std::vector<uint8_t> buf(16 << 20);
    size_t used = 0;
    void* a = mlr_archive_write_new();
    EXPECT_EQ(mlr_archive_write_set_format_pax_restricted(a), 0);
    if (bzip2) EXPECT_EQ(mlr_archive_write_add_filter_bzip2(a), 0);
    EXPECT_EQ(mlr_archive_write_open_memory(a, buf.data(), buf.size(), &used), 0);
    void* e = mlr_archive_entry_new();
    for (const auto& [name, data] : files) {
        mlr_archive_entry_clear(e);
        mlr_archive_entry_set_pathname(e, name.c_str());
        mlr_archive_entry_set_size(e, static_cast<int64_t>(data.size()));
        mlr_archive_entry_set_filetype(e, 0100000);
        mlr_archive_entry_set_perm(e, 0644);
        EXPECT_EQ(mlr_archive_write_header(a, e), 0);
        EXPECT_EQ(mlr_archive_write_data(a, data.data(), data.size()), static_cast<long>(data.size()));
    }
    mlr_archive_entry_free(e);
    EXPECT_EQ(mlr_archive_write_close(a), 0);
    EXPECT_EQ(mlr_archive_write_free(a), 0);
    buf.resize(used);
    return buf;
}

std::string random_text(size_t n, unsigned seed) {
    std::mt19937 rng(seed);
    std::string s;
    const char* words[] = {"float4 ", "return ", "kernel ", "void ", "{ ", "} ", "\n", "texture2d<half> ", "x", "0.5 "};
    while (s.size() < n) s += words[rng() % 10];
    s.resize(n);
    return s;
}

}  // namespace

TEST(Libarchive, TarLayout) {
    const auto tar = make_archive({{"src/shader.metal", "kernel void k() {}\n"}}, false);
    ASSERT_GE(tar.size(), 10240u);
    EXPECT_EQ(tar.size() % 10240, 0u);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(tar.data())), "src/shader.metal");
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(tar.data() + 257), 5), "ustar");
    EXPECT_EQ(tar[156], '0');
    write_file("plain.tar", tar);
}

TEST(Libarchive, Bzip2Archives) {
    const std::string long_name = std::string(120, 'd') + "/" + std::string(150, 'n') + ".metal";  // needs pax "path"
    std::string zeros(2'000'000, '\0');                                                             // several blocks
    std::string random_bytes(300'000, '\0');
    std::mt19937 rng(7);
    for (char& c : random_bytes) c = static_cast<char>(rng());
    const auto bz = make_archive({{"a.metal", random_text(50'000, 1)},
                                  {"empty", ""},
                                  {long_name, "long name\n"},
                                  {"zeros.bin", zeros},
                                  {"random.bin", random_bytes},
                                  {"text.txt", random_text(1'500'000, 2)}},
                                 true);
    ASSERT_GT(bz.size(), 14u);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(bz.data()), 4), "BZh9");
    write_file("multi.tar.bz2", bz);
}

TEST(Libarchive, Bzip2EdgeCases) {
    write_file("empty.bz2", machlator::darwin::bzip2_compress(nullptr, 0));
    const uint8_t one = 'x';
    write_file("one.bz2", machlator::darwin::bzip2_compress(&one, 1));
    std::vector<uint8_t> runs;
    for (int i = 0; i < 300; ++i) runs.insert(runs.end(), static_cast<size_t>(i % 7 + 1), static_cast<uint8_t>(i));
    runs.insert(runs.end(), 1000, 'q');  // runs across the 255 limit of the first run-length stage
    write_file("runs.bz2", machlator::darwin::bzip2_compress(runs.data(), runs.size()));
    write_file("runs.raw", runs);
}

TEST(Libarchive, BufferTooSmall) {
    uint8_t small[64];
    size_t used = 0;
    void* a = mlr_archive_write_new();
    mlr_archive_write_set_format_pax_restricted(a);
    mlr_archive_write_open_memory(a, small, sizeof(small), &used);
    void* e = mlr_archive_entry_new();
    mlr_archive_entry_set_pathname(e, "x");
    mlr_archive_entry_set_size(e, 1);
    mlr_archive_entry_set_filetype(e, 0100000);
    EXPECT_EQ(mlr_archive_write_header(a, e), 0);
    EXPECT_EQ(mlr_archive_write_data(a, "y", 1), 1);
    EXPECT_EQ(mlr_archive_write_close(a), -30);  // ARCHIVE_FATAL
    ASSERT_NE(mlr_archive_error_string(a), nullptr);
    EXPECT_STREQ(mlr_archive_error_string(a), "Buffer exhausted");
    mlr_archive_entry_free(e);
    mlr_archive_write_free(a);
}
