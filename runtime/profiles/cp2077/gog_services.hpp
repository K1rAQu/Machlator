#pragma once

#include <string>

namespace machlator::profiles::cp2077 {

// dlsym on libGameServicesGOG.dylib gets the offline stand-in (gog_services.cpp). The Cyberpunk 2077 profile calls it
// before the game starts, unless the machlator_raw_galaxy marker asks for the game's own libGalaxy.
void install_offline_gog_services(const std::string& game_root, const std::string& bundle_dir);
// A file of the game folder that proves a DLC is installed when its goggame-<id>.info is missing (a game's profile names
// it, before the game starts).
void add_gog_dlc_file(const std::string& product_id, const std::string& file);

}  // namespace machlator::profiles::cp2077
