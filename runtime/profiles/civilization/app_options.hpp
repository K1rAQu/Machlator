#pragma once
// The Civilization profile (civ_profile.cpp): a saved window / render size of AppOptions.txt set to the screen the game
// sees, one settings line at a time. Pure, PC-tested (tests/test_saved_resolution).
//
// Why: the screen a game sees has one mode, the launcher's render resolution. A game that saved another size keeps it:
// Civilization VI (Firaxis engine, AppOptions.txt) started at 1280x720 with 1920x1080 saved asked for 1920x1080, took
// the nearest mode 1280x720 "stretched", rendered its scene at 1920x1080 into the 1280x720 drawable, and its main-menu
// UI stood out of place (2026-12-15, log 225915). Its options list could not mend it: the one size it offers is the
// screen's, so a choice there changes nothing.
#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <string>

namespace machlator::profiles::civilization {

struct SavedSizeKey {
    const char* name;
    bool is_width;
};

// Firaxis engine (Civilization VI, AppOptions.txt): "Key Value" lines, ';' comments.
inline constexpr SavedSizeKey kFiraxisSizeKeys[] = {
    {"RenderWidth", true}, {"RenderHeight", false}, {"WindowWidth", true}, {"WindowHeight", false}};

// When `line` is "<key> <n>" (also "<key>=<n>" or "<key>: <n>", leading blanks allowed) with a key of `keys` and n a
// positive whole number other than the screen's, n becomes the screen's width or height; the rest of the line stays.
// 0 (the game's "the desktop's size") is left alone. True when the line changed; `key_seen` tells that the line held
// one of the keys at all.
inline bool align_saved_size_line(std::string& line, const SavedSizeKey* keys, size_t n_keys, int width, int height,
                                  bool* key_seen = nullptr) {
    auto blank = [&](size_t i) { return i < line.size() && (line[i] == ' ' || line[i] == '\t'); };
    size_t i = 0;
    while (blank(i)) ++i;
    for (size_t k = 0; k < n_keys; ++k) {
        const std::string name = keys[k].name;
        if (line.compare(i, name.size(), name) != 0) continue;
        size_t j = i + name.size();
        const size_t after_key = j;
        while (blank(j)) ++j;
        if (j < line.size() && (line[j] == '=' || line[j] == ':')) {
            ++j;
            while (blank(j)) ++j;
        }
        if (j == after_key) continue;  // "RenderWidthScale ...": another key
        size_t e = j;
        while (e < line.size() && std::isdigit(static_cast<unsigned char>(line[e]))) ++e;
        if (e == j || e - j > 6) return false;
        if (e < line.size() && !blank(e) && line[e] != ';' && line[e] != '\r' && line[e] != '\n') {
            return false;  // "1920.5", "1920x1080"
        }
        if (key_seen) *key_seen = true;
        const long v = std::strtol(line.c_str() + j, nullptr, 10);
        const int want = keys[k].is_width ? width : height;
        if (v <= 0 || v == want || want <= 0) return false;
        line.replace(j, e - j, std::to_string(want));
        return true;
    }
    return false;
}

}  // namespace machlator::profiles::civilization
