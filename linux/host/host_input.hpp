#pragma once

#include <cstdint>
#include <string>

#include "core/host_window.hpp"

namespace machlator::linux_host {

// The game's X11 window (through xcb) and its keyboard / mouse input. Under gamescope it is shown full screen as the
// focused Steam game: it carries STEAM_GAME = $SteamAppId, the property Steam's overlay sets on a native game's window.
class HostWindow {
public:
    // width / height 0: the screen's size.
    bool open(const std::string& title, uint32_t width, uint32_t height);
    ANativeWindow* native() { return &native_; }
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    float refresh_hz() const { return refresh_hz_; }
    // Reads X11 events on a thread of its own and hands them to the runtime (frameworks::push_*).
    void start_input_thread();

private:
    void input_loop();
    ANativeWindow native_{};
    uint32_t width_ = 0, height_ = 0;
    float refresh_hz_ = 60.0f;
    uint32_t delete_atom_ = 0;
    int xi_opcode_ = -1;  // XInput's major opcode once touch events are selected, else -1
    bool touch_down_ = false;
    uint32_t touch_id_ = 0;
};

// Controllers through SDL2's game controller API (opened at run time; without it there is no controller input).
void start_gamepad_thread();

}  // namespace machlator::linux_host
