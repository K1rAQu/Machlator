#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "../loader/symbol_resolver.hpp"

namespace machlator::frameworks {

struct DisplayConfig {
    uint32_t width = 1920;
    uint32_t height = 1080;
    float refresh_hz = 60.0f;
    float scale_factor = 1.0f;
};

void set_display_config(const DisplayConfig& cfg);
// The screen the game sees (NSScreen / NSWindow / CGDisplay); CAMetalLayer drawables default to this size.
DisplayConfig get_display_config();
// The phone screen's HDR capabilities (android.view.Display.HdrCapabilities): `hdr_types` bit (type - 1) per
// supported type (1 Dolby Vision, 2 HDR10, 3 HLG, 4 HDR10+), luminances in nits. Sent by the launcher before the run.
void set_display_hdr(uint32_t hdr_types, float max_nits, float max_avg_nits, float min_nits);
// What set_display_hdr stored; false when the launcher sent nothing.
bool get_display_hdr(uint32_t& hdr_types, float& max_nits, float& max_avg_nits, float& min_nits);
// NSScreen maximum(Potential)ExtendedDynamicRangeColorComponentValue (1.0 = SDR only, the default). The runner sets
// peak nits / SDR white only when HDR output is possible (gfx::metal::set_hdr_output). Before the game starts.
void set_screen_edr(float edr);
// Transfer function of a CGColorSpaceRef made by CGColorSpaceCreateWithName (CAMetalLayer colorspace): which encoding
// the game's frame holds. Unknown: not one of ours (DeviceRGB, a null colour space): presented as before.
enum class CgTransfer : uint8_t { Unknown, Srgb, ExtendedLinear, Pq, Hlg, Other };
CgTransfer cg_colorspace_transfer(const void* cs);
const char* cg_transfer_name(CgTransfer t);
void set_app_paths(const std::string& bundle_dir, const std::string& docs_dir);
// What the game is told about itself: -[NSBundle bundleIdentifier], and the executable's file name
// (-[NSBundle executablePath], NSProcessInfo, getprogname). Set by the runner before the frameworks are registered.
void set_app_identity(const std::string& bundle_id, const std::string& executable_name);
const std::string& app_executable_name();
void set_run_loop_max_ms(uint64_t max_ms);
// The player ends the game: it is asked to end as by Cmd+Q on a Mac, on its main thread (any thread may call this).
void request_app_quit();
// 0: not asked, 1: asked, 2: the game saved what it wanted and may be ended.
int app_quit_state();
// Android activity resumed (true) / paused (false) -> the game window becomes / resigns key
// (windowDidBecomeKey: / windowDidResignKey: + occlusion), delivered on the main run loop thread.
void set_app_focused(bool focused);
// The screen the game sees changes its size while the game runs (in-game "widescreen" switch; any thread). Applied
// on the main run loop, followed by NSApplicationDidChangeScreenParametersNotification and windowDidResize: /
// windowDidChangeScreen: on the key window. Whether the game then resizes its drawable is up to the game.
void request_display_resize(uint32_t width, uint32_t height);

// Virtual gamepad (Android on-screen controller -> GameController.framework emulation).
// The game sees one connected GCController with an extendedGamepad profile.
enum VirtualGamepadButton : uint32_t {
    kVgpA = 0, kVgpB, kVgpX, kVgpY,
    kVgpLeftShoulder, kVgpRightShoulder,
    kVgpLeftThumbstickButton, kVgpRightThumbstickButton,
    kVgpDpadUp, kVgpDpadDown, kVgpDpadLeft, kVgpDpadRight,
    kVgpMenu, kVgpOptions, kVgpHome,
    kVgpButtonCount
};
struct VirtualGamepadState {
    uint32_t buttons = 0;         // bit (1u << VirtualGamepadButton)
    float lx = 0.0f, ly = 0.0f;   // left stick, -1..1, +y = up (GameController convention)
    float rx = 0.0f, ry = 0.0f;   // right stick
    float lt = 0.0f, rt = 0.0f;   // triggers, 0..1
};
// Thread-safe; value-changed handlers fire later on the game's main run loop thread.
void set_virtual_gamepad_state(const VirtualGamepadState& st);
// The state last set (any thread): what the player holds now, whether or not the game has read it yet. Used by the
// game frame generation (metal_runtime_mtlfx.inl), which must not continue a camera turn the player has let go of.
VirtualGamepadState current_virtual_gamepad_state();

// Mouse and keyboard (the Android touch scheme, docs/touch_controls.md) -> AppKit events. The game pumps them itself
// (-nextEventMatchingMask: then -sendEvent:, 0x104eb974c) and its GameView reads deltaX / deltaY (camera),
// locationInWindow (menu cursor), scrollingDeltaX / Y, keyCode and modifierFlags. All calls are thread-safe; the
// events reach the game on its main thread.
enum MouseButton : int { kMouseLeft = 0, kMouseRight = 1, kMouseOther = 2 };
// Relative motion in view points, +dy = down (NSEvent deltaY). Moves the cursor too while the game has not locked it.
void push_mouse_move_relative(float dx, float dy);
// Cursor to a point of the game view: 0..1, origin top-left (Android); sent as a mouse move with that delta.
void push_mouse_move_absolute(float nx, float ny);
void push_mouse_button(int button, bool down);
// Wheel: +dy = scroll up (NSEvent scrollingDeltaY).
void push_mouse_scroll(float dx, float dy);
// macOS virtual key code (kVK_*). Shift / Control / Option / Command / Caps Lock become flagsChanged: events.
void push_key(uint16_t mac_key_code, bool down);
// Text typed on the Android keyboard (UTF-8, any script): one key press per character carrying it as -characters,
// so a text field gets it through NSTextInputContext (-insertText:) or the key event, as from a Mac keyboard.
void push_text(const std::string& utf8);
// What the game did with the cursor last: kCursorUnknown (no CGAssociateMouseAndMouseCursorPosition call yet),
// kCursorFree (menus: the cursor follows the mouse) or kCursorLocked (gameplay: the mouse turns the camera).
enum CursorMode : int { kCursorUnknown = 0, kCursorFree = 1, kCursorLocked = 2 };
int cursor_mode();

// The rumble motors for CoreHaptics (core_haptics.cpp): run the left and the right handle's motor at `left` / `right`
// 0..255 for `duration_ms`, replacing what runs; both 0 = stop. The Android side picks the actuator: the motors of the
// controller in use, or the phone's vibrator (the stronger side). Any thread (the haptics mixer's). Set by the Android
// side before the game starts and when controllers come and go; nullptr = nothing can vibrate, and the virtual
// controller then has no haptics (-[GCController haptics] nil).
using HapticsSink = void (*)(int left, int right, int duration_ms);
void set_haptics_sink(HapticsSink sink);
// -[NSWorkspace openURL:] with an http / https link: the Android side opens it in the phone's browser (the game goes to
// the background like any app the player leaves, and goes on when they come back). true = handed over. Any thread.
// Set before the game starts; nullptr (the default) = links are not opened and the game is told NO.
using OpenUrlSink = bool (*)(const char* url);
void set_open_url_sink(OpenUrlSink sink);
// GCDeviceHaptics, CHHapticEngine, CHHapticPattern, CHHapticEvent, the parameters and pattern players, played on the
// sink. Registered with the compat shims (games without a profile), after register_framework_shims.
void register_core_haptics(loader::SymbolResolver& resolver);
// The sink set_haptics_sink stored (nullptr: nothing can vibrate). Any thread.
HapticsSink haptics_sink();

// IOKit HID (iokit_hid.cpp): the virtual gamepad as a USB HID game pad (Xbox 360 wired controller layout) for games
// that look for controllers with IOHIDManager (Unity's player, Rewired). Also registers the CFSet functions
// IOHIDManagerCopyDevices' answer needs. Registered with the compat shims.
void register_iokit_hid(loader::SymbolResolver& resolver);
// Every virtual gamepad state (set_virtual_gamepad_state passes it on): element values, queues, callbacks.
void hid_gamepad_feed(const VirtualGamepadState& st);
// Whether the game has read the virtual controller through GameController (-extendedGamepad, -physicalInputProfile,
// -capture): the HID pad is then not shown, or every press would reach the game twice.
bool gc_gamepad_read_by_game();
// The HID pad's io_service_t (IOHIDDeviceGetService): an IORegistry entry of the compat shims' registry, whose
// properties are the device's (hid_service_properties: a new dictionary, +1; nullptr until the pad is attached).
inline constexpr uint32_t kHidPadService = 0x5004;
void* hid_service_properties();
// CFGetTypeID of the instances of a host class registered here (IOHID objects, CFSet); 0 = none registered.
void register_cf_type_id(const void* cls, uint64_t type_id);
uint64_t registered_cf_type_id(const void* obj);

// NSString with Foundation's reference counting (2026-12-12, Unity players): NSString / NSMutableString become
// pool-managed (an autoreleased string is released when its pool is popped) and the class convenience constructors
// (+stringWithUTF8String:, +stringWithFormat:, +stringWithString:, +stringWithCString:encoding:, NSMutableString's
// +string...) return their string autoreleased, as Foundation does. Off (the default): autorelease of a string is a
// counted no-op and those constructors hand out a reference nobody releases, so every such string stays for ever
// (Haste: ~230 strings a frame, a million after two minutes). Called once before the game runs.
void set_nsstring_autorelease(bool on);
// A string a class convenience constructor returns: autoreleased in that mode, unchanged otherwise.
void* convenience_string(void* s);

// --- CoreFoundation object helpers (also used by frameworks_ext.cpp) ---------------------------------------------
// String objects are host NSStrings (UTF-8 inside) and constant CFStrings in Apple's layout (8-bit or UTF-16, the
// game's __cfstring literals and the runtime's own constants). CFString counts lengths and ranges in UTF-16 units.
std::u16string utf8_to_utf16(std::string_view utf8);       // invalid bytes become U+FFFD
std::string utf16_to_utf8(const char16_t* units, size_t n);  // unpaired surrogates become U+FFFD
bool cf_is_string(const void* obj);
// Contents of a string object; "" for nil and for any other object (logged once per class).
std::string cf_string_utf8(const void* s);
std::u16string cf_string_utf16(const void* s);
// An NSDate (NSDateObj in the .cpp files: the object header, then one double) holds seconds since 2001-01-01 UTC. Until
// 0.3.8 it held seconds from the moment it was made, and a date kept for a while meant another moment.
inline constexpr double kReferenceDateUnix = 978307200.0;
double reference_date_now();
void* cf_make_string(const std::string& utf8);  // new host NSString, +1
// What the NSDictionary / CFDictionary shims store `key` under: a string's contents, any other object by identity
// (Foundation would use -isEqual: / -hash; the game's keys are strings, others are logged once per class).
std::string cf_dictionary_key(const void* key);  // numbers by value
// Kind of a host Foundation / CF object (CFGetTypeID).
enum class CfKind { kNull, kString, kData, kArray, kDictionary, kNumber, kBoolean, kOther };
CfKind cf_kind_of(const void* obj);
// Value of a number object: NSNumber, kCFBooleanTrue / False, the game's NSConstantIntegerNumber literals.
struct CfNumberValue {
    int64_t i = 0;
    double f = 0.0;
    bool is_float = false;
    bool is_unsigned = false;  // `i` holds a uint64_t
};
bool cf_number_value(const void* obj, CfNumberValue* out);  // false: not a number object
// "<what>: object %p of class X, called from game vm 0x..., thread ..." once per (what, class): for a CF / Foundation
// shim handed an object it does not handle. `what` must be a string literal (it is part of the key).
void cf_log_once_per_class(const char* what, const void* obj, const void* caller);

// The one object of an AppKit / Foundation string constant, by its name without the leading underscore
// ("NSWindowDidResizeNotification"): what the game's imported symbol holds, and the name of every notification the
// runtime posts under it. Games compare notification names with == against the constant (UE5
// FMacApplication::ProcessEvent, Palworld 0x103ee0308), so a new string with the same text is no notification to them.
void* framework_string_constant(const char* name);

// --- The main thread's run loop, for other shims (engine modules)---------------------------------------------------
// fn runs on the main thread at every turn of the main run loop (-[NSApplication run], nextEventMatchingMask:, ...),
// after the main dispatch queue: the CFRunLoop sources of the main thread are performed there.
void set_main_run_loop_extra_tick(void (*fn)());
// fn sees every NSLog line the game writes (the format string, arguments not expanded), on the calling thread.
void set_nslog_observer(void (*fn)(const std::string& text));
// Wakes the main run loop out of its wait (any thread).
void wake_main_run_loop_now();
// CFRunLoopRunInMode on the main thread: one turn of the main run loop (timers, dispatch queue, input, the extra
// tick), and a wait of up to wait_ms for a wake-up (or the next NSTimer).
void main_run_loop_tick();
void main_run_loop_wait(int64_t wait_ms);

// Foundation / CoreFoundation beyond the core's own set (frameworks_core_extra.inl): NSString formatting, NSNumber,
// mutable arrays and dictionaries, NSFileManager, NSError, NSURL, NSLocale, NSUserDefaults, NSCondition, mutable
// CFDictionary, CFEqual ... Called by an engine module after register_framework_shims; it replaces the thin
// versions of the same classes' methods, so games that were tested without it are not given it.
void register_foundation_extras(loader::SymbolResolver& resolver);

// Registers CoreFoundation, Foundation, AppKit, CoreGraphics, IOKit,
// QuartzCore, GameController, CoreHaptics, Audio stubs/shims strictly
// covering symbols imported by Cyberpunk 2077.
void register_framework_shims(loader::SymbolResolver& resolver);

}  // namespace machlator::frameworks
