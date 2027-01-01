#include "re2_launch.hpp"

#include <fstream>
#include <sstream>

namespace machlator::profiles::re2recomp {
namespace {

constexpr const char* kProgram = "/MacOS/Resident Evil 2";

bool is_file(const std::string& path) { return std::ifstream(path, std::ios::binary).good(); }

std::string contents_of(const std::string& exe_path) {
    const size_t at = exe_path.rfind("/MacOS/");
    return at == std::string::npos ? std::string() : exe_path.substr(0, at);
}

}  // namespace

bool is_program(const std::string& exe_path) {
    const std::string contents = contents_of(exe_path);
    if (contents.empty()) return false;
    const std::string name = exe_path.substr(contents.size());
    return (name == kProgram || name == "/MacOS/Launcher") && is_file(contents + kProgram) &&
           is_file(contents + "/Frameworks/libre2_core.dylib");
}

LaunchPlan plan_launch(const std::string& contents, const std::string& home,
                       const std::function<const char*(const char*)>& get) {
    LaunchPlan plan;
    const std::string game = contents + "/Resources/Game", shaders = contents + "/Resources/Shaders";
    if (home.empty()) {
        plan.why = "no HOME";
        return plan;
    }
    if (!is_file(game + "/re2.exe")) {
        plan.why = "the game's data is not in the app (Contents/Resources/Game/re2.exe)";
        return plan;
    }
    plan.program = contents + kProgram;
    plan.argv = {plan.program, game};
    plan.cwd = home + "/Library/Application Support/RE2 Native";
    // <XDG_DATA_HOME>/re2/install lies over the game's own folder.
    const std::string install = plan.cwd + "/re2/install";
    plan.folders = {plan.cwd, install};
    plan.settings = install + "/re2_config.ini";
    plan.settings_text = "[RenderConfig]\r\nWindowMode=Borderless\r\nPCWindowMode=2\r\n";
    const auto set = [&](const char* name, const std::string& value) {
        if (!get(name)) plan.env.emplace_back(name, value);
    };
    set("XDG_DATA_HOME", plan.cwd);
    set("XDG_CACHE_HOME", plan.cwd);
    set("SDL_GPU_DRIVER", "metal");
    set("RE2_FULLSCREEN", "desktop");
    set("RE2_CONTINUE_AFTER_DEVICE", "1");
    set("RE2_WATCHDOG_SECS", "120");  // writes what the game's threads do after so long without a frame, ends nothing
    set("RE2_METALFX", "1");  // the game's options offer MetalFX
    set("MD_HUD", "off");
    set("MD_PACING", "off");
    // Its shaders made ahead. Without them each is translated and compiled from Metal source when the game asks for it.
    if (is_file(shaders + "/host.metallib")) set("MD_HOST_LIBRARY", shaders + "/host.metallib");
    if (is_file(shaders + "/game.metallib")) set("MD_STAGE_LIBRARY", shaders);
    plan.ok = true;
    return plan;
}

std::vector<KernelGroup> kernel_groups(const std::string& index_file) {
    std::vector<KernelGroup> out;
    std::ifstream file(index_file, std::ios::binary);
    for (std::string line; std::getline(file, line);) {
        std::istringstream words(line);
        std::string name;
        uint32_t stage = 0, flag[2] = {};
        KernelGroup k;
        if (!(words >> name >> stage >> flag[0] >> flag[1] >> k.x >> k.y >> k.z) || stage != 6) continue;  // 6: a compute shader
        if (k.x == 0 || k.y == 0 || k.z == 0 || k.x > 1024 || k.y > 1024 || k.z > 1024 || k.x * k.y * k.z > 1024) continue;
        k.function = name + "::main0";
        out.push_back(std::move(k));
    }
    return out;
}

}  // namespace machlator::profiles::re2recomp
