// Sid Meier's Civilization (Firaxis engine, Aspyr's Mac ports). Civilization VI ran on the core alone up to 0.4.12 and
// still gets the same: the core's whole set (whole_core_set), its own bundle id. What the profile adds is done before
// the game starts and only with the game's own settings file:
//
// AppOptions.txt (<HOME>/Library/Application Support/<game>/Firaxis Games/<game>/) keeps the render and window size the
// game last ran at. The screen it sees here has one mode, the launcher's resolution, so a size saved at another one is
// set to that before the game reads the file (app_options.hpp has the why). The file is the game's save data in the
// runtime's own folder for the game; the one before the first change is kept as AppOptions.txt.mlr_bak. Logged at every
// start, changed or not.
//
// For one profile for all the Civilization games: the file is looked for under every Firaxis Games folder, so a game
// whose bundle id is added to kBundles gets it as it is. Only Civilization VI is in the list: the others have not been
// run here, and whether they keep the same file with the same keys is not known (the log says what it found).

#include <dirent.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../../core/logger.hpp"
#include "../../frameworks/frameworks_core.hpp"
#include "../../game/game_profile.hpp"
#include "../../game/game_runner.hpp"
#include "app_options.hpp"

namespace machlator::profiles::civilization {
namespace {

constexpr const char* kTag = "MLR_CIV";

// The bundle ids this profile is for. The first is the one bundle_id() names.
constexpr const char* kBundles[] = {
    "com.aspyr.civ6.steam",  // Sid Meier's Civilization VI (Aspyr, Steam), 1.4.6
};

std::vector<std::string> subdirs(const std::string& dir) {
    std::vector<std::string> out;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) {
            if (e->d_name[0] != '.') out.emplace_back(e->d_name);
        }
        closedir(d);
    }
    return out;
}

std::string without_line_end(std::string l) {
    while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
    return l;
}

void align_app_options(const std::string& path, const std::string& title, int width, int height) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return;
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    std::string out, seen, changed;
    out.reserve(text.size() + 16);
    bool any_key = false;
    for (size_t pos = 0; pos < text.size();) {
        const size_t nl = text.find('\n', pos);
        const size_t end = nl == std::string::npos ? text.size() : nl + 1;
        std::string line = text.substr(pos, end - pos);
        pos = end;
        const std::string before = line;
        bool key = false;
        const bool did = align_saved_size_line(line, kFiraxisSizeKeys, std::size(kFiraxisSizeKeys), width, height, &key);
        if (key) {
            any_key = true;
            seen += (seen.empty() ? "" : " | ") + without_line_end(before);
        }
        if (did) changed += (changed.empty() ? "" : " | ") + without_line_end(line);
        out += line;
    }
    if (changed.empty()) {
        MLR_LOGI(kTag, "AppOptions (%s): %s; the screen is %dx%d, nothing to change", title.c_str(),
                 any_key ? seen.c_str() : "no RenderWidth / RenderHeight / WindowWidth / WindowHeight line", width, height);
        return;
    }
    const std::string bak = path + ".mlr_bak";
    if (::access(bak.c_str(), F_OK) != 0) {
        std::ofstream b(bak, std::ios::binary | std::ios::trunc);
        b << text;
    }
    const std::string tmp = path + ".mlr_tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    bool ok = f && std::fwrite(out.data(), 1, out.size(), f) == out.size();
    if (f && std::fclose(f) != 0) ok = false;
    if (ok && std::rename(tmp.c_str(), path.c_str()) == 0) {
        MLR_LOGI(kTag, "AppOptions (%s): saved %s -> %s (the screen the game sees is %dx%d; the launcher's resolution is "
                 "the one choice)", title.c_str(), seen.c_str(), changed.c_str(), width, height);
    } else {
        MLR_LOGW(kTag, "AppOptions (%s): could not be written (%s); the game keeps %s", title.c_str(), std::strerror(errno),
                 seen.c_str());
        ::unlink(tmp.c_str());
    }
}

class CivilizationProfile final : public game::GameProfile {
public:
    const char* id() const override { return "civilization"; }
    const char* bundle_id() const override { return kBundles[0]; }
    bool is_bundle(const std::string& id) const override {
        for (const char* b : kBundles) {
            if (id == b) return true;
        }
        return false;
    }
    // The game ran without a profile before this one: the core gives it the same as then.
    bool whole_core_set(const game::RunnerConfig&) const override { return true; }
    const char* display_name() const override { return "Sid Meier's Civilization"; }
    // Used only when the launcher names no bundle and no executable (it always does): Civilization VI's.
    const char* bundle_name() const override { return "Civ6.app"; }
    const char* executable_name() const override { return "Civ6_Exe_Child"; }

    void prepare(const game::RunnerConfig& cfg) override {
        // The screen the game sees, as prepare_process set it (the launcher's resolution), in pixels.
        const frameworks::DisplayConfig dc = frameworks::get_display_config();
        const float s = dc.scale_factor > 0.0f ? dc.scale_factor : 1.0f;
        const int width = static_cast<int>(dc.width * s);
        const int height = static_cast<int>(dc.height * s);
        const std::string support = cfg.data_dir + "/home/Library/Application Support";
        bool any = false;
        for (const std::string& game : subdirs(support)) {
            const std::string firaxis = support + "/" + game + "/Firaxis Games";
            for (const std::string& title : subdirs(firaxis)) {
                const std::string path = firaxis + "/" + title + "/AppOptions.txt";
                if (::access(path.c_str(), F_OK) != 0) continue;
                any = true;
                align_app_options(path, title, width, height);
            }
        }
        if (!any) MLR_LOGI(kTag, "AppOptions: none yet (the game writes it at its first start)");
    }
};

CivilizationProfile g_profile;
const game::ProfileRegistration g_registration{&g_profile};

}  // namespace
}  // namespace machlator::profiles::civilization
