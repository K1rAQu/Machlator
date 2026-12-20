// Optional integration test with Tiny Glade's installed layout. No game files are copied.
// Link with libmachlator.so as in tests/test_darwin/guest_compat.cpp. Pass the game's working directory.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

#include "frameworks/frameworks_core.hpp"
#include "frameworks/steam_input.hpp"
#include "loader/symbol_resolver.hpp"
#include "objc/objc_runtime.hpp"

using namespace machlator;
using namespace machlator::frameworks;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++failures;
}

template <class F>
F method(const char* name) {
    for (int i = 0; i < kSteamInputMethods; ++i) {
        const auto m = steam_input_export(i);
        if (!std::strcmp(name, m.name)) return reinterpret_cast<F>(m.fn);
    }
    std::abort();
}

#pragma pack(push, 1)
struct Analog {
    int32_t mode;
    float x, y;
    bool active;
};
struct Digital {
    bool state, active;
};
#pragma pack(pop)
}  // namespace

int main(int argc, char** argv) {
    if (argc != 2 || chdir(argv[1]) || access("assets/steam-controller/steam_input_manifest.vdf", R_OK)) {
        std::puts("Pass the working directory containing assets/steam-controller");
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    loader::SymbolResolver resolver;
    objc::register_objc_runtime(resolver);
    register_framework_shims(resolver);
    set_display_config({1920, 1080});
    set_gamepad_present(true);
    auto mouse_down = reinterpret_cast<bool (*)(int32_t, uint32_t)>(
        resolver.find("CoreGraphics", "_CGEventSourceButtonState"));
    auto self = steam_input_interface("SteamInput006");
    auto init = method<bool (*)(void*, bool)>("Init");
    auto shutdown = method<bool (*)(void*)>("Shutdown");
    auto frame = method<void (*)(void*, bool)>("RunFrame");
    auto connected = method<int32_t (*)(void*, uint64_t*)>("GetConnectedControllers");
    using Handle = uint64_t (*)(void*, const char*);
    auto set = method<Handle>("GetActionSetHandle");
    auto activate = method<void (*)(void*, uint64_t, uint64_t)>("ActivateActionSet");
    auto analog = method<Handle>("GetAnalogActionHandle");
    auto digital = method<Handle>("GetDigitalActionHandle");
    auto value = method<Analog (*)(void*, uint64_t, uint64_t)>("GetAnalogActionData");
    auto button = method<Digital (*)(void*, uint64_t, uint64_t)>("GetDigitalActionData");

    set_app_identity("test.other", "other");
    check(init(self, true) && !set(self, "GameControls"), "no automatic layout for unrelated bundles");
    shutdown(self);
    set_app_identity("games.pouncelight.tinyglade", "tiny-glade");
    check(init(self, true), "SteamInput006 Init");
    uint64_t pads[16]{};
    check(connected(self, pads) == 1, "detect the pad without an explicit manifest call");
    const auto pad = pads[0], play = set(self, "GameControls"), menu = set(self, "Menu");
    const auto pan = analog(self, "CameraPan"), move = analog(self, "cursor_move");
    const auto left = digital(self, "left_click"), right = digital(self, "right_click");
    check(play && menu && pan && move && left && right, "resolve both sets and the game's own actions");
    if (failures) return 1;
    activate(self, pad, play);
    auto feed = [&](const VirtualGamepadState& state) {
        set_virtual_gamepad_state(state);
        usleep(10000);
        frame(self, false);
    };
    feed({});
    VirtualGamepadState st;
    st.lx = st.ly = st.rx = st.ry = 0.65f;
    feed(st);
    auto p = value(self, pad, pan), m = value(self, pad, move);
    check(p.active && p.x > 0 && p.y < 0, "positive horizontal pan and corrected vertical pan");
    check(m.active && m.mode == 4 && m.x > 0 && m.y < 0, "right stick supplies absolute mouse deltas");
    st.lx = st.ly = st.rx = st.ry = -0.65f;
    feed(st);
    p = value(self, pad, pan);
    m = value(self, pad, move);
    check(p.active && p.x < 0 && p.y > 0 && m.x < 0 && m.y > 0, "opposite directions");
    feed({});
    m = value(self, pad, move);
    check(m.x == 0 && m.y == 0, "recenter clears motion");
    const auto mapped = [&](VirtualGamepadButton b, const char* action) {
        const auto h = digital(self, action);
        VirtualGamepadState down;
        down.buttons = 1u << b;
        feed(down);
        const auto result = button(self, pad, h);
        check(h && result.active && result.state, action);
        feed({});
    };
    mapped(kVgpA, "ui_confirm");
    mapped(kVgpB, "ui_cancel");
    mapped(kVgpX, "undo");
    mapped(kVgpY, "redo");
    mapped(kVgpLeftShoulder, "zoom_out");
    mapped(kVgpRightShoulder, "zoom_in");
    mapped(kVgpDpadUp, "ui_up");
    mapped(kVgpDpadDown, "ui_down");
    mapped(kVgpDpadLeft, "ui_left");
    mapped(kVgpDpadRight, "ui_right");
    mapped(kVgpMenu, "main_menu");
    st = {};
    st.lt = 1;
    feed(st);
    check(button(self, pad, left).state && !button(self, pad, right).state, "left trigger in GameControls");
    st.lt = 0;
    st.rt = 1;
    feed(st);
    check(button(self, pad, right).state && !button(self, pad, left).state, "right trigger in GameControls");
    check(mouse_down && !mouse_down(0, 0), "no additional mouse click in GameControls");
    activate(self, pad, menu);
    feed(st);
    check(mouse_down && mouse_down(0, 0), "menu trigger presses the primary mouse button");
    activate(self, pad, play);
    feed(st);
    check(mouse_down && !mouse_down(0, 0), "leaving the menu releases it");
    activate(self, pad, menu);
    feed(st);
    shutdown(self);
    check(mouse_down && !mouse_down(0, 0), "shutdown releases a held menu click");
    return failures != 0;
}
