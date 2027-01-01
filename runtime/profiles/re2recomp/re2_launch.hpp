#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace machlator::profiles::re2recomp {

// Resident Evil 2 as a program of its own for the Mac: the Windows game's code translated to ARM ahead of time
// (Frameworks/libre2_code_*.dylib), its data in Contents/Resources/Game, Direct3D 12 on Metal inside the program. Not the
// App Store's version.
//
// Contents/MacOS holds two programs. "Resident Evil 2" is the game when it gets the game's folder as its only argument;
// started without one, as an app is, it runs "Launcher" in its own place: a settings window in SwiftUI whose Play button
// starts the first program again, with the folder, a profile folder and some variables. That window cannot be shown here: up
// to 0.6.89 the app ended after four seconds with main() returning 0. So the runtime does what the button does.
//
// Plain string work, no Android or game state: tested on the PC (tests/test_loader/run_re2_launch_test.py).

struct LaunchPlan {
    bool ok = false;
    std::string why;      // when !ok: what is missing, for the log
    std::string program;  // .../Contents/MacOS/Resident Evil 2
    std::vector<std::string> argv;
    std::string cwd;      // the player's profile: settings and saved games, in Application Support
    std::vector<std::string> folders;  // to be made before the start, parents first
    std::string settings, settings_text;  // the file of the game's display settings and what it says when there is none yet
    std::vector<std::pair<std::string, std::string>> env;  // without what the player set
};

// One of the two programs of such an app.
bool is_program(const std::string& exe_path);

// `contents`: the app's Contents folder. `home`: the game's HOME. `get`: the environment, null for a variable not set.
LaunchPlan plan_launch(const std::string& contents, const std::string& home,
                       const std::function<const char*(const char*)>& get);

// The kernels in the app's table of its shaders (Resources/Shaders/index.txt: a line for each, "name stage flag flag x y z ..."),
// by the name of their function in game.metallib. Empty when there is no such file.
struct KernelGroup {
    std::string function;
    uint32_t x = 0, y = 0, z = 0;
};
std::vector<KernelGroup> kernel_groups(const std::string& index_file);

}  // namespace machlator::profiles::re2recomp
