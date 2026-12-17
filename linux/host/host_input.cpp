#include "host_input.hpp"

#include <dlfcn.h>
#include <unistd.h>
#include <xcb/xcb.h>
#include <xcb/xinput.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "frameworks/frameworks_core.hpp"

namespace machlator::linux_host {
namespace {

namespace fw = machlator::frameworks;

// Linux evdev key code (X11 keycode - 8) -> macOS virtual key code (kVK_*). 0xFF: no Mac key.
uint8_t mac_key(uint32_t evdev) {
    static const uint8_t kTable[128] = {
        0xFF, 0x35, 0x12, 0x13, 0x14, 0x15, 0x17, 0x16, 0x1A, 0x1C,  // 0 ..9: -, Esc, 1..8
        0x19, 0x1D, 0x1B, 0x18, 0x33, 0x30, 0x0C, 0x0D, 0x0E, 0x0F,  // 10..19: 9 0 - = Backspace Tab Q W E R
        0x11, 0x10, 0x20, 0x22, 0x1F, 0x23, 0x21, 0x1E, 0x24, 0x3B,  // 20..29: T Y U I O P [ ] Enter LCtrl
        0x00, 0x01, 0x02, 0x03, 0x05, 0x04, 0x26, 0x28, 0x25, 0x29,  // 30..39: A S D F G H J K L ;
        0x27, 0x32, 0x38, 0x2A, 0x06, 0x07, 0x08, 0x09, 0x0B, 0x2D,  // 40..49: ' ` LShift \ Z X C V B N
        0x2E, 0x2B, 0x2F, 0x2C, 0x3C, 0x43, 0x3A, 0x31, 0x39, 0x7A,  // 50..59: M , . / RShift KP* LAlt Space Caps F1
        0x78, 0x63, 0x76, 0x60, 0x61, 0x62, 0x64, 0x65, 0x6D, 0x47,  // 60..69: F2..F10 NumLock(Clear)
        0xFF, 0x59, 0x5B, 0x5C, 0x4E, 0x56, 0x57, 0x58, 0x45, 0x53,  // 70..79: Scroll KP7 KP8 KP9 KP- KP4 KP5 KP6 KP+ KP1
        0x54, 0x55, 0x52, 0x41, 0xFF, 0xFF, 0xFF, 0x67, 0x6F, 0xFF,  // 80..89: KP2 KP3 KP0 KP. - - - F11 F12 -
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x4C, 0x3E, 0x4B, 0xFF,  // 90..99: ... KPEnter RCtrl KP/ SysRq
        0x3D, 0xFF, 0x73, 0x7E, 0x74, 0x7B, 0x7C, 0x77, 0x7D, 0x79,  // 100..109: RAlt - Home Up PgUp Left Right End Down PgDn
        0x72, 0x75, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x51, 0xFF, 0xFF,  // 110..119: Insert(Help) Delete ... KP=
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x37, 0x36, 0xFF,              // 120..127: ... LMeta RMeta
    };
    return evdev < 128 ? kTable[evdev] : 0xFF;
}

xcb_atom_t intern(xcb_connection_t* c, const char* name) {
    xcb_intern_atom_reply_t* r = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, std::strlen(name), name), nullptr);
    const xcb_atom_t a = r ? r->atom : XCB_ATOM_NONE;
    std::free(r);
    return a;
}

// Touch screens reach X clients only as XInput 2.2 touch events (gamescope passes touches through, and Xwayland sends a
// client that never asked for them nothing it can click with). libxcb-xinput is opened at run time: without it there
// is no touch input, everything else works.
int select_touch(xcb_connection_t* c, xcb_window_t w) {
    void* lib = dlopen("libxcb-xinput.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        std::fprintf(stderr, "machlator: no libxcb-xinput.so.0 (%s): no touch input\n", dlerror());
        return -1;
    }
    auto* ext = static_cast<xcb_extension_t*>(dlsym(lib, "xcb_input_id"));
    auto query = reinterpret_cast<xcb_input_xi_query_version_cookie_t (*)(xcb_connection_t*, uint16_t, uint16_t)>(
        dlsym(lib, "xcb_input_xi_query_version"));
    auto query_reply = reinterpret_cast<xcb_input_xi_query_version_reply_t* (*)(
        xcb_connection_t*, xcb_input_xi_query_version_cookie_t, xcb_generic_error_t**)>(
        dlsym(lib, "xcb_input_xi_query_version_reply"));
    auto select = reinterpret_cast<xcb_void_cookie_t (*)(xcb_connection_t*, xcb_window_t, uint16_t,
                                                         const xcb_input_event_mask_t*)>(
        dlsym(lib, "xcb_input_xi_select_events"));
    if (!ext || !query || !query_reply || !select) return -1;
    const xcb_query_extension_reply_t* info = xcb_get_extension_data(c, ext);
    if (!info || !info->present) return -1;
    xcb_input_xi_query_version_reply_t* v = query_reply(c, query(c, 2, 2), nullptr);
    const bool touch = v && (v->major_version > 2 || (v->major_version == 2 && v->minor_version >= 2));
    std::free(v);
    if (!touch) return -1;
    struct {
        xcb_input_event_mask_t head;
        uint32_t mask;
    } m{{XCB_INPUT_DEVICE_ALL_MASTER, 1},
        XCB_INPUT_XI_EVENT_MASK_TOUCH_BEGIN | XCB_INPUT_XI_EVENT_MASK_TOUCH_UPDATE | XCB_INPUT_XI_EVENT_MASK_TOUCH_END};
    select(c, w, 1, &m.head);
    return info->major_opcode;
}

}  // namespace

bool HostWindow::open(const std::string& title, uint32_t width, uint32_t height) {
    int screen_num = 0;
    xcb_connection_t* c = xcb_connect(nullptr, &screen_num);
    if (!c || xcb_connection_has_error(c)) {
        std::fprintf(stderr, "machlator: cannot connect to the X server (DISPLAY=%s)\n",
                     std::getenv("DISPLAY") ? std::getenv("DISPLAY") : "");
        return false;
    }
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(c));
    for (int i = 0; i < screen_num && it.rem; ++i) xcb_screen_next(&it);
    xcb_screen_t* screen = it.data;
    width_ = width ? width : screen->width_in_pixels;
    height_ = height ? height : screen->height_in_pixels;
    if (const char* hz = std::getenv("MLR_REFRESH_HZ")) refresh_hz_ = std::strtof(hz, nullptr);

    const xcb_window_t w = xcb_generate_id(c);
    const uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK;
    const uint32_t values[] = {screen->black_pixel,
                               XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE | XCB_EVENT_MASK_BUTTON_PRESS |
                                   XCB_EVENT_MASK_BUTTON_RELEASE | XCB_EVENT_MASK_POINTER_MOTION |
                                   XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_FOCUS_CHANGE};
    xcb_create_window(c, XCB_COPY_FROM_PARENT, w, screen->root, 0, 0, static_cast<uint16_t>(width_),
                      static_cast<uint16_t>(height_), 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, mask,
                      values);
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8,
                        static_cast<uint32_t>(title.size()), title.data());
    static const char kClass[] = "machlator\0Machlator";
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8, sizeof(kClass), kClass);
    const uint32_t pid = static_cast<uint32_t>(getpid());
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, intern(c, "_NET_WM_PID"), XCB_ATOM_CARDINAL, 32, 1, &pid);
    const char* app = std::getenv("SteamAppId");
    if (!app || !*app) app = std::getenv("SteamGameId");
    if (app && *app) {
        const uint32_t appid = static_cast<uint32_t>(std::strtoul(app, nullptr, 10));
        if (appid) xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, intern(c, "STEAM_GAME"), XCB_ATOM_CARDINAL, 32, 1, &appid);
    }
    const xcb_atom_t fullscreen = intern(c, "_NET_WM_STATE_FULLSCREEN");
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, intern(c, "_NET_WM_STATE"), XCB_ATOM_ATOM, 32, 1, &fullscreen);
    delete_atom_ = intern(c, "WM_DELETE_WINDOW");
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, intern(c, "WM_PROTOCOLS"), XCB_ATOM_ATOM, 32, 1, &delete_atom_);
    xi_opcode_ = select_touch(c, w);
    xcb_map_window(c, w);
    xcb_flush(c);

    native_.xcb_connection = c;
    native_.xcb_window = w;
    return true;
}

void HostWindow::start_input_thread() {
    std::thread([this] { input_loop(); }).detach();
}

void HostWindow::input_loop() {
    auto* c = static_cast<xcb_connection_t*>(native_.xcb_connection);
    int last_x = -1, last_y = -1;
    xcb_generic_event_t* pending = nullptr;
    for (;;) {
        xcb_generic_event_t* ev = pending ? pending : xcb_wait_for_event(c);
        pending = nullptr;
        if (!ev) break;
        switch (ev->response_type & 0x7F) {
            case XCB_KEY_RELEASE: {
                // X11 autorepeat sends a release and a press with the same time for every repeat. macOS sends only
                // repeated key-downs while a key is held, so the pair becomes one repeated press and the key stays
                // down for the game (hold-to-confirm prompts reset on a release).
                auto* k = reinterpret_cast<xcb_key_release_event_t*>(ev);
                xcb_flush(c);
                xcb_generic_event_t* next = xcb_poll_for_event(c);
                if (next && (next->response_type & 0x7F) == XCB_KEY_PRESS) {
                    auto* p = reinterpret_cast<xcb_key_press_event_t*>(next);
                    if (p->detail == k->detail && p->time == k->time) {
                        const uint8_t mk = mac_key(p->detail >= 8 ? p->detail - 8u : 0u);
                        if (mk != 0xFF) fw::push_key(mk, true);
                        std::free(next);
                        break;
                    }
                }
                pending = next;
                const uint8_t mk = mac_key(k->detail >= 8 ? k->detail - 8u : 0u);
                if (mk != 0xFF) fw::push_key(mk, false);
                break;
            }
            case XCB_KEY_PRESS: {
                auto* k = reinterpret_cast<xcb_key_press_event_t*>(ev);
                const uint8_t mk = mac_key(k->detail >= 8 ? k->detail - 8u : 0u);
                if (mk != 0xFF) fw::push_key(mk, true);
                break;
            }
            case XCB_BUTTON_PRESS:
            case XCB_BUTTON_RELEASE: {
                auto* b = reinterpret_cast<xcb_button_press_event_t*>(ev);
                const bool down = (ev->response_type & 0x7F) == XCB_BUTTON_PRESS;
                switch (b->detail) {
                    case 1: fw::push_mouse_button(fw::kMouseLeft, down); break;
                    case 2: fw::push_mouse_button(fw::kMouseOther, down); break;
                    case 3: fw::push_mouse_button(fw::kMouseRight, down); break;
                    case 4: if (down) fw::push_mouse_scroll(0.0f, 1.0f); break;
                    case 5: if (down) fw::push_mouse_scroll(0.0f, -1.0f); break;
                    case 6: if (down) fw::push_mouse_scroll(1.0f, 0.0f); break;
                    case 7: if (down) fw::push_mouse_scroll(-1.0f, 0.0f); break;
                    default: break;
                }
                break;
            }
            case XCB_MOTION_NOTIFY: {
                auto* m = reinterpret_cast<xcb_motion_notify_event_t*>(ev);
                if (fw::cursor_mode() == fw::kCursorLocked) {
                    // A locked cursor (camera): relative motion, the pointer kept at the window's centre.
                    const int cx = static_cast<int>(width_ / 2), cy = static_cast<int>(height_ / 2);
                    if (m->event_x != cx || m->event_y != cy) {
                        fw::push_mouse_move_relative(static_cast<float>(m->event_x - cx),
                                                     static_cast<float>(m->event_y - cy));
                        xcb_warp_pointer(c, XCB_NONE, native_.xcb_window, 0, 0, 0, 0, static_cast<int16_t>(cx),
                                         static_cast<int16_t>(cy));
                        xcb_flush(c);
                    }
                } else if (m->event_x != last_x || m->event_y != last_y) {
                    fw::push_mouse_move_absolute(static_cast<float>(m->event_x) / static_cast<float>(width_),
                                                 static_cast<float>(m->event_y) / static_cast<float>(height_));
                }
                last_x = m->event_x;
                last_y = m->event_y;
                break;
            }
            case XCB_CONFIGURE_NOTIFY: {
                auto* cfg = reinterpret_cast<xcb_configure_notify_event_t*>(ev);
                if (cfg->width && cfg->height && (cfg->width != width_ || cfg->height != height_)) {
                    width_ = cfg->width;
                    height_ = cfg->height;
                    fw::request_display_resize(width_, height_);
                }
                break;
            }
            case XCB_GE_GENERIC: {
                // The first finger is the mouse, as the Android launcher does it: it moves the pointer to where it
                // touches and holds the left button until it lifts. Other fingers are ignored.
                auto* ge = reinterpret_cast<xcb_ge_generic_event_t*>(ev);
                if (xi_opcode_ < 0 || ge->extension != xi_opcode_) break;
                auto* t = reinterpret_cast<xcb_input_touch_begin_event_t*>(ev);
                const float nx = static_cast<float>(t->event_x) / 65536.0f / static_cast<float>(width_);
                const float ny = static_cast<float>(t->event_y) / 65536.0f / static_cast<float>(height_);
                if (ge->event_type == XCB_INPUT_TOUCH_BEGIN && !touch_down_) {
                    touch_down_ = true;
                    touch_id_ = t->detail;
                    fw::push_mouse_move_absolute(nx, ny);
                    fw::push_mouse_button(fw::kMouseLeft, true);
                } else if (touch_down_ && t->detail == touch_id_) {
                    fw::push_mouse_move_absolute(nx, ny);
                    if (ge->event_type == XCB_INPUT_TOUCH_END) {
                        fw::push_mouse_button(fw::kMouseLeft, false);
                        touch_down_ = false;
                    }
                }
                break;
            }
            case XCB_FOCUS_IN: fw::set_app_focused(true); break;
            case XCB_FOCUS_OUT: fw::set_app_focused(false); break;
            case XCB_CLIENT_MESSAGE: {
                auto* cm = reinterpret_cast<xcb_client_message_event_t*>(ev);
                if (cm->data.data32[0] == delete_atom_) fw::request_app_quit();
                break;
            }
            default: break;
        }
        std::free(ev);
    }
}

// --- controllers (SDL2, opened at run time) -----------------------------------------------------------------------

namespace {

struct Sdl {
    int (*Init)(uint32_t) = nullptr;
    int (*NumJoysticks)() = nullptr;
    int (*IsGameController)(int) = nullptr;
    void* (*GameControllerOpen)(int) = nullptr;
    void (*GameControllerClose)(void*) = nullptr;
    int (*GameControllerGetAttached)(void*) = nullptr;
    uint8_t (*GameControllerGetButton)(void*, int) = nullptr;
    int16_t (*GameControllerGetAxis)(void*, int) = nullptr;
    void (*GameControllerUpdate)() = nullptr;
    void (*PumpEvents)() = nullptr;
    int (*GameControllerRumble)(void*, uint16_t, uint16_t, uint32_t) = nullptr;
};

constexpr uint32_t kSdlInitGameController = 0x00002000u;
constexpr uint32_t kSdlInitEvents = 0x00004000u;

bool load_sdl(Sdl& s) {
    void* h = dlopen("libSDL2-2.0.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!h) return false;
    auto sym = [h](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(h, name));
        return fn != nullptr;
    };
    return sym(s.Init, "SDL_Init") && sym(s.NumJoysticks, "SDL_NumJoysticks") &&
           sym(s.IsGameController, "SDL_IsGameController") && sym(s.GameControllerOpen, "SDL_GameControllerOpen") &&
           sym(s.GameControllerClose, "SDL_GameControllerClose") &&
           sym(s.GameControllerGetAttached, "SDL_GameControllerGetAttached") &&
           sym(s.GameControllerGetButton, "SDL_GameControllerGetButton") &&
           sym(s.GameControllerGetAxis, "SDL_GameControllerGetAxis") &&
           sym(s.GameControllerUpdate, "SDL_GameControllerUpdate") && sym(s.PumpEvents, "SDL_PumpEvents") &&
           (sym(s.GameControllerRumble, "SDL_GameControllerRumble") || true);
}

float axis(int16_t v) { return std::fmax(-1.0f, static_cast<float>(v) / 32767.0f); }

Sdl g_sdl;
void* g_pad = nullptr;

void rumble(int left, int right, int duration_ms) {
    if (g_pad && g_sdl.GameControllerRumble) {
        g_sdl.GameControllerRumble(g_pad, static_cast<uint16_t>(left * 257), static_cast<uint16_t>(right * 257),
                                   static_cast<uint32_t>(duration_ms));
    }
}

void gamepad_loop() {
    // SDL button index -> VirtualGamepadButton.
    static const int kMap[][2] = {
        {0, fw::kVgpA}, {1, fw::kVgpB}, {2, fw::kVgpX}, {3, fw::kVgpY},
        {4, fw::kVgpOptions}, {5, fw::kVgpHome}, {6, fw::kVgpMenu},
        {7, fw::kVgpLeftThumbstickButton}, {8, fw::kVgpRightThumbstickButton},
        {9, fw::kVgpLeftShoulder}, {10, fw::kVgpRightShoulder},
        {11, fw::kVgpDpadUp}, {12, fw::kVgpDpadDown}, {13, fw::kVgpDpadLeft}, {14, fw::kVgpDpadRight},
    };
    fw::VirtualGamepadState last{};
    auto next_scan = std::chrono::steady_clock::now();
    for (;;) {
        g_sdl.PumpEvents();
        const auto now = std::chrono::steady_clock::now();
        if (g_pad && !g_sdl.GameControllerGetAttached(g_pad)) {
            g_sdl.GameControllerClose(g_pad);
            g_pad = nullptr;
        }
        if (!g_pad && now >= next_scan) {
            next_scan = now + std::chrono::seconds(1);
            for (int i = 0, n = g_sdl.NumJoysticks(); i < n && !g_pad; ++i) {
                if (g_sdl.IsGameController(i)) g_pad = g_sdl.GameControllerOpen(i);
            }
        }
        fw::VirtualGamepadState st{};
        if (g_pad) {
            g_sdl.GameControllerUpdate();
            for (const auto& m : kMap) {
                if (g_sdl.GameControllerGetButton(g_pad, m[0])) st.buttons |= 1u << m[1];
            }
            st.lx = axis(g_sdl.GameControllerGetAxis(g_pad, 0));
            st.ly = -axis(g_sdl.GameControllerGetAxis(g_pad, 1));
            st.rx = axis(g_sdl.GameControllerGetAxis(g_pad, 2));
            st.ry = -axis(g_sdl.GameControllerGetAxis(g_pad, 3));
            st.lt = std::fmax(0.0f, axis(g_sdl.GameControllerGetAxis(g_pad, 4)));
            st.rt = std::fmax(0.0f, axis(g_sdl.GameControllerGetAxis(g_pad, 5)));
        }
        if (std::memcmp(&st, &last, sizeof(st)) != 0) {
            fw::set_virtual_gamepad_state(st);
            last = st;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
}

}  // namespace

void start_gamepad_thread() {
    if (!load_sdl(g_sdl)) {
        std::fprintf(stderr, "machlator: libSDL2-2.0.so.0 not found: no controller input\n");
        return;
    }
    std::thread([] {
        // SDL's events are pumped by the thread that started it.
        if (g_sdl.Init(kSdlInitGameController | kSdlInitEvents) != 0) {
            std::fprintf(stderr, "machlator: SDL_Init(GAMECONTROLLER) failed: no controller input\n");
            return;
        }
        fw::set_haptics_sink(rumble);
        gamepad_loop();
    }).detach();
}

}  // namespace machlator::linux_host
