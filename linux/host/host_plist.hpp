#pragma once

#include <string>

namespace machlator::linux_host {

// What the host needs from <bundle>/Contents/Info.plist (XML or binary). Empty fields when absent or unreadable.
struct BundleInfo {
    std::string executable;  // CFBundleExecutable
    std::string identifier;  // CFBundleIdentifier
    std::string name;        // CFBundleName, else CFBundleDisplayName
};

BundleInfo read_bundle_info(const std::string& bundle_dir);

}  // namespace machlator::linux_host
