#pragma once

#include <string>

namespace machlator::linux_host {

// Steam Cloud for the game's Mac home (<data>/home: saves, preferences, application support), as one file of the game's
// own Steam Cloud. Steam's Linux client cannot sync a Mac game's Auto-Cloud files when the game runs through a
// compatibility tool (it resolves Linux rules, and Windows rules only for Windows tools), so the runtime keeps the home
// in the cloud itself, through ISteamRemoteStorage: every device that runs the game this way gets the same home.
//
// cloud_pull before the game starts: the cloud's copy replaces the home when it changed elsewhere since this device last
// synced (a home that changed here too is kept as cloud-conflict-<time>.mlrcloud next to it). cloud_push when the game
// has ended (run_game returned, the game called exit(), or Steam's stop timed out; once): the home goes up when it
// changed. Both do nothing without a signed-in
// Steam client (MACHLATOR_STEAM_LIBDIR, SteamAppId) or with Steam Cloud off for the account or the game. Until the home
// was first kept in the cloud, saves of the game's Windows build that Steam holds go into it (host_cloud.cpp,
// import_windows_saves): a game played through Proton before keeps its progress.
void cloud_pull(const std::string& data_dir, const std::string& bundle_id);
void cloud_push();

}  // namespace machlator::linux_host
