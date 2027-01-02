// /System/Library/CoreServices/SystemVersion.plist through remap_darwin_path: the runtime serves the standard file, as
// Python's platform.mac_ver() reads it (Ren'Py's Mac detection; Doki Doki Literature Club Plus).
#include <sys/stat.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "core/logger.hpp"
#include "darwin/darwin_abi.hpp"
#include "darwin/system_version.hpp"

namespace machlator {
void log_msg(LogLevel, const char*, const char*, ...) {}
bool log_first_time(const char*) { return true; }
LogLevel min_log_level() { return LogLevel::Info; }
void flush_log() {}
}  // namespace machlator

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    namespace d = machlator::darwin;
    if (argc > 3) d::system_version_for_intel(static_cast<uint32_t>(std::stoul(argv[3], nullptr, 16)), argc > 4);
    d::set_path_mappings(argv[1], argv[2]);
    const std::string host = d::remap_darwin_path("/System/Library/CoreServices/SystemVersion.plist");
    struct stat st{};
    const bool exists = !host.empty() && ::stat(host.c_str(), &st) == 0 && S_ISREG(st.st_mode);
    std::ifstream in(host);
    std::stringstream text;
    text << in.rdbuf();
    const bool same = text.str() == d::system_version_plist();
    std::printf("%s served as a file: %s\n", exists ? "ok  " : "FAIL", host.c_str());
    std::printf("%s its text is system_version_plist()\n", same ? "ok  " : "FAIL");
    // A second call answers the same file.
    const bool again = d::remap_darwin_path("/System/Library/CoreServices/SystemVersion.plist") == host;
    std::printf("%s a second lookup gives the same file\n", again ? "ok  " : "FAIL");
    std::printf("PATH %s\n", host.c_str());
    return exists && same && again ? 0 : 1;
}
