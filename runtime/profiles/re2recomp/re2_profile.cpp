// Resident Evil 2 as a program of its own for the Mac (re2_launch.hpp): the game itself is started, not its settings window.

#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "../../core/logger.hpp"
#include "../../darwin/darwin_abi.hpp"
#include "../../game/engine_module.hpp"
#include "../../graphics/metal/metal_api.hpp"
#include "re2_launch.hpp"

namespace machlator::profiles::re2recomp {
namespace {

constexpr const char* kTag = "MLR_RE2";

void make_folders(const std::string& path) {
    for (size_t at = path.find('/', 1); ; at = path.find('/', at + 1)) {
        const std::string part = path.substr(0, at);
        if (::mkdir(part.c_str(), 0755) != 0 && errno != EEXIST && at == std::string::npos) {
            MLR_LOGW(kTag, "Folder '%s' cannot be made (errno %d)", part.c_str(), errno);
        }
        if (at == std::string::npos) return;
    }
}

bool start_program(const std::string& exe_path, game::StartProgram& out) {
    if (!is_program(exe_path)) return false;
    const char* home = std::getenv("HOME");
    const LaunchPlan plan = plan_launch(exe_path.substr(0, exe_path.rfind("/MacOS/")), home ? home : "",
                                        [](const char* k) { return std::getenv(k); });
    if (!plan.ok) {
        MLR_LOGE(kTag, "Resident Evil 2 (translated from the Windows game): the game cannot be started directly: %s. Its "
                 "settings window runs instead (it needs SwiftUI's windows, which this runtime does not have)", plan.why.c_str());
        return false;
    }
    for (const std::string& f : plan.folders) make_folders(f);
    if (::access(plan.settings.c_str(), F_OK) != 0) {
        std::ofstream file(plan.settings, std::ios::binary | std::ios::trunc);
        file << plan.settings_text;
        file.close();
        if (!file) MLR_LOGW(kTag, "'%s' cannot be written", plan.settings.c_str());
    }
    for (const auto& [key, value] : plan.env) {
        ::setenv(key.c_str(), value.c_str(), 1);  // the plan leaves out what was set already
        MLR_LOGI(kTag, "%s=%s", key.c_str(), value.c_str());
    }
    if (::chdir(plan.cwd.c_str()) != 0) MLR_LOGW(kTag, "chdir('%s') failed (errno %d)", plan.cwd.c_str(), errno);
    MLR_LOGI(kTag, "Resident Evil 2 (translated from the Windows game): the game is started directly, without its settings "
             "window. Its settings and saved games: %s. The language of the voices: RE2_VOICE_LANGUAGE (1 English, 0 Japanese, "
             "2 French, 3 Italian, 4 German, 5 Spanish, 9 Chinese) among the game's environment variables", plan.cwd.c_str());
    // The game reserves its address space and makes a page usable when it is first touched, in its handler for refused accesses.
    darwin::set_guest_takes_page_faults(true);
    // Its Direct3D 12 stands on Metal: the heaps the CPU writes to are its own pages, given to the GPU without a copy, and it
    // ends itself ("Fatal D3D error") when a query heap for timestamps cannot be made.
    out.gpu_in_game_memory = true;
    out.gpu_counters = true;
    // With MetalFX the scene is drawn small and the rest of the frame in the size of the screen, but the depth is not enlarged.
    // The first step of the depth of field takes one texel of it for each of the screen's: three quarters of the picture counted
    // as infinitely far and were blurred (the windows in which the player looks at a thing closely). Its three variants; those
    // for the half-width picture of the "interlaced" mode read otherwise and are left alone.
    gfx::metal::set_screen_size_reads({"md_63c1124314d6", "md_938403a4583c", "md_f5a1d29ec626"}, 368);
    // Its effects are kernels of up to 47 000 instructions, made as the game loads and dispatched when an effect first plays: the
    // frame stood still for 0.8 s then. The table of its shaders has the group size each was written with.
    std::vector<gfx::metal::ThreadGroupOf> groups;
    for (KernelGroup& k : kernel_groups(exe_path.substr(0, exe_path.rfind("/MacOS/")) + "/Resources/Shaders/index.txt")) {
        groups.push_back({std::move(k.function), k.x, k.y, k.z});
    }
    if (!groups.empty()) gfx::metal::set_thread_groups(groups);
    out.path = plan.program;
    out.argv = plan.argv;
    return true;
}

const game::StartProgramHookRegistration g_registration(&start_program);

}  // namespace
}  // namespace machlator::profiles::re2recomp
