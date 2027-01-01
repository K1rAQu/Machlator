// Text of an Apple constant (an NSString* / CFStringRef variable) this runtime does not provide, judged by its name: nearly
// all of them read as their own name. A program never expects nil there:
//  - the name of a notification as nil asks the notification centre for EVERY notification;
//  - the key of a property as nil is no question at all, and a weakly imported one is worse: `if (@available(macOS 11, *))` is
//    true here for every version, so the program reads the variable without a look at its address (Dota 2's SDL and
//    NSURLContentTypeKey, 0.6.75: a read of address 0).
#pragma once

#include <cstring>
#include <string>

namespace machlator::loader {

// "" for a name that is not surely such a constant. Functions never match: the callers ask only about names no code calls.
inline std::string name_constant_text(const std::string& sym) {
    const auto ends = [&sym](const char* end) {
        const size_t n = std::strlen(end);
        return sym.size() > n + 4 && sym.compare(sym.size() - n, n, end) == 0;
    };
    if (!ends("Notification") && !ends("Key")) return {};
    // a file's properties have the names of Foundation in CoreFoundation, too
    if (sym.compare(0, 7, "_kCFURL") == 0 && ends("Key")) return "NSURL" + sym.substr(7);
    for (const char* prefix : {"_NS", "_GC", "_AV", "_UI", "_MT", "_CA", "_CN", "_EK", "_MP", "_WK", "_k"}) {
        const size_t n = std::strlen(prefix);
        if (sym.compare(0, n, prefix) == 0 && sym[n] >= 'A' && sym[n] <= 'Z') return sym.substr(1);
    }
    return {};
}

}  // namespace machlator::loader
