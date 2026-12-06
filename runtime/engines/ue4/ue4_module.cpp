// The Unreal Engine 4 module (runtime/game/engine_module.hpp): active for a bundle that has Contents/UE4/.

#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>

#include <string>

#include "../../frameworks/frameworks_core.hpp"
#include "../../game/engine_module.hpp"
#include "../../objc/objc_runtime.hpp"
#include "ue4_shims.hpp"

namespace machlator::game {
namespace {

// <dir>/<name> as a directory, the name in any case (the bundle was made for a case-insensitive file system).
bool has_dir_any_case(const std::string& dir, const char* name) {
    DIR* d = opendir(dir.c_str());
    if (!d) return false;
    bool found = false;
    while (dirent* e = readdir(d)) {
        if (strcasecmp(e->d_name, name) != 0) continue;
        struct stat st{};
        found = ::stat((dir + "/" + e->d_name).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
        if (found) break;
    }
    closedir(d);
    return found;
}

class Ue4Module final : public EngineModule {
public:
    const char* id() const override { return "ue4"; }
    const char* display_name() const override { return "Unreal Engine 4"; }

    // Lies of P and Stray (both 4.27) keep the engine and the project under <bundle>/Contents/UE4/.
    bool matches(const std::string& app_bundle_dir) const override {
        if (app_bundle_dir.empty()) return false;
        DIR* d = opendir(app_bundle_dir.c_str());
        if (!d) return false;
        std::string contents;
        while (dirent* e = readdir(d)) {
            if (strcasecmp(e->d_name, "Contents") == 0) {
                contents = app_bundle_dir + "/" + e->d_name;
                break;
            }
        }
        closedir(d);
        return !contents.empty() && has_dir_any_case(contents, "UE4");
    }

    void register_host_symbols(loader::SymbolResolver& resolver, loader::DyldRuntime& dyld) override {
        objc::register_block_classes();
        frameworks::register_foundation_extras(resolver);
        frameworks::register_ue4_shims(resolver, dyld);
    }
};

Ue4Module g_module;
const EngineRegistration g_registration{&g_module};

}  // namespace
}  // namespace machlator::game
