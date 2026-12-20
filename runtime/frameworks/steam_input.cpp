// ISteamInput for a game that runs without a Steam client (the offline Steam API of darwin_compat_shims.cpp).
//
// Some games take their pads from Steam Input and from nowhere else: No Man's Sky (2026-12-19) installs GameController
// handlers, which did fire, but only cTkInputManagerSteam::SyncControllers ever adds a pad to its input port, so with "no
// controllers" answered here every press was lost. This is the interface (SteamInput006, 48 methods) over the launcher's
// virtual pad, shown as an Xbox One pad, with the layout file the game itself ships (steam_input_layout.hpp).
//
// Nothing here is about who owns the game: the interface is handed out by the same switch as the rest of the offline API.
// Without an explicit or bundled layout a game sees no Steam controller and goes on with GameController or IOKit.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "../core/logger.hpp"
#include "frameworks_core.hpp"
#include "steam_input.hpp"
#include "steam_input_layout.hpp"

namespace machlator::frameworks {
namespace {

namespace si = steam_input;
constexpr const char* kTag = "MLR_STEAM_INPUT";

constexpr uint64_t kController = 0x1001;          // InputHandle_t of the one pad
constexpr uint64_t kAllControllers = UINT64_MAX;  // STEAM_INPUT_HANDLE_ALL_CONTROLLERS
constexpr int kTypeXboxOne = 3;                   // ESteamInputType
constexpr int kMaxOrigins = 8;                    // STEAM_INPUT_MAX_ORIGINS
constexpr int kMaxLayers = 16;                    // STEAM_INPUT_MAX_ACTIVE_LAYERS
constexpr int kNoticeConnected = 2801, kNoticeLayout = 2803, kNoticeLast = 2804;
// The layout's notice follows the connection's by this much, as Steam's does (it loads the layout when the pad is there).
// A game that activates its set on that notice does so for the pads it knows by then: No Man's Sky.
constexpr int64_t kLayoutDelayNs = 250'000'000;
constexpr int kLoggedPresses = 40;

struct Callback {
    void* object = nullptr;  // CCallbackBase*
    int id = 0;
};

std::mutex g_mtx;  // everything below
si::Layout g_layout;
si::Evaluator g_eval;

// Tiny Glade ships a Steam manifest but relies on the client to load it. Its right stick is an
// absolute_mouse action with os_mouse=1. Feed the guest mouse without drawing a second pointer.
constexpr const char* kTinyGlade = "games.pouncelight.tinyglade";
struct {
    int cursor = -1, pan = -1, menu = -1;
    int64_t last_frame = 0;
    float dx = 0, dy = 0;
    bool pressed = false;
} g_tiny;
bool g_loaded = false, g_connected = false, g_layout_told = false;
int64_t g_connected_ns = 0;
std::vector<Callback> g_callbacks;
std::vector<uint8_t> g_was_down;  // per digital action: for the log
int g_logged = 0;

int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool read_file(const std::string& path, std::string& out) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out.clear();
    char buf[16384];
    for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0 && out.size() < (8u << 20);) out.append(buf, n);
    std::fclose(f);
    return !out.empty();
}

// g_mtx held: the pad as the launcher holds it now; the first use (or a pad that is there) connects it.
void refresh_locked() {
    if (!g_loaded) return;
    bool used = false;
    const int64_t now = now_ns();
    const VirtualGamepadState st = polled_gamepad_state(now, used);
    if (!g_connected && (used || gamepad_present())) {
        g_connected = true;
        g_connected_ns = now;
        MLR_LOGI(kTag, "Steam Input: the pad is connected (%s)", used ? "the player used it" : "the launcher says there is one");
    }
    const auto on = [&](VirtualGamepadButton b) { return (st.buttons >> b & 1u) != 0; };
    si::Pad p;
    p.a = on(kVgpA);
    p.b = on(kVgpB);
    p.x = on(kVgpX);
    p.y = on(kVgpY);
    p.lb = on(kVgpLeftShoulder);
    p.rb = on(kVgpRightShoulder);
    p.start = on(kVgpMenu);
    p.back = on(kVgpOptions);
    p.ls = on(kVgpLeftThumbstickButton);
    p.rs = on(kVgpRightThumbstickButton);
    p.up = on(kVgpDpadUp);
    p.down = on(kVgpDpadDown);
    p.left = on(kVgpDpadLeft);
    p.right = on(kVgpDpadRight);
    p.lx = st.lx;
    p.ly = st.ly;
    p.rx = st.rx;
    p.ry = st.ry;
    p.lt = st.lt;
    p.rt = st.rt;
    g_eval.feed(p, now);
}
bool is_pad(uint64_t h) { return h == kController || h == kAllControllers; }
int index_of_handle(uint64_t h) { return h == 0 || h > 1'000'000 ? -1 : static_cast<int>(h) - 1; }
uint64_t handle_of_index(int i) { return static_cast<uint64_t>(i + 1); }

// --- Structures of isteaminput.h (pack 1) ---------------------------------------------------------------------------
#pragma pack(push, 1)
struct DigitalData {
    bool state, active;
};
struct AnalogData {
    int32_t mode;
    float x, y;
    bool active;
};
#pragma pack(pop)
static_assert(sizeof(DigitalData) == 2 && sizeof(AnalogData) == 13);
struct MotionData {
    float v[10];
};

// --- The methods, in the order of ISteamInput (SteamInput006) -------------------------------------------------------
bool load_manifest(const char* path, bool fallback) {
    if (!path || !*path) return false;
    std::string text;
    if (!read_file(path, text)) {
        MLR_LOGW(kTag, "Steam Input: the game's action manifest cannot be read: %s", path);
        return false;
    }
    bool os_mouse = false;
    if (app_bundle_id() == kTinyGlade) {
        si::KeyValue root;
        if (si::KeyValueParser::parse(text, root)) {
            const auto* node = &root.children.front();
            for (const char* key : {"actions", "GameControls", "StickPadGyro", "cursor_move"}) {
                node = node ? node->find(key) : nullptr;
            }
            os_mouse = node && node->text("os_mouse") == "1" && node->text("input_mode") == "absolute_mouse";
        }
    }
    std::string file = si::layout_path_from_manifest(text);
    if (file.empty()) {
        MLR_LOGW(kTag, "Steam Input: the action manifest names no layout for a pad: %s", path);
        return false;
    }
    if (file[0] != '/') {
        const std::string manifest(path);
        const size_t slash = manifest.rfind('/');
        if (slash != std::string::npos) file = manifest.substr(0, slash + 1) + file;
    }
    si::Layout l;
    if (!read_file(file, text) || !l.load(text)) {
        MLR_LOGW(kTag, "Steam Input: the layout file cannot be read: %s", file.c_str());
        return false;
    }
    size_t bindings = 0;
    for (const si::ActionSet& s : l.sets) bindings += s.bindings.size() + s.analogs.size();
    MLR_LOGI(kTag, "Steam Input: layout %s: %zu action sets and layers, %zu button and %zu analog actions, %zu bindings%s",
             file.c_str(), l.sets.size(), l.digital.size(), l.analog.size(), bindings,
             l.skipped ? " (some with an activator not known here were left out)" : "");
    note_gamepad_read_by_game();
    bool release;
    {
        std::lock_guard lock(g_mtx);
        if (fallback && g_loaded) return true;  // never replace an explicit layout
        g_layout = std::move(l);
        g_eval.set_layout(&g_layout);
        release = g_tiny.pressed;
        g_tiny = {};
        if (os_mouse) {
            g_tiny.cursor = si::Layout::index_of(g_layout.analog, "cursor_move");
            g_tiny.pan = si::Layout::index_of(g_layout.analog, "CameraPan");
            g_tiny.menu = g_layout.set_index("Menu");
        }
        g_was_down.assign(g_layout.digital.size(), 0);
        g_loaded = true;
        g_layout_told = false;
    }
    if (release) push_mouse_button(kMouseLeft, false);
    return true;
}

bool in_set_manifest(void*, const char* path) { return load_manifest(path, false); }

bool in_init(void*, bool explicit_frames) {
    MLR_LOGI(kTag, "Steam Input: Init(%s)", explicit_frames ? "the game runs the frames" : "with the callbacks");
    if (app_bundle_id() == kTinyGlade) {
        {
            std::lock_guard lock(g_mtx);
            if (g_loaded) return true;
        }
        load_manifest("assets/steam-controller/steam_input_manifest.vdf", true);
    }
    return true;
}

bool in_shutdown(void*) {
    bool release;
    {
        std::lock_guard lock(g_mtx);
        release = std::exchange(g_tiny.pressed, false);
        g_tiny.last_frame = 0;
        g_tiny.dx = g_tiny.dy = 0;
    }
    if (release) push_mouse_button(kMouseLeft, false);
    return true;
}

void in_run_frame(void*, bool) {
    float dx = 0, dy = 0;
    bool press = false, change = false;
    {
        std::lock_guard lock(g_mtx);
        if (g_tiny.cursor < 0) return;
        g_tiny.dx = g_tiny.dy = 0;
        const int64_t now = now_ns();
        const int64_t prev = std::exchange(g_tiny.last_frame, now);
        refresh_locked();
        if (!g_connected) return;
        const auto axis = g_eval.analog(g_tiny.cursor);
        if (prev && axis.bound && (axis.x || axis.y)) {
            // Pixel deltas per input frame. Cap the step after a pause and slow small stick motions.
            const float dt = std::clamp((now - prev) * 1.0e-9f, 0.0f, 0.075f);
            const float speed = get_display_config().height * (0.18f + 0.95f * std::hypot(axis.x, axis.y)) * dt;
            dx = g_tiny.dx = axis.x * speed;
            dy = g_tiny.dy = -axis.y * speed;
        }
        // Both menu triggers are mouse clicks. In GameControls the layout supplies distinct digital actions.
        if (g_tiny.menu >= 0 && g_eval.active_set() == g_tiny.menu) {
            const auto pad = current_virtual_gamepad_state();
            press = pad.lt >= si::kTriggerEdge || pad.rt >= si::kTriggerEdge;
        }
        change = press != g_tiny.pressed;
        g_tiny.pressed = press;
    }
    if (dx || dy) push_mouse_move_relative(dx, dy);
    if (change) push_mouse_button(kMouseLeft, press);
}
bool in_wait_for_data(void*, bool, uint32_t) { return true; }
bool in_new_data(void*) { return true; }
int32_t in_controllers(void*, uint64_t* out) {
    std::lock_guard lock(g_mtx);
    refresh_locked();
    if (!g_connected || !out) return 0;
    out[0] = kController;
    return 1;
}
void in_enable_device_callbacks(void*) {}
void in_enable_event_callbacks(void*, void*) {}
uint64_t in_set_handle(void*, const char* name) {
    std::lock_guard lock(g_mtx);
    return name ? handle_of_index(g_layout.set_index(name)) : 0;
}
void in_activate_set(void*, uint64_t pad, uint64_t set) {
    if (!is_pad(pad)) return;
    std::lock_guard lock(g_mtx);
    static int s_logged = 0;
    if (g_eval.activate_set(index_of_handle(set)) && ++s_logged <= 40) {
        MLR_LOGI(kTag, "Steam Input: action set '%s'", g_layout.sets[g_eval.active_set()].name.c_str());
    }
}
uint64_t in_current_set(void*, uint64_t pad) {
    std::lock_guard lock(g_mtx);
    return is_pad(pad) ? handle_of_index(g_eval.active_set()) : 0;
}
void in_activate_layer(void*, uint64_t pad, uint64_t layer) {
    std::lock_guard lock(g_mtx);
    if (is_pad(pad)) g_eval.activate_layer(index_of_handle(layer));
}
void in_deactivate_layer(void*, uint64_t pad, uint64_t layer) {
    std::lock_guard lock(g_mtx);
    if (is_pad(pad)) g_eval.deactivate_layer(index_of_handle(layer));
}
void in_deactivate_layers(void*, uint64_t pad) {
    std::lock_guard lock(g_mtx);
    if (is_pad(pad)) g_eval.deactivate_layers();
}
int32_t in_active_layers(void*, uint64_t pad, uint64_t* out) {
    std::lock_guard lock(g_mtx);
    if (!is_pad(pad) || !out) return 0;
    int n = 0;
    for (const int l : g_eval.layers()) {
        if (n < kMaxLayers) out[n++] = handle_of_index(l);
    }
    return n;
}
uint64_t in_digital_handle(void*, const char* name) {
    std::lock_guard lock(g_mtx);
    return name ? handle_of_index(si::Layout::index_of(g_layout.digital, name)) : 0;
}
DigitalData in_digital(void*, uint64_t pad, uint64_t action) {
    std::lock_guard lock(g_mtx);
    refresh_locked();
    if (!g_connected || !is_pad(pad)) return {};
    const int i = index_of_handle(action);
    const si::DigitalValue v = g_eval.digital(i);
    if (i >= 0 && i < static_cast<int>(g_was_down.size()) && g_was_down[i] != static_cast<uint8_t>(v.down)) {
        g_was_down[i] = v.down;
        if (v.down && g_logged < kLoggedPresses) {
            ++g_logged;
            MLR_LOGI(kTag, "Steam Input: the game reads '%s' down (set '%s')%s", g_layout.digital[i].c_str(),
                     g_layout.sets[g_eval.active_set()].name.c_str(), g_logged == kLoggedPresses ? "; no more of these lines" : "");
        }
    }
    return {v.down, v.bound};
}
int32_t in_digital_origins(void*, uint64_t, uint64_t set, uint64_t action, int32_t* out) {
    std::lock_guard lock(g_mtx);
    return out ? g_eval.digital_origins(index_of_handle(set), index_of_handle(action), out, kMaxOrigins) : 0;
}
const char* in_digital_name(void*, uint64_t action) {
    std::lock_guard lock(g_mtx);
    const int i = index_of_handle(action);
    return i >= 0 && i < static_cast<int>(g_layout.digital.size()) ? g_layout.digital[i].c_str() : "";
}
uint64_t in_analog_handle(void*, const char* name) {
    std::lock_guard lock(g_mtx);
    return name ? handle_of_index(si::Layout::index_of(g_layout.analog, name)) : 0;
}
AnalogData in_analog(void*, uint64_t pad, uint64_t action) {
    std::lock_guard lock(g_mtx);
    refresh_locked();
    if (!g_connected || !is_pad(pad)) return {};
    const int i = index_of_handle(action);
    si::AnalogValue v = g_eval.analog(i);
    if (v.bound && i == g_tiny.pan) v.y = -v.y;  // CameraPan uses screen coordinates, positive Y down
    if (v.bound && i == g_tiny.cursor) {
        v.mode = si::kModeAbsoluteMouse;
        v.x = g_tiny.dx;
        v.y = g_tiny.dy;
    }
    return {v.mode, v.x, v.y, v.bound};
}
int32_t in_analog_origins(void*, uint64_t, uint64_t set, uint64_t action, int32_t* out) {
    std::lock_guard lock(g_mtx);
    return out ? g_eval.analog_origins(index_of_handle(set), index_of_handle(action), out, kMaxOrigins) : 0;
}
// Steam's own button pictures: there are none here. A game that has pictures of its own for an Xbox pad uses those.
const char* in_glyph_png(void*, int32_t, int32_t, uint32_t) { return ""; }
const char* in_glyph_svg(void*, int32_t, uint32_t) { return ""; }
const char* in_glyph(void*, int32_t) { return ""; }
const char* in_origin_name(void*, int32_t origin) {
    static constexpr const char* kNames[] = {
        "A Button", "B Button", "X Button", "Y Button", "Left Bumper", "Right Bumper", "Menu Button", "View Button",
        "Left Trigger Pull", "Left Trigger Click", "Right Trigger Pull", "Right Trigger Click", "Left Stick Move",
        "Left Stick Click", "Left Stick Up", "Left Stick Down", "Left Stick Left", "Left Stick Right", "Right Stick Move",
        "Right Stick Click", "Right Stick Up", "Right Stick Down", "Right Stick Left", "Right Stick Right", "D-Pad Up",
        "D-Pad Down", "D-Pad Left", "D-Pad Right", "D-Pad Move"};
    static_assert(std::size(kNames) == si::kOriginLast - si::kOriginFirst + 1);
    return origin >= si::kOriginFirst && origin <= si::kOriginLast ? kNames[origin - si::kOriginFirst] : "";
}
const char* in_analog_name(void*, uint64_t action) {
    std::lock_guard lock(g_mtx);
    const int i = index_of_handle(action);
    return i >= 0 && i < static_cast<int>(g_layout.analog.size()) ? g_layout.analog[i].c_str() : "";
}
void in_stop_momentum(void*, uint64_t, uint64_t) {}
MotionData in_motion(void*, uint64_t) { return {}; }
void rumble(uint32_t left, uint32_t right) {
    static std::atomic<bool> s_logged{false};
    if (!s_logged.exchange(true)) {
        MLR_LOGI(kTag, "Steam Input: rumble %u / %u -> %s", left, right, haptics_sink() ? "the rumble motors" : "nothing can vibrate");
    }
    const int l = static_cast<int>(left >> 8), r = static_cast<int>(right >> 8);
    if (HapticsSink sink = haptics_sink()) sink(l, r, (l || r) ? 1500 : 0);
}
void in_vibration(void*, uint64_t pad, uint32_t left, uint32_t right) {
    if (is_pad(pad)) rumble(left & 0xFFFF, right & 0xFFFF);
}
void in_vibration_ex(void*, uint64_t pad, uint32_t left, uint32_t right, uint32_t, uint32_t) {
    if (is_pad(pad)) rumble(left & 0xFFFF, right & 0xFFFF);
}
void in_simple_haptic(void*, uint64_t, int32_t, uint32_t, int32_t, uint32_t, int32_t) {}
void in_led(void*, uint64_t, uint32_t, uint32_t, uint32_t, uint32_t) {}
void in_legacy_pulse(void*, uint64_t, int32_t, uint32_t) {}
void in_legacy_pulses(void*, uint64_t, int32_t, uint32_t, uint32_t, uint32_t, uint32_t) {}
bool in_binding_panel(void*, uint64_t) { return false; }  // Steam's overlay
int32_t in_type(void*, uint64_t pad) { return is_pad(pad) ? kTypeXboxOne : 0; }
uint64_t in_pad_of_index(void*, int32_t index) {
    std::lock_guard lock(g_mtx);
    return index == 0 && g_connected ? kController : 0;
}
int32_t in_index_of_pad(void*, uint64_t pad) { return pad == kController ? 0 : -1; }
// EXboxOrigin follows the XBoxOne block of EInputActionOrigin, in its order.
const char* in_xbox_origin_name(void* self, int32_t o) { return in_origin_name(self, o + si::kOriginFirst); }
const char* in_xbox_glyph(void*, int32_t) { return ""; }
int32_t in_origin_from_xbox(void*, uint64_t, int32_t o) {
    return o >= 0 && o + si::kOriginFirst <= si::kOriginLast ? o + si::kOriginFirst : 0;
}
int32_t in_translate_origin(void*, int32_t, int32_t origin) {
    return origin >= si::kOriginFirst && origin <= si::kOriginLast ? origin : 0;
}
bool in_binding_revision(void*, uint64_t, int32_t* major, int32_t* minor) {
    if (major) *major = 1;
    if (minor) *minor = 0;
    return true;
}
uint32_t in_remote_play(void*, uint64_t) { return 0; }
uint16_t in_session_settings(void*) { return 0; }
void in_dualsense(void*, uint64_t, const void*) {}

struct Method {
    const char* flat;  // the C function of steam_api_flat.h
    void* fn;
};
template <class F>
void* as_ptr(F f) {
    return reinterpret_cast<void*>(f);
}
const Method* methods() {
    static const Method kMethods[kSteamInputMethods] = {
        {"Init", as_ptr(&in_init)},
        {"Shutdown", as_ptr(&in_shutdown)},
        {"SetInputActionManifestFilePath", as_ptr(&in_set_manifest)},
        {"RunFrame", as_ptr(&in_run_frame)},
        {"BWaitForData", as_ptr(&in_wait_for_data)},
        {"BNewDataAvailable", as_ptr(&in_new_data)},
        {"GetConnectedControllers", as_ptr(&in_controllers)},
        {"EnableDeviceCallbacks", as_ptr(&in_enable_device_callbacks)},
        {"EnableActionEventCallbacks", as_ptr(&in_enable_event_callbacks)},
        {"GetActionSetHandle", as_ptr(&in_set_handle)},
        {"ActivateActionSet", as_ptr(&in_activate_set)},
        {"GetCurrentActionSet", as_ptr(&in_current_set)},
        {"ActivateActionSetLayer", as_ptr(&in_activate_layer)},
        {"DeactivateActionSetLayer", as_ptr(&in_deactivate_layer)},
        {"DeactivateAllActionSetLayers", as_ptr(&in_deactivate_layers)},
        {"GetActiveActionSetLayers", as_ptr(&in_active_layers)},
        {"GetDigitalActionHandle", as_ptr(&in_digital_handle)},
        {"GetDigitalActionData", as_ptr(&in_digital)},
        {"GetDigitalActionOrigins", as_ptr(&in_digital_origins)},
        {"GetStringForDigitalActionName", as_ptr(&in_digital_name)},
        {"GetAnalogActionHandle", as_ptr(&in_analog_handle)},
        {"GetAnalogActionData", as_ptr(&in_analog)},
        {"GetAnalogActionOrigins", as_ptr(&in_analog_origins)},
        {"GetGlyphPNGForActionOrigin", as_ptr(&in_glyph_png)},
        {"GetGlyphSVGForActionOrigin", as_ptr(&in_glyph_svg)},
        {"GetGlyphForActionOrigin_Legacy", as_ptr(&in_glyph)},
        {"GetStringForActionOrigin", as_ptr(&in_origin_name)},
        {"GetStringForAnalogActionName", as_ptr(&in_analog_name)},
        {"StopAnalogActionMomentum", as_ptr(&in_stop_momentum)},
        {"GetMotionData", as_ptr(&in_motion)},
        {"TriggerVibration", as_ptr(&in_vibration)},
        {"TriggerVibrationExtended", as_ptr(&in_vibration_ex)},
        {"TriggerSimpleHapticEvent", as_ptr(&in_simple_haptic)},
        {"SetLEDColor", as_ptr(&in_led)},
        {"Legacy_TriggerHapticPulse", as_ptr(&in_legacy_pulse)},
        {"Legacy_TriggerRepeatedHapticPulse", as_ptr(&in_legacy_pulses)},
        {"ShowBindingPanel", as_ptr(&in_binding_panel)},
        {"GetInputTypeForHandle", as_ptr(&in_type)},
        {"GetControllerForGamepadIndex", as_ptr(&in_pad_of_index)},
        {"GetGamepadIndexForController", as_ptr(&in_index_of_pad)},
        {"GetStringForXboxOrigin", as_ptr(&in_xbox_origin_name)},
        {"GetGlyphForXboxOrigin", as_ptr(&in_xbox_glyph)},
        {"GetActionOriginFromXboxOrigin", as_ptr(&in_origin_from_xbox)},
        {"TranslateActionOrigin", as_ptr(&in_translate_origin)},
        {"GetDeviceBindingRevision", as_ptr(&in_binding_revision)},
        {"GetRemotePlaySessionID", as_ptr(&in_remote_play)},
        {"GetSessionInputConfigurationSettings", as_ptr(&in_session_settings)},
        {"SetDualSenseTriggerEffect", as_ptr(&in_dualsense)},
    };
    return kMethods;
}

struct Interface {
    void** vtable;
    uint64_t storage[7];
};
void* g_vtable[kSteamInputMethods];
Interface g_interface;

// CCallbackBase (steam_api_common.h): the vtable (slot 0: Run(void* data)), a byte of flags, the callback's number.
constexpr size_t kFlagsAt = 8, kNumberAt = 12;
constexpr uint8_t kFlagRegistered = 0x01;
void call_back(void* object, void* data) {
    void** vt = *static_cast<void***>(object);
    if (vt && vt[0]) reinterpret_cast<void (*)(void*, void*)>(vt[0])(object, data);
}

}  // namespace

void* steam_input_interface(const char* version) {
    if (!version || std::strcmp(version, "SteamInput006") != 0) return nullptr;
    static std::once_flag s_once;
    std::call_once(s_once, [] {
        for (int i = 0; i < kSteamInputMethods; ++i) g_vtable[i] = methods()[i].fn;
        g_interface.vtable = g_vtable;
        MLR_LOGI(kTag, "Steam Input: the game asked for SteamInput006; the launcher's pad answers as an Xbox One pad");
    });
    return &g_interface;
}

SteamInputExport steam_input_export(int i) { return {methods()[i].flat, methods()[i].fn}; }

bool steam_input_register_callback(void* object, int id) {
    if (!object || id < kNoticeConnected || id > kNoticeLast) return false;
    auto* bytes = static_cast<uint8_t*>(object);
    bytes[kFlagsAt] |= kFlagRegistered;
    std::memcpy(bytes + kNumberAt, &id, 4);
    std::lock_guard lock(g_mtx);
    g_callbacks.push_back({object, id});
    return true;
}
void steam_input_unregister_callback(void* object) {
    std::lock_guard lock(g_mtx);
    const auto it = std::remove_if(g_callbacks.begin(), g_callbacks.end(), [&](const Callback& c) { return c.object == object; });
    if (it == g_callbacks.end()) return;
    g_callbacks.erase(it, g_callbacks.end());
    static_cast<uint8_t*>(object)[kFlagsAt] &= static_cast<uint8_t>(~kFlagRegistered);
}

void steam_input_run_callbacks() {
    std::vector<Callback> due;
    {
        std::lock_guard lock(g_mtx);
        static bool s_connection_told = false;
        refresh_locked();
        int id = 0;
        if (g_connected && !s_connection_told) {
            s_connection_told = true;
            id = kNoticeConnected;
        } else if (g_connected && !g_layout_told && now_ns() - g_connected_ns >= kLayoutDelayNs) {
            g_layout_told = true;
            id = kNoticeLayout;
        }
        if (id == 0) return;
        for (const Callback& c : g_callbacks) {
            if (c.id == id) due.push_back(c);
        }
        MLR_LOGI(kTag, "Steam Input: the game is told %s (%zu listeners)",
                 id == kNoticeConnected ? "that the pad is connected" : "that its layout is loaded", due.size());
    }
    for (const Callback& c : due) {
        alignas(8) uint8_t data[64] = {};
        if (c.id == kNoticeConnected) {
            std::memcpy(data, &kController, 8);  // SteamInputDeviceConnected_t
        } else {  // SteamInputConfigurationLoaded_t (pack 4): app id, the pad, the layout's author, its revision, two flags
            const uint32_t major = 1;
            std::memcpy(data + 4, &kController, 8);
            std::memcpy(data + 20, &major, 4);
            data[28] = 1;  // m_bUsesSteamInputAPI
        }
        call_back(c.object, data);
    }
}

}  // namespace machlator::frameworks
