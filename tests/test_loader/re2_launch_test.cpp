#include "profiles/re2recomp/re2_launch.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <map>

namespace re2 = machlator::profiles::re2recomp;
namespace fs = std::filesystem;

namespace {

struct App : ::testing::Test {
    fs::path root = fs::path("re2_app");
    std::string contents = (root / "X.app" / "Contents").generic_string();
    std::map<std::string, std::string> set;

    void SetUp() override {
        fs::remove_all(root);
        for (const char* f : {"MacOS/Resident Evil 2", "MacOS/Launcher", "MacOS/Other", "Frameworks/libre2_core.dylib",
                              "Resources/Game/re2.exe", "Resources/Shaders/host.metallib", "Resources/Shaders/game.metallib"}) {
            const fs::path p = fs::path(contents) / f;
            fs::create_directories(p.parent_path());
            std::ofstream(p) << "x";
        }
    }
    void TearDown() override { fs::remove_all(root); }
    re2::LaunchPlan plan(const std::string& home = "/home") {
        return re2::plan_launch(contents, home, [this](const char* k) {
            const auto it = set.find(k);
            return it == set.end() ? nullptr : it->second.c_str();
        });
    }
    static std::map<std::string, std::string> env(const re2::LaunchPlan& p) { return {p.env.begin(), p.env.end()}; }
};

TEST_F(App, BothProgramsAreKnown) {
    EXPECT_TRUE(re2::is_program(contents + "/MacOS/Resident Evil 2"));
    EXPECT_TRUE(re2::is_program(contents + "/MacOS/Launcher"));
    EXPECT_FALSE(re2::is_program(contents + "/MacOS/Other"));
    EXPECT_FALSE(re2::is_program("Launcher"));
    fs::remove(fs::path(contents) / "Frameworks/libre2_core.dylib");
    EXPECT_FALSE(re2::is_program(contents + "/MacOS/Launcher"));  // any app may have a program of that name
}

TEST_F(App, TheGameGetsItsFolder) {
    const re2::LaunchPlan p = plan();
    ASSERT_TRUE(p.ok) << p.why;
    EXPECT_EQ(p.program, contents + "/MacOS/Resident Evil 2");
    EXPECT_EQ(p.argv, (std::vector<std::string>{p.program, contents + "/Resources/Game"}));
    EXPECT_EQ(p.cwd, "/home/Library/Application Support/RE2 Native");
    EXPECT_EQ(p.folders, (std::vector<std::string>{p.cwd, p.cwd + "/re2/install"}));
    EXPECT_EQ(p.settings, p.cwd + "/re2/install/re2_config.ini");
    EXPECT_EQ(p.settings_text, "[RenderConfig]\r\nWindowMode=Borderless\r\nPCWindowMode=2\r\n");
    const auto e = env(p);
    EXPECT_EQ(e.at("XDG_DATA_HOME"), p.cwd);
    EXPECT_EQ(e.at("MD_STAGE_LIBRARY"), contents + "/Resources/Shaders");
    EXPECT_EQ(e.at("MD_HOST_LIBRARY"), contents + "/Resources/Shaders/host.metallib");
    EXPECT_EQ(e.count("HOME"), 0u);  // the runtime's own
}

TEST_F(App, ThePlayersValuesStay) {
    set["RE2_FULLSCREEN"] = "window";
    set["MD_STAGE_LIBRARY"] = "";
    const auto e = env(plan());
    EXPECT_EQ(e.count("RE2_FULLSCREEN"), 0u);
    EXPECT_EQ(e.count("MD_STAGE_LIBRARY"), 0u);
    EXPECT_EQ(e.at("RE2_METALFX"), "1");
}

TEST_F(App, WhatIsMissing) {
    EXPECT_FALSE(plan("").ok);
    fs::remove(fs::path(contents) / "Resources/Shaders/game.metallib");
    EXPECT_EQ(env(plan()).count("MD_STAGE_LIBRARY"), 0u);
    fs::remove(fs::path(contents) / "Resources/Game/re2.exe");
    const re2::LaunchPlan p = plan();
    EXPECT_FALSE(p.ok);
    EXPECT_NE(p.why.find("re2.exe"), std::string::npos);
}

TEST_F(App, TheGroupsOfItsKernels) {
    const fs::path index = fs::path(contents) / "Resources/Shaders/index.txt";
    EXPECT_TRUE(re2::kernel_groups(index.generic_string()).empty());  // no such file
    std::ofstream(index, std::ios::binary) << "md_aa 6 0 1 64 1 1 21 0 1\n"  // a kernel
                                              "md_bb 5 0 0 0 0 0 3\n"        // a pixel shader
                                              "md_cc 6 0 0 8 32 1 25\r\n"
                                              "md_dd 6 0 0 0 1 1 2\n"        // no size
                                              "md_ee 6 0 0 1024 2 1 2\n"     // more than Metal allows
                                              "md_ff 6 0\n\n";
    const auto k = re2::kernel_groups(index.generic_string());
    ASSERT_EQ(k.size(), 2u);
    EXPECT_EQ(k[0].function, "md_aa::main0");
    EXPECT_EQ(k[0].x * 10000 + k[0].y * 100 + k[0].z, 640101u);
    EXPECT_EQ(k[1].function, "md_cc::main0");
    EXPECT_EQ(k[1].x * 10000 + k[1].y * 100 + k[1].z, 83201u);
}

}  // namespace
