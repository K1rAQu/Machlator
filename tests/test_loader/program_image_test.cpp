// GoogleTest tests of runtime/game/program_image.cpp: what the runner reads from a program another one starts through
// exec. Run on the PC by run_program_image_test.py.

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "game/program_image.hpp"

using namespace machlator::game;

namespace {

const std::string kApp = "/storage/emulated/0/Games/valheim_Steam/valheim_Steam.app";

std::string le32(uint32_t v) {
    return {static_cast<char>(v), static_cast<char>(v >> 8), static_cast<char>(v >> 16), static_cast<char>(v >> 24)};
}
std::string be32(uint32_t v) {
    return {static_cast<char>(v >> 24), static_cast<char>(v >> 16), static_cast<char>(v >> 8), static_cast<char>(v)};
}
constexpr uint32_t kArm64 = 0x0100000C, kX86 = 0x01000007;
std::string thin(uint32_t cpu, uint32_t type) { return le32(0xFEEDFACF) + le32(cpu) + le32(0) + le32(type) + std::string(64, '\0'); }

ProgramKind kind_of(const std::string& bytes) {
    const char* name = "program_image_test.bin";
    FILE* f = std::fopen(name, "wb");
    std::fwrite(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
    const ProgramKind k = probe_program(name);
    std::remove(name);
    return k;
}

TEST(ProgramPath, NormalizesByName) {
    // The path of the 0.3.12 log.
    EXPECT_EQ(normalize_program_path(kApp + "/Contents/MacOS/../Game/valheim.app/Contents/MacOS/Valheim", "/"),
              kApp + "/Contents/Game/valheim.app/Contents/MacOS/Valheim");
    EXPECT_EQ(normalize_program_path("./a//b/./c", "/x/y"), "/x/y/a/b/c");
    EXPECT_EQ(normalize_program_path("../c", "/x/y"), "/x/c");
    EXPECT_EQ(normalize_program_path("/../../a", "/x"), "/a");
    EXPECT_EQ(normalize_program_path("/", "/x"), "/");
    EXPECT_EQ(normalize_program_path("", "/x"), "");
}

TEST(ProgramPath, BundleOfExecutable) {
    EXPECT_EQ(bundle_of_executable(kApp + "/Contents/MacOS/load"), kApp);
    EXPECT_EQ(bundle_of_executable(kApp + "/Contents/Game/valheim.app/Contents/MacOS/Valheim"),
              kApp + "/Contents/Game/valheim.app");
    EXPECT_EQ(bundle_of_executable(kApp + "/Contents/Resources/tool"), "");
    EXPECT_EQ(bundle_of_executable(kApp + "/Contents/MacOS/sub/tool"), "");
    EXPECT_EQ(bundle_of_executable(kApp + "/Contents/MacOS/"), "");
    EXPECT_EQ(bundle_of_executable("/a/.app/Contents/MacOS/x"), "");
}

TEST(ProgramPath, Inside) {
    EXPECT_TRUE(path_inside(kApp + "/Contents/Game/valheim.app", kApp));
    EXPECT_TRUE(path_inside(kApp + "/Contents", kApp + "/"));
    EXPECT_FALSE(path_inside(kApp, kApp));
    EXPECT_FALSE(path_inside(kApp + "2/Contents", kApp));
    EXPECT_FALSE(path_inside("/a", ""));
}

TEST(Program, Kinds) {
    EXPECT_EQ(kind_of(thin(kArm64, 2)), ProgramKind::kArm64);
    EXPECT_EQ(kind_of(thin(kX86, 2)), ProgramKind::kOtherCpu);
    EXPECT_EQ(kind_of(thin(kArm64, 6)), ProgramKind::kUnknown);  // a library
    EXPECT_EQ(kind_of("#!/bin/sh\necho\n"), ProgramKind::kScript);
    EXPECT_EQ(kind_of("plain text, long enough"), ProgramKind::kUnknown);
    EXPECT_EQ(kind_of(""), ProgramKind::kUnknown);
    EXPECT_EQ(probe_program("no/such/file"), ProgramKind::kMissing);
    EXPECT_EQ(probe_program("."), ProgramKind::kNotAFile);
    // Universal: x86_64 at 0x100, arm64 at 0x200, with 32-bit and with 64-bit slice records.
    auto fat = [](bool wide, uint32_t second_cpu) {
        std::string s = be32(wide ? 0xCAFEBABF : 0xCAFEBABE) + be32(2);
        const uint32_t cpus[2] = {kX86, second_cpu};
        for (uint32_t i = 0; i < 2; ++i) {
            s += be32(cpus[i]) + be32(0);
            if (wide) s += be32(0);
            s += be32(0x100 * (i + 1));
            if (wide) s += be32(0);
            s += be32(80) + be32(12);
            if (wide) s += be32(0);
        }
        s.resize(0x100, '\0');
        s += thin(cpus[0], 2);
        s.resize(0x200, '\0');
        return s + thin(cpus[1], 2);
    };
    EXPECT_EQ(kind_of(fat(false, kArm64)), ProgramKind::kArm64);
    EXPECT_EQ(kind_of(fat(true, kArm64)), ProgramKind::kArm64);
    EXPECT_EQ(kind_of(fat(false, kX86)), ProgramKind::kOtherCpu);
    EXPECT_EQ(kind_of(be32(0xCAFEBABE) + be32(52) + std::string(64, '\0')), ProgramKind::kUnknown);  // a Java class
}

TEST(Program, PlistString) {
    const std::string p = "<dict><key>CFBundleName</key><string>V</string>\n<key>CFBundleIdentifier</key>\n\t<string>com.x.v</string>"
                          "<key>Flag</key><true/><key>Last</key><string>cut";
    EXPECT_EQ(xml_plist_string(p, "CFBundleIdentifier"), "com.x.v");
    EXPECT_EQ(xml_plist_string(p, "Flag"), "");
    EXPECT_EQ(xml_plist_string(p, "Last"), "");
    EXPECT_EQ(xml_plist_string(p, "None"), "");
    EXPECT_EQ(xml_plist_string("bplist00", "CFBundleIdentifier"), "");
}

TEST(Program, ExecArguments) {
    using V = std::vector<std::string>;
    EXPECT_EQ(exec_arguments({}, "/g", {}), (V{"/g"}));
    EXPECT_EQ(exec_arguments({"g", "-a"}, "/g", {}), (V{"g", "-a"}));
    EXPECT_EQ(exec_arguments({"g"}, "/g", {"-x", "1"}), (V{"g", "-x", "1"}));
    EXPECT_EQ(exec_arguments({"g", "-x", "1", "-b"}, "/g", {"-x", "1"}), (V{"g", "-x", "1", "-b"}));
}

}  // namespace
