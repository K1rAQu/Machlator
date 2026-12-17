// runtime/profiles/civilization/app_options.hpp: a game's saved size lines set to the screen it sees. No phone needed:
//   zig c++ -std=c++20 tests/test_saved_resolution/saved_resolution_test.cpp -o work/saved_resolution_test.exe
#include <cstdio>
#include <iterator>
#include <string>

#include "../../runtime/profiles/civilization/app_options.hpp"

using machlator::profiles::civilization::align_saved_size_line;
using machlator::profiles::civilization::kFiraxisSizeKeys;

static int g_failed = 0;

static void check(const char* in, const char* want, bool want_changed, bool want_key, int w = 1280, int h = 720) {
    std::string line = in;
    bool key = false;
    const bool changed = align_saved_size_line(line, kFiraxisSizeKeys, std::size(kFiraxisSizeKeys), w, h, &key);
    if (line != want || changed != want_changed || key != want_key) {
        ++g_failed;
        std::printf("FAIL '%s' -> '%s' changed=%d key=%d (want '%s' changed=%d key=%d)\n", in, line.c_str(), changed,
                    key, want, want_changed, want_key);
    }
}

int main() {
    check("RenderWidth 1920\r\n", "RenderWidth 1280\r\n", true, true);
    check("RenderHeight 1080\n", "RenderHeight 720\n", true, true);
    check("\tWindowWidth   2560 ;comment\n", "\tWindowWidth   1280 ;comment\n", true, true);
    check("WindowHeight=1440", "WindowHeight=720", true, true);
    check("WindowHeight: 1440", "WindowHeight: 720", true, true);
    check("RenderWidth 1280\n", "RenderWidth 1280\n", false, true);        // already the screen's
    check("RenderWidth 0\n", "RenderWidth 0\n", false, true);              // 0 = the desktop's size: left alone
    check("RenderWidthScale 2\n", "RenderWidthScale 2\n", false, false);   // another key
    check(";RenderWidth 1920\n", ";RenderWidth 1920\n", false, false);     // a comment
    check("RenderWidth 1920.5\n", "RenderWidth 1920.5\n", false, false);   // not a whole number
    check("RenderWidth\n", "RenderWidth\n", false, false);
    check("FullScreen 1\n", "FullScreen 1\n", false, false);
    check("RenderHeight 1080", "RenderHeight 1080", false, true, 1920, 1080);
    check("RenderWidth 1280", "RenderWidth 2400", true, true, 2400, 1080);  // a wider aspect from the launcher
    std::printf(g_failed ? "saved resolution: %d FAILED\n" : "saved resolution: OK\n", g_failed);
    return g_failed ? 1 : 0;
}
