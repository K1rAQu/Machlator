// Carbon's windows and views (HIWindow, HIView, HIObject), its nibs, and what else a program of that kind asks for at its
// start. Part of darwin_compat_shims.cpp, after carbon_events.inl.
//
// A window made for HIViews (kWindowCompositingAttribute, HIWindowCreate, a nib's) has the bounds the program gives it, and a
// Cocoa view in it the size of its HIView: OpenGL draws at that size and the picture is stretched over the screen. Any other
// window has the whole screen, as before (old_mac_api.inl): AGL draws there.
// A window with buttons is shown as a form by the launcher (frameworks_controls.inl); a press comes back as Carbon's command.

namespace {
namespace carbon {

// ---- views
enum class Look { kPlain, kContent, kButton, kLabel, kText, kScroll, kCocoa };
struct Window;
struct ObjectClass;
struct View : Target {
    Window* window = nullptr;
    View* parent = nullptr;
    std::vector<View*> children;  // theirs is the reference their maker had: they go with the window
    NSRectD frame{};              // in the parent, from its upper left corner
    uint32_t signature = 0;
    int32_t id = 0;
    bool visible = true, enabled = true;
    Look look = Look::kPlain;
    std::string text;             // a button's title, a label's or a text view's text
    uint32_t command = 0;
    bool is_default = false;
    void* cocoa = nullptr;        // HICocoaView: the NSView, kept
    void* wrapped_by = nullptr;
    std::vector<uint8_t> layout;  // HILayoutInfo as the program gave it
    ObjectClass* cls = nullptr;
    void* instance = nullptr;
    ~View();
};
struct Window : Target {
    int top = 0, left = 0, bottom = 0, right = 0;
    bool own_bounds = false;
    uint32_t cls = 6, attributes = 0;  // kDocumentWindowClass
    std::string title;
    bool visible = false, modified = false;
    bool gets_active = true;  // false after SetWindowActivationScope(kWindowActivationScopeNone): only ActivateWindow does it then
    View* root = nullptr;
    View* content = nullptr;
    std::map<std::pair<uint32_t, uint32_t>, std::vector<uint8_t>> properties;
    int64_t reference = 0;
    void* form = nullptr;  // the NSWindow the launcher shows
    bool form_old = true;
    double width() const { return right - left; }
    double height() const { return bottom - top; }
    ~Window();
};
struct ObjectClass : objc::ObjcObject {
    std::string name;
    ObjectClass* base = nullptr;
    HandlerFn fn = nullptr;
    std::vector<Kind> kinds;
    void* data = nullptr;
};
objc::ObjcClass *g_view = nullptr, *g_window = nullptr, *g_object_class = nullptr, *g_nib = nullptr;
std::vector<Window*> g_windows;  // the front one first; each has one reference
Window* g_active = nullptr;
std::map<std::string, ObjectClass*> g_object_classes;
std::map<const void*, View*> g_pressed;  // a form's button -> ours

bool is_window(const void* w) { return w && std::find(g_windows.begin(), g_windows.end(), w) != g_windows.end(); }
bool has_windows() { return !g_windows.empty(); }

NSRectD screen() {
    const auto mode = old_mac::display_mode_values(*g_resolver);
    return {0, 0, static_cast<double>(mode.width), static_cast<double>(mode.height)};
}
Window* front_window() {
    for (Window* w : g_windows) {
        if (w->visible) return w;
    }
    return nullptr;
}
// The one that becomes active by itself.
Window* next_active() {
    for (Window* w : g_windows) {
        if (w->visible && w->gets_active) return w;
    }
    return nullptr;
}
View* cocoa_below(View* v) {
    if (!v) return nullptr;
    if (v->cocoa) return v;
    for (View* c : v->children) {
        if (View* const found = cocoa_below(c)) return found;
    }
    return nullptr;
}
// The window whose picture fills the screen: a place on the screen is one in it.
Window* picture_window() {
    for (Window* w : g_windows) {
        if (w->visible && w->own_bounds && cocoa_below(w->root)) return w;
    }
    return nullptr;
}
cf_more::Point on_picture(cf_more::Point at) {
    const Window* const w = picture_window();
    const NSRectD whole = screen();
    if (!w || whole.w <= 0 || whole.h <= 0) return at;
    return {w->left + at.x * w->width() / whole.w, w->top + at.y * w->height() / whole.h};
}

std::vector<Target*> way_of(Event* e, Target* target) {
    std::vector<Target*> way;
    const auto add = [&way](Target* t) {
        if (t && std::find(way.begin(), way.end(), t) == way.end()) way.push_back(t);
    };
    Window* window = nullptr;
    if (target == g_dispatcher || target == g_focus) {
        if (target == g_dispatcher) add(target);
        void* const named = e->object(kWindowClass);
        if (is_window(named)) window = static_cast<Window*>(named);
        else if (target == g_focus || e->cls == kKeyboard || e->cls == kMouse || e->cls == four("tinp") || e->cls == kCommandClass) window = front_window();
    } else if (target && objc::object_class(target) == g_view) {
        add(target);
        if (e->cls == kObjectClass) return way;  // told to the object alone
        auto* v = static_cast<View*>(target);
        window = v->window;
        while ((v = v->parent)) add(v);
    } else if (target && objc::object_class(target) == g_window) {
        window = static_cast<Window*>(target);
    }
    add(window);
    add(g_application);
    return way;
}

void place_cocoa(View* v) {
    if (v->cocoa) frameworks::ui_place_view(v->cocoa, v->frame.w, v->frame.h);
}
void view_changed(View* v) {
    if (v && v->window) v->window->form_old = true;
}
int32_t tell_view(View* v, uint32_t kind) {  // kEventClassControl
    if (v->handlers.empty()) return kNotHandled;
    Own<Event> e(make_event(kControlClass, kind));
    e->set_object(kDirect, four("ctrl"), v);
    return send(e.p, v);
}
// Which sides of its parent a view keeps to (HILayoutInfo, packed to two bytes): 1 the near side, 2 the far one.
int side_kind(const View* v, int side) {  // top, left, bottom, right
    const size_t at = 4 + static_cast<size_t>(side) * (word() + 2 + word()) + word();
    uint16_t kind = 0;
    if (v->layout.size() >= at + 2) std::memcpy(&kind, v->layout.data() + at, 2);
    return kind;
}
void set_frame(View* v, NSRectD to) {
    const double dw = to.w - v->frame.w, dh = to.h - v->frame.h;
    v->frame = to;
    place_cocoa(v);
    view_changed(v);
    tell_view(v, 154);  // kEventControlBoundsChanged
    if (dw == 0 && dh == 0) return;
    for (View* c : v->children) {
        NSRectD f = c->frame;
        const bool right = side_kind(c, 3) == 2, bottom = side_kind(c, 2) == 2;
        if (right) (side_kind(c, 1) ? f.w : f.x) += dw;
        if (bottom) (side_kind(c, 0) ? f.h : f.y) += dh;
        if (right || bottom) set_frame(c, f);
    }
}
void move_into(View* v, Window* w) {
    v->window = w;
    for (View* c : v->children) move_into(c, w);
}
void take_out(View* v) {
    if (!v->parent) return;
    auto& list = v->parent->children;
    list.erase(std::remove(list.begin(), list.end(), v), list.end());
    view_changed(v);
    v->parent = nullptr;
    move_into(v, nullptr);
}
int32_t put_into(View* parent, View* child) {
    if (!parent || !child || parent == child) return kParamErr;
    take_out(child);
    parent->children.push_back(child);
    child->parent = parent;
    move_into(child, parent->window);
    view_changed(child);
    place_cocoa(child);
    return 0;
}
View* make_view(Look look, NSRectD frame = {}) {
    View* const v = objc::make_object<View>(g_view);
    v->look = look;
    v->frame = frame;
    return v;
}
View* find_view(View* v, uint32_t signature, int32_t id) {
    if (!v) return nullptr;
    if (v->signature == signature && v->id == id) return v;
    for (View* c : v->children) {
        if (View* const found = find_view(c, signature, id)) return found;
    }
    return nullptr;
}

// ---- objects of the program's own classes
int32_t create_object(const void* class_id, Event* initialize, void** out) {
    if (!out) return kParamErr;
    *out = nullptr;
    const std::string name = cf_more::text_of(class_id);
    const auto at = g_object_classes.find(name);
    if (at == g_object_classes.end()) {
        MLR_LOGW(kTag, "HIObjectCreate('%s'): no such class", name.c_str());
        return kParamErr;
    }
    ObjectClass* const cls = at->second;
    Own<View> v(make_view(Look::kPlain));
    v->cls = cls;
    Own<Event> construct(make_event(kObjectClass, 1));
    construct->set_object(four("hioi"), kObjectClass, v.p);
    static Call s_nobody;  // nothing comes after the class itself
    const int32_t r = x86::callable(cls->fn)(&s_nobody, construct.p, cls->data);
    if (r != 0 && r != kNotHandled) return r;
    if (const Parameter* const p = construct->find(four("hioi")); p && p->type == four("void")) v->instance = address_in(p->data);
    std::vector<uint32_t> kinds;
    for (const Kind& k : cls->kinds) kinds.insert(kinds.end(), {k.cls, k.kind});
    install_handler(v.p, cls->fn, cls->kinds.size(), kinds.data(), v->instance, nullptr);
    Own<Event> plain(initialize ? nullptr : make_event(kObjectClass, 2));
    Event* const first = initialize ? initialize : plain.p;
    first->cls = kObjectClass;
    first->kind = 2;
    const int32_t started = send(first, v.p);
    if (started != 0 && started != kNotHandled) return started;
    *out = cf_more::kept(v.p);
    return 0;
}
View::~View() {
    if (cls && cls->fn) {
        Own<Event> e(make_event(kObjectClass, 3));
        static Call s_nobody;
        x86::callable(cls->fn)(&s_nobody, e.p, instance);
    }
    for (View* c : children) {
        c->parent = nullptr;
        drop(c);
    }
    for (auto it = g_pressed.begin(); it != g_pressed.end();) it = it->second == this ? g_pressed.erase(it) : std::next(it);
    drop(cocoa);
}

// ---- windows
void hide_form(Window* w) {
    if (!w->form) return;
    void* const form = std::exchange(w->form, nullptr);
    msg<void>(form, "orderOut:", static_cast<void*>(nullptr));
    drop(form);
}
Window::~Window() {
    hide_form(this);
    drop(root);
}

int32_t tell_window(Window* w, uint32_t kind) {
    Own<Event> e(make_event(kWindowClass, kind));
    e->set_object(kDirect, kWindowClass, w);
    return send(e.p, w);
}
void activate(Window* w) {
    if (g_active == w) return;
    if (Window* const before = std::exchange(g_active, w); is_window(before)) {
        tell_window(before, 201);  // kEventWindowFocusRelinquish
        tell_window(before, 6);    // kEventWindowDeactivated
    }
    if (!w) return;
    tell_window(w, 5);    // kEventWindowActivated
    tell_window(w, 200);  // kEventWindowFocusAcquired
}
void to_front(Window* w) {
    g_windows.erase(std::remove(g_windows.begin(), g_windows.end(), w), g_windows.end());
    g_windows.insert(g_windows.begin(), w);
}
// Where the window stands does not change, and only the front one becomes active. BioShock Infinite puts a black window behind
// its own (SendBehind, kWindowActivationScopeNone) as it goes to the full screen; made active by this, it took the place of the
// game's, which was told it had been left, went back from the full screen and made itself 0x0: a picture of one pixel (0.6.99).
void show(Window* w) {
    if (!is_window(w)) return;
    Own<Window> held(static_cast<Window*>(cf_more::kept(w)));
    if (!w->visible) {
        tell_window(w, 22);  // kEventWindowShowing
        w->visible = true;
        w->form_old = true;
        tidy_windows();
        tell_window(w, 24);  // kEventWindowShown
        MLR_LOGI(kTag, "Carbon window %p '%s' is shown, %.0fx%.0f at (%d, %d)%s", static_cast<void*>(w), w->title.c_str(), w->width(), w->height(),
                 w->left, w->top, w->own_bounds ? "" : " (it has the whole screen)");
    }
    if (next_active() == w) activate(w);
    tell_window(w, 1);  // kEventWindowUpdate
}
void hide(Window* w) {
    if (!is_window(w) || !w->visible) return;
    Own<Window> held(static_cast<Window*>(cf_more::kept(w)));
    tell_window(w, 23);  // kEventWindowHiding
    w->visible = false;
    hide_form(w);
    tell_window(w, 25);  // kEventWindowHidden
    if (g_active == w) activate(next_active());
}
void dispose(Window* w) {
    if (!is_window(w)) return;
    Own<Window> held(static_cast<Window*>(cf_more::kept(w)));
    hide(w);
    tell_window(w, 73);  // kEventWindowClosed
    if (g_active == w) g_active = nullptr;
    g_windows.erase(std::remove(g_windows.begin(), g_windows.end(), w), g_windows.end());
    drop(w);
}

void store_rect(int16_t* r, int top, int left, int bottom, int right) {
    if (!r) return;
    r[0] = short_of(top), r[1] = short_of(left), r[2] = short_of(bottom), r[3] = short_of(right);
}
void window_rect(const Window* w, int16_t* r) {
    if (w && w->own_bounds) store_rect(r, w->top, w->left, w->bottom, w->right);
    else store_rect(r, 0, 0, static_cast<int>(screen().h), static_cast<int>(screen().w));
}
Window* make_window(const int16_t* r, uint32_t cls, uint32_t attributes, bool own_bounds) {
    Window* const w = objc::make_object<Window>(g_window);
    w->cls = cls;
    w->attributes = attributes;
    w->own_bounds = own_bounds && r && r[2] > r[0] && r[3] > r[1];
    if (w->own_bounds) w->top = r[0], w->left = r[1], w->bottom = r[2], w->right = r[3];
    else w->bottom = static_cast<int>(screen().h), w->right = static_cast<int>(screen().w);
    w->root = make_view(Look::kPlain, {0, 0, w->width(), w->height()});
    w->content = make_view(Look::kContent, {0, 0, w->width(), w->height()});
    w->content->signature = kWindowClass;  // kHIViewWindowContentID
    w->content->id = 1;
    w->content->layout.assign(4 + 4 * (2 * word() + 2), 0);
    for (int side = 0; side < 4; ++side) {
        const uint16_t kind = side < 2 ? 1 : 2;
        std::memcpy(w->content->layout.data() + 4 + side * (2 * word() + 2) + word(), &kind, 2);
    }
    w->root->window = w;
    put_into(w->root, w->content);
    g_windows.insert(g_windows.begin(), w);  // in front of the others, where it is seen once it is shown
    return w;
}
// The program is asked before (kEventWindowBoundsChanging, whose kEventParamCurrentBounds it may change) and told after.
int32_t set_bounds(Window* w, int top, int left, int bottom, int right) {
    if (!is_window(w)) return kParamErr;
    if (!w->own_bounds) return 0;
    Own<Window> held(static_cast<Window*>(cf_more::kept(w)));
    constexpr uint32_t kQuickDrawRect = four("qdrt");
    const auto rect = [](int t, int l, int b, int r) { return value_bytes<int16_t>({short_of(t), short_of(l), short_of(b), short_of(r)}); };
    const auto before = rect(w->top, w->left, w->bottom, w->right);
    const auto tell = [&](uint32_t kind, const std::vector<uint8_t>& now_bounds) {
        Own<Event> e(make_event(kWindowClass, kind));
        e->set_object(kDirect, kWindowClass, w);
        const bool sized = bottom - top != w->bottom - w->top || right - left != w->right - w->left;
        e->set(four("attr"), four("magn"), value_bytes<uint32_t>({(sized ? 8u : 0u) | (top != w->top || left != w->left ? 16u : 0u)}));
        e->set(four("orct"), kQuickDrawRect, before);
        e->set(four("prct"), kQuickDrawRect, before);
        e->set(four("crct"), kQuickDrawRect, now_bounds);
        send(e.p, w);
        int16_t now_is[4] = {};
        get_parameter(e.p, four("crct"), kQuickDrawRect, nullptr, sizeof(now_is), nullptr, now_is);
        return std::array<int, 4>{now_is[0], now_is[1], now_is[2], now_is[3]};
    };
    const auto wanted = tell(26, rect(top, left, bottom, right));
    if (wanted[2] > wanted[0] && wanted[3] > wanted[1]) top = wanted[0], left = wanted[1], bottom = wanted[2], right = wanted[3];
    if (top == w->top && left == w->left && bottom == w->bottom && right == w->right) return 0;
    const int t = std::exchange(w->top, top), l = std::exchange(w->left, left), b = std::exchange(w->bottom, bottom), r = std::exchange(w->right, right);
    (void)t, (void)l, (void)b, (void)r;
    set_frame(w->root, {0, 0, w->width(), w->height()});
    MLR_LOGI(kTag, "Carbon window %p: %.0fx%.0f at (%d, %d)", static_cast<void*>(w), w->width(), w->height(), w->left, w->top);
    tell(27, rect(top, left, bottom, right));
    return 0;
}

// ---- windows with buttons, as the launcher shows them
void drop_text(void* object, const char* selector, const std::string& text) {
    void* const s = cf_make_string(text);
    msg<void>(object, selector, s);
    drop(s);
}
bool has_buttons(const View* v) {
    return v && v->visible && (v->look == Look::kButton || std::any_of(v->children.begin(), v->children.end(), [](const View* c) { return has_buttons(c); }));
}
void press(View* v) {
    Own<View> held(static_cast<View*>(cf_more::kept(v)));
    MLR_LOGI(kTag, "Carbon: the button '%s' is pressed", v->text.c_str());
    Own<Event> hit(make_event(kControlClass, 13));  // kEventControlHit
    hit->set_object(kDirect, four("ctrl"), v);
    hit->set(four("cprt"), four("cprt"), value_bytes<int16_t>({10}));  // kControlButtonPart
    send(hit.p, v);
    if (!v->command) return;
    Own<Event> command(make_event(kCommandClass, 1));  // kEventCommandProcess
    std::vector<uint8_t> is = value_bytes<uint32_t>({4, v->command});  // HICommand: kHICommandFromControl, what, which
    const auto control = address_bytes(v);
    is.insert(is.end(), control.begin(), control.end());
    is.insert(is.end(), 2, 0);
    command->set(kDirect, four("hcmd"), is);
    command->set_object(four("ctrl"), four("ctrl"), v);
    if (send(command.p, v) == kNotHandled) MLR_LOGW(kTag, "Carbon: nothing takes the command of '%s'", v->text.c_str());
}
void fill_form(void* content, const View* v, double x, double y, double height, NSRectD around) {
    if (!v->visible) return;
    x += v->frame.x, y += v->frame.y;
    const NSRectD at{x, height - y - v->frame.h, v->frame.w, v->frame.h};  // AppKit counts from below
    const auto made = [&](const char* cls, NSRectD r) { return msg(msg(objc::lookup_class(cls), "alloc"), "initWithFrame:", r); };
    void* item = nullptr;
    switch (v->look) {
        case Look::kButton:
            item = made("NSButton", at);
            drop_text(item, "setTitle:", v->text);
            msg<void>(item, "setTarget:", msg(objc::lookup_class("__CarbonForm"), "shared"));
            msg<void>(item, "setAction:", static_cast<const void*>(objc::register_selector("carbonPress:")));
            msg<void>(item, "setEnabled:", v->enabled);
            if (v->is_default) drop_text(item, "setKeyEquivalent:", "\r");
            g_pressed[item] = const_cast<View*>(v);
            break;
        case Look::kLabel:
            if (v->text.empty()) break;
            item = made("NSTextField", at);
            drop_text(item, "setStringValue:", v->text);
            for (const char* off : {"setEditable:", "setSelectable:", "setBezeled:", "setDrawsBackground:"}) msg<void>(item, off, false);
            break;
        case Look::kText: {
            item = made("NSScrollView", around.w > 0 ? around : at);
            void* const text = made("NSTextView", {0, 0, around.w > 0 ? around.w : at.w, around.w > 0 ? around.h : at.h});
            drop_text(text, "setString:", v->text);
            msg<void>(text, "setEditable:", false);
            msg<void>(item, "setDocumentView:", text);
            drop(text);
            break;
        }
        case Look::kScroll: around = at; break;
        default: break;
    }
    if (item) {
        msg<void>(content, "addSubview:", item);
        drop(item);
    }
    for (const View* c : v->children) fill_form(content, c, x, y, height, around);
}
void show_form(Window* w) {
    hide_form(w);
    objc::AutoreleasePoolScope pool;
    const NSRectD r{0, 0, w->width(), w->height()};
    void* const form = msg(msg(objc::lookup_class("NSWindow"), "alloc"), "initWithContentRect:styleMask:backing:defer:", r, uint64_t{1}, uint64_t{2}, false);
    void* const content = msg(msg(objc::lookup_class("NSView"), "alloc"), "initWithFrame:", r);
    if (!form || !content) return;
    msg<void>(form, "setContentView:", content);
    frameworks::ui_place_view(content, r.w, r.h);
    drop_text(form, "setTitle:", w->title);
    fill_form(content, w->root, 0, 0, r.h, {});
    drop(content);
    w->form = form;
    msg<void>(form, "makeKeyAndOrderFront:", static_cast<void*>(nullptr));
}
// Called before the program waits for its next event: what has changed in its forms is shown.
void tidy_windows() {
    const std::vector<Window*> now_there = g_windows;
    for (Window* w : now_there) {
        if (!w->visible || !w->form_old) continue;
        w->form_old = false;
        if (has_buttons(w->root) && !cocoa_below(w->root)) show_form(w);
        else hide_form(w);
    }
}

// ---- NSEvent -> Carbon's event
Event* event_of(void* ns) {
    const auto type = msg<uint64_t>(ns, "type");
    const auto flags = modifiers_of(msg<uint64_t>(ns, "modifierFlags"));
    const auto number = [](uint32_t v) { return value_bytes<uint32_t>({v}); };
    Event* const e = make_event(kOther, static_cast<uint32_t>(type));
    e->ns = cf_more::kept(ns);
    if (const double when = msg<double>(ns, "timestamp"); when > 0) e->time = when;
    Window* const window = front_window();
    const auto mouse = [&](uint32_t kind) {
        e->cls = kMouse;
        e->kind = kind;
        cf_more::Point at = msg<cf_more::Point>(ns, "locationInWindow");
        at = on_picture({at.x, screen().h - at.y});
        e->set(four("mloc"), four("hipt"), float_bytes({at.x, at.y}));
        const double left = window && window->own_bounds ? window->left : 0, top = window && window->own_bounds ? window->top : 0;
        e->set(four("wmou"), four("hipt"), float_bytes({at.x - left, at.y - top}));
        if (window) e->set_object(kWindowClass, kWindowClass, window);
        e->set(four("kmod"), four("magn"), number(flags));
    };
    const auto button = [&](uint16_t which) {
        e->set(four("mbtn"), four("mbtn"), value_bytes<uint16_t>({which}));
        e->set(four("chor"), four("magn"), number(static_cast<uint32_t>(msg<uint64_t>(objc::lookup_class("NSEvent"), "pressedMouseButtons"))));
    };
    const auto moved = [&] {
        e->set(four("mdta"), four("hipt"), float_bytes({msg<double>(ns, "deltaX"), msg<double>(ns, "deltaY")}));
    };
    // NSEventTypeOther...: button 2 is Carbon's third one, and so on
    const auto other = [&] { return static_cast<uint16_t>(msg<int64_t>(ns, "buttonNumber") + 1); };
    switch (type) {
        case 1: case 3: case 25:
        case 2: case 4: case 26:
            mouse(type == 1 || type == 3 || type == 25 ? 1 : 2);
            button(type <= 2 ? 1 : type <= 4 ? 2 : other());
            e->set(four("ccnt"), four("magn"), number(static_cast<uint32_t>(std::max<int64_t>(1, msg<int64_t>(ns, "clickCount")))));
            break;
        case 5:
            mouse(5);
            moved();
            break;
        case 6: case 7: case 27:
            mouse(6);
            button(type == 6 ? 1 : type == 7 ? 2 : other());
            moved();
            break;
        case 22: {
            mouse(10);  // kEventMouseWheelMoved
            const double dx = msg<double>(ns, "deltaX"), dy = msg<double>(ns, "deltaY");
            const bool across = std::fabs(dx) > std::fabs(dy);
            const double by = across ? dx : dy;
            const auto lines = static_cast<int32_t>(by > 0 ? std::ceil(by) : std::floor(by));
            e->set(four("mwax"), four("mwax"), value_bytes<uint16_t>({static_cast<uint16_t>(across ? 0 : 1)}));
            e->set(four("mwdl"), four("long"), value_bytes<int32_t>({lines}));
            break;
        }
        case 10: case 11: {
            e->cls = kKeyboard;
            e->kind = type == 11 ? 3 : msg<bool>(ns, "isARepeat") ? 2 : 1;
            const std::string text = cf_more::text_of(msg(ns, "characters"));
            std::vector<uint16_t> wide;
            if (void* const s = msg(ns, "characters")) {
                const auto n = msg<uint64_t>(s, "length");
                for (uint64_t i = 0; i < n; ++i) wide.push_back(msg<uint16_t>(s, "characterAtIndex:", i));
            }
            // Carbon's own codes for what AppKit counts from U+F700 on
            static const std::map<uint16_t, uint8_t> s_codes{{0xF700, 0x1E}, {0xF701, 0x1F}, {0xF702, 0x1C}, {0xF703, 0x1D}, {0xF728, 0x7F},
                                                             {0xF729, 0x01}, {0xF72B, 0x04}, {0xF72C, 0x0B}, {0xF72D, 0x0C}, {0xF746, 0x05}};
            uint8_t character = 0;
            if (!wide.empty()) {
                const auto known = s_codes.find(wide[0]);
                character = known != s_codes.end() ? known->second : wide[0] >= 0xF700 ? 0x10 : wide[0] < 0x80 ? static_cast<uint8_t>(wide[0]) : '?';
            }
            e->set(four("kchr"), four("TEXT"), {character});
            if (!wide.empty() && wide[0] < 0xF700) {
                std::vector<uint8_t> bytes(wide.size() * 2);
                std::memcpy(bytes.data(), wide.data(), bytes.size());
                e->set(four("kuni"), four("utxt"), std::move(bytes));
            }
            [[fallthrough]];
        }
        case 12:
            if (type == 12) e->cls = kKeyboard, e->kind = 4;
            e->set(four("kcod"), four("magn"), number(msg<uint16_t>(ns, "keyCode")));
            e->set(four("kmod"), four("magn"), number(flags));
            e->set(four("kbdt"), four("magn"), number(40));
            break;
        default: break;
    }
    return e;
}

// ---- nibs of Interface Builder 3 and before, in XML (objects.xib inside <name>.nib)
struct Node {
    std::string tag, text;
    std::map<std::string, std::string> has;
    std::vector<std::unique_ptr<Node>> inside;
    const Node* property(const char* name) const {
        for (const auto& n : inside) {
            if (const auto it = n->has.find("name"); it != n->has.end() && it->second == name) return n.get();
        }
        return nullptr;
    }
    std::string value(const char* name) const {
        const Node* const n = property(name);
        return n ? n->text : std::string();
    }
    std::string attribute(const char* name) const {
        const auto it = has.find(name);
        return it == has.end() ? std::string() : it->second;
    }
};
std::string plain_xml(const std::string& s) {
    static const std::pair<const char*, const char*> kNames[] = {{"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&amp;", "&"}};
    std::string out;
    for (size_t i = 0; i < s.size();) {
        if (s[i] != '&') {
            out += s[i++];
            continue;
        }
        const size_t end = s.find(';', i);
        bool known = false;
        for (const auto& [name, is] : kNames) {
            if (s.compare(i, std::strlen(name), name) != 0) continue;
            out += is;
            known = true;
        }
        if (!known && end != std::string::npos && i + 2 < s.size() && s[i + 1] == '#') {
            const bool hex = s[i + 2] == 'x';
            const auto c = static_cast<uint32_t>(std::strtoul(s.c_str() + i + (hex ? 3 : 2), nullptr, hex ? 16 : 10));
            if (c < 0x80) out += static_cast<char>(c);
            else if (c < 0x800) out += {static_cast<char>(0xC0 | c >> 6), static_cast<char>(0x80 | (c & 63))};
            else out += {static_cast<char>(0xE0 | c >> 12), static_cast<char>(0x80 | (c >> 6 & 63)), static_cast<char>(0x80 | (c & 63))};
            known = true;
        }
        if (known && end != std::string::npos) i = end + 1;
        else out += s[i++];
    }
    return out;
}
std::unique_ptr<Node> read_xml(const std::string& s) {
    auto top = std::make_unique<Node>();
    std::vector<Node*> open{top.get()};
    for (size_t i = 0; i < s.size();) {
        const size_t tag = s.find('<', i);
        if (tag == std::string::npos) break;
        if (open.size() > 1) open.back()->text += plain_xml(s.substr(i, tag - i));
        const size_t end = s.find('>', tag);
        if (end == std::string::npos) return nullptr;
        i = end + 1;
        if (s[tag + 1] == '?' || s[tag + 1] == '!') continue;
        if (s[tag + 1] == '/') {
            if (open.size() < 2) return nullptr;
            open.pop_back();
            continue;
        }
        auto node = std::make_unique<Node>();
        size_t at = tag + 1;
        while (at < end && !std::isspace(static_cast<unsigned char>(s[at])) && s[at] != '/') node->tag += s[at++];
        for (;;) {
            const size_t equals = s.find('=', at);
            if (equals == std::string::npos || equals > end || equals + 1 >= s.size()) break;
            const char quote = s[equals + 1];
            const size_t close = s.find(quote, equals + 2);
            if (close == std::string::npos || close > end) break;
            size_t from = at;
            while (from < equals && std::isspace(static_cast<unsigned char>(s[from]))) ++from;
            node->has[s.substr(from, equals - from)] = plain_xml(s.substr(equals + 2, close - equals - 2));
            at = close + 1;
        }
        Node* const made = node.get();
        open.back()->inside.push_back(std::move(node));
        if (open.size() > 200) return nullptr;
        if (s[end - 1] != '/') open.push_back(made);
    }
    return top;
}
struct Nib : objc::ObjcObject {
    std::unique_ptr<Node> root;
    std::map<std::string, const Node*> by_id;
    std::string name;
    void note(const Node* n) {
        if (const std::string id = n->attribute("id"); !id.empty()) by_id[id] = n;
        for (const auto& c : n->inside) note(c.get());
    }
    const Node* meant(const Node* n) const {  // what a <reference idRef="..."/> stands for
        if (!n || n->tag != "reference") return n;
        const auto it = by_id.find(n->attribute("idRef"));
        return it == by_id.end() ? nullptr : it->second;
    }
};
std::array<double, 4> four_numbers(const std::string& s) {
    std::array<double, 4> v{};
    std::istringstream in(s);
    for (double& x : v) in >> x;
    return v;
}
uint32_t code_of(const std::string& s) {
    char c[5] = "    ";
    for (size_t i = 0; i < 4 && i < s.size(); ++i) c[i] = s[i];
    return s.empty() ? 0 : four(c);
}

int32_t open_nib(void* bundle, const void* name, void** out) {
    constexpr int32_t kNoFile = -10960;  // kIBCarbonRuntimeCantFindNibFile
    if (!out) return kParamErr;
    *out = nullptr;
    const std::string called = cf_more::text_of(name), resources = cf_more::bundle_path(bundle) + "/Contents/Resources/";
    std::vector<std::string> folders{""};
    folders.insert(folders.end(), language_folders().begin(), language_folders().end());
    if (DIR* const d = ::opendir(resources.c_str())) {
        while (const dirent* x = ::readdir(d)) {
            const std::string n = x->d_name;
            if (n.ends_with(".lproj")) folders.push_back(n + "/");
        }
        ::closedir(d);
    }
    for (const std::string& folder : folders) {
        const std::string path = resources + folder + called + ".nib/objects.xib";
        vfs::ensure_file(path);
        std::ifstream f(path, std::ios::binary);
        if (!f) continue;
        std::stringstream text;
        text << f.rdbuf();
        auto root = read_xml(text.str());
        if (!root) continue;
        Nib* const nib = objc::make_object<Nib>(g_nib);
        nib->root = std::move(root);
        nib->name = called;
        nib->note(nib->root.get());
        MLR_LOGI(kTag, "Carbon nib '%s': %zu objects", called.c_str(), nib->by_id.size());
        *out = nib;
        return 0;
    }
    MLR_LOGW(kTag, "Carbon nib '%s' is not in %s in a form known here", called.c_str(), resources.c_str());
    return kNoFile;
}
void views_of_nib(const Nib* nib, const Node* from, View* into) {
    const Node* const list = from ? from->property("subviews") : nullptr;
    if (!list) return;
    for (const auto& listed : list->inside) {
        const Node* const n = nib->meant(listed.get());
        if (!n) continue;
        const std::string cls = n->attribute("class");
        const auto r = four_numbers(n->value("viewFrame"));
        View* const v = make_view(cls.ends_with("Button") && cls != "IBCarbonPopupButton" ? Look::kButton : cls == "IBCarbonStaticText" ? Look::kLabel : Look::kPlain,
                                  {r[0], r[1], r[2], r[3]});
        v->text = n->value("title");
        v->command = code_of(n->value("command"));
        v->is_default = n->value("buttonType") == "1";
        v->signature = code_of(n->value("controlSignature"));
        v->id = std::atoi(n->value("controlID").c_str());
        put_into(into, v);
        views_of_nib(nib, n, v);
    }
}
int32_t window_of_nib(Nib* nib, const void* name, void** out) {
    constexpr int32_t kNoObject = -10962, kNotThat = -10961;
    if (!nib || !out) return kParamErr;
    *out = nullptr;
    const std::string called = cf_more::text_of(name);
    const Node* window = nullptr;
    if (!nib->root->inside.empty()) {
        if (const Node* const names = nib->root->inside[0]->property("nameTable")) {
            for (size_t i = 0; i + 1 < names->inside.size(); i += 2) {
                if (names->inside[i]->text == called) window = nib->meant(names->inside[i + 1].get());
            }
        }
    }
    if (!window) return kNoObject;
    if (window->attribute("class") != "IBCarbonWindow") return kNotThat;
    const auto r = four_numbers(window->value("windowRect"));  // top, left, bottom, right
    const int16_t bounds[4] = {short_of(r[0]), short_of(r[1]), short_of(r[2]), short_of(r[3])};
    Window* const w = make_window(bounds, static_cast<uint32_t>(std::atoi(window->value("carbonWindowClass").c_str())), 1u << 19, true);
    w->title = window->value("title");
    views_of_nib(nib, nib->meant(window->property("rootControl")), w->content);
    MLR_LOGI(kTag, "Carbon nib '%s': the window '%s' (%s), %.0fx%.0f, %zu controls", nib->name.c_str(), called.c_str(), w->title.c_str(), w->width(),
             w->height(), w->content->children.size());
    *out = w;
    return 0;
}

// ---- text of a file, shown by a text view
int32_t text_from_url(View* v, const void* url) {
    if (!v || !url) return kParamErr;
    objc::AutoreleasePoolScope pool;
    void* const data = msg(objc::lookup_class("NSData"), "dataWithContentsOfFile:", url);
    if (!data || !msg<uint64_t>(data, "length")) return -43;  // fnfErr
    void* const text = msg(msg(objc::lookup_class("NSAttributedString"), "alloc"), "initWithRTF:documentAttributes:", data, static_cast<void*>(nullptr));
    if (text) v->text = cf_more::text_of(msg(text, "string"));
    if (v->text.empty()) v->text.assign(static_cast<const char*>(msg<const void*>(data, "bytes")), msg<uint64_t>(data, "length"));
    drop(text);
    view_changed(v);
    return 0;
}

struct Identity {  // HIViewID, ControlID
    uint32_t signature;
    int32_t id;
};
struct Rgb {
    uint16_t r, g, b;
};
const Identity g_content_id{kWindowClass, 1};
constexpr int32_t kNoControl = -30584;  // errUnknownControl

void register_windows(auto& reg) {
    const char* const lib = "Carbon";
    for (const char* name : {"_NewCWindow", "_NewWindow"}) {
        reg(lib, name, +[](void*, const int16_t* bounds, const uint8_t* title, uint8_t visible, int16_t, void*, uint8_t, int64_t reference) -> void* {
            Window* const w = make_window(bounds, 6, 0, false);
            if (title) w->title.assign(reinterpret_cast<const char*>(title) + 1, title[0]);
            w->reference = reference;
            if (visible) show(w);
            return w;
        });
    }
    reg(lib, "_CreateNewWindow", +[](uint32_t cls, uint32_t attributes, const int16_t* bounds, void** out) -> int32_t {
        if (!out) return kParamErr;
        *out = make_window(bounds, cls, attributes, (attributes >> 19 & 1) != 0);  // kWindowCompositingAttribute
        return 0;
    });
    reg(lib, "_HIWindowCreate", +[](uint32_t cls, const int32_t* attributes, const void*, uint32_t, const NSRectD* bounds, void** out) -> int32_t {
        if (!out || !bounds) return kParamErr;
        const int16_t r[4] = {short_of(bounds->y), short_of(bounds->x), short_of(bounds->y + bounds->h), short_of(bounds->x + bounds->w)};
        uint32_t flags = 1u << 19;
        for (int i = 0; attributes && attributes[i] && i < 64; ++i) {
            if (attributes[i] > 0 && attributes[i] <= 32) flags |= 1u << (attributes[i] - 1);  // kHIWindowBit...
        }
        *out = make_window(r, cls, flags, true);
        return 0;
    });
    reg(lib, "_CreateNibReferenceWithCFBundle", &open_nib);
    reg(lib, "_CreateNibReference", +[](const void* name, void** out) -> int32_t { return open_nib(nullptr, name, out); });
    reg(lib, "_DisposeNibReference", +[](void* nib) { drop(nib); });
    reg(lib, "_CreateWindowFromNib", &window_of_nib);

    for (const char* name : {"_GetWindowPort", "_GetWindowFromPort"}) reg(lib, name, +[](void* w) -> void* { return w; });
    reg(lib, "_GetWindowBounds", +[](Window* w, uint16_t region, int16_t* r) -> int32_t {
        if (!r) return kParamErr;
        window_rect(is_window(w) ? w : nullptr, r);
        if (region == 0) r[2] = r[0];  // kWindowTitleBarRgn: there is no title bar
        return 0;
    });
    for (const char* name : {"_GetPortBounds", "_GetWindowPortBounds"}) {
        reg(lib, name, +[](Window* w, int16_t* r) -> void* {
            window_rect(is_window(w) ? w : nullptr, r);
            if (r) r[2] = static_cast<int16_t>(r[2] - r[0]), r[3] = static_cast<int16_t>(r[3] - r[1]), r[0] = r[1] = 0;
            return r;
        });
    }
    reg(lib, "_SetWindowBounds", +[](Window* w, uint16_t, const int16_t* r) -> int32_t { return r ? set_bounds(w, r[0], r[1], r[2], r[3]) : kParamErr; });
    reg(lib, "_MoveWindow", +[](Window* w, int16_t h, int16_t v, uint8_t front) {
        if (!is_window(w)) return;
        set_bounds(w, v, h, v + w->bottom - w->top, h + w->right - w->left);
        if (front) show(w);
    });
    reg(lib, "_SizeWindow", +[](Window* w, int16_t width, int16_t height, uint8_t) {
        if (is_window(w)) set_bounds(w, w->top, w->left, w->top + height, w->left + width);
    });
    reg(lib, "_RepositionWindow", +[](Window* w, void*, uint32_t) -> int32_t {  // in the middle of the screen, whatever is asked for
        if (!is_window(w)) return kParamErr;
        const int top = std::max(0, static_cast<int>(screen().h - w->height()) / 2), left = std::max(0, static_cast<int>(screen().w - w->width()) / 2);
        return set_bounds(w, top, left, top + w->bottom - w->top, left + w->right - w->left);
    });
    reg(lib, "_HIWindowGetGreatestAreaDisplay", +[](void*, uint16_t, uint32_t, uint32_t* display, NSRectD* bounds) -> int32_t {
        if (display) *display = main_display();
        if (bounds) *bounds = screen();
        return 0;
    });
    reg(lib, "_DisposeWindow", &dispose);
    reg(lib, "_ReleaseWindow", +[](Window* w) -> int32_t {
        if (is_window(w) && msg<uint64_t>(w, "retainCount") <= 1) dispose(w);
        else drop(w);
        return 0;
    });
    reg(lib, "_RetainWindow", +[](void* w) -> int32_t { return cf_more::kept(w) ? 0 : kParamErr; });
    reg(lib, "_ShowWindow", &show);
    reg(lib, "_HideWindow", &hide);
    for (const char* name : {"_SelectWindow", "_BringToFront"}) {
        reg(lib, name, +[](Window* w) {
            if (!is_window(w)) return;
            to_front(w);
            if (w->visible && w->gets_active) activate(w);
        });
    }
    reg(lib, "_SendBehind", +[](Window* w, Window* behind) {
        if (!is_window(w) || w == behind) return;
        g_windows.erase(std::remove(g_windows.begin(), g_windows.end(), w), g_windows.end());
        const auto at = std::find(g_windows.begin(), g_windows.end(), behind);
        g_windows.insert(at == g_windows.end() ? at : at + 1, w);
        if (Window* const front = next_active(); front && g_active == w) activate(front);
    });
    reg(lib, "_ActivateWindow", +[](Window* w, uint8_t on) -> int32_t {
        if (!is_window(w)) return kParamErr;
        if (on) activate(w);
        else if (g_active == w) activate(nullptr);
        return 0;
    });
    reg(lib, "_SetUserFocusWindow", +[](Window* w) -> int32_t {
        if (is_window(w)) activate(w);
        return 0;
    });
    reg(lib, "_GetUserFocusWindow", +[]() -> void* { return g_active; });
    for (const char* name : {"_FrontNonFloatingWindow", "_FrontWindow", "_ActiveNonFloatingWindow"}) reg(lib, name, +[]() -> void* { return front_window(); });
    reg(lib, "_GetNextWindow", +[](void* w) -> void* {
        const auto at = std::find(g_windows.begin(), g_windows.end(), w);
        return at == g_windows.end() || at + 1 == g_windows.end() ? nullptr : *(at + 1);
    });
    reg(lib, "_IsWindowVisible", +[](Window* w) -> uint8_t { return is_window(w) && w->visible; });
    reg(lib, "_IsWindowActive", +[](Window* w) -> uint8_t { return w && g_active == w; });
    reg(lib, "_IsValidWindowPtr", +[](void* w) -> uint8_t { return is_window(w); });
    reg(lib, "_SetWindowTitleWithCFString", +[](Window* w, const void* title) -> int32_t {
        if (!is_window(w)) return kParamErr;
        w->title = cf_more::text_of(title);
        w->form_old = true;
        return 0;
    });
    reg(lib, "_CopyWindowTitleAsCFString", +[](Window* w, void** out) -> int32_t {
        if (!is_window(w) || !out) return kParamErr;
        *out = cf_make_string(w->title);
        return 0;
    });
    reg(lib, "_GetWindowAttributes", +[](Window* w, uint32_t* out) -> int32_t {
        if (!is_window(w) || !out) return kParamErr;
        *out = w->attributes;
        return 0;
    });
    reg(lib, "_ChangeWindowAttributes", +[](Window* w, uint32_t set, uint32_t clear) -> int32_t {
        if (is_window(w)) w->attributes = (w->attributes | set) & ~clear;
        return 0;
    });
    reg(lib, "_GetWindowClass", +[](Window* w, uint32_t* out) -> int32_t {
        if (!is_window(w) || !out) return kParamErr;
        *out = w->cls;
        return 0;
    });
    reg(lib, "_SetWindowProperty", +[](Window* w, uint32_t creator, uint32_t tag, uint64_t size, const uint8_t* data) -> int32_t {
        if (!is_window(w) || (size && !data)) return kParamErr;
        w->properties[{creator, tag}].assign(data, data + size);
        return 0;
    });
    reg(lib, "_GetWindowProperty", +[](Window* w, uint32_t creator, uint32_t tag, uint64_t room, uint64_t* size, void* to) -> int32_t {
        if (!is_window(w)) return kParamErr;
        const auto at = w->properties.find({creator, tag});
        if (at == w->properties.end()) return -5604;  // errWindowPropertyNotFound
        if (size) *size = at->second.size();
        if (to) std::memcpy(to, at->second.data(), std::min<size_t>(room, at->second.size()));
        return 0;
    });
    reg(lib, "_RemoveWindowProperty", +[](Window* w, uint32_t creator, uint32_t tag) -> int32_t {
        return is_window(w) && w->properties.erase({creator, tag}) ? 0 : -5604;
    });
    reg(lib, "_SetWRefCon", +[](Window* w, int64_t v) {
        if (is_window(w)) w->reference = v;
    });
    reg(lib, "_GetWRefCon", +[](Window* w) -> int64_t { return is_window(w) ? w->reference : 0; });
    reg(lib, "_SetWindowModified", +[](Window* w, uint8_t v) -> int32_t {
        if (is_window(w)) w->modified = v != 0;
        return 0;
    });
    reg(lib, "_SetWindowActivationScope", +[](Window* w, uint32_t scope) -> int32_t {
        if (!is_window(w)) return kParamErr;
        w->gets_active = scope != 0;  // kWindowActivationScopeNone
        return 0;
    });
    reg(lib, "_GetWindowActivationScope", +[](Window* w, uint32_t* scope) -> int32_t {
        if (!is_window(w) || !scope) return kParamErr;
        *scope = w->gets_active ? 2 : 0;  // kWindowActivationScopeAll
        return 0;
    });
    for (const char* name : {"_SetWindowContentColor", "_SetWindowProxyCreatorAndType", "_InvalWindowRect", "_ValidWindowRect",
                             "_SetThemeWindowBackground", "_SetWindowGroup", "_SetWindowLevel", "_CollapseWindow"}) {
        reg(lib, name, +[](void*, uint32_t) -> int32_t { return 0; });
    }
    for (const char* name : {"_BeginUpdate", "_EndUpdate"}) reg(lib, name, +[](void*) {});
    reg(lib, "_IsWindowCollapsed", +[](void*) -> uint8_t { return 0; });
}

void register_views(auto& reg) {
    const char* const lib = "Carbon";
    g_resolver->register_host_library_symbol(lib, "_kHIViewWindowContentID", const_cast<Identity*>(&g_content_id));
    reg(lib, "_HIViewGetRoot", +[](Window* w) -> void* { return is_window(w) ? w->root : nullptr; });
    reg(lib, "_GetRootControl", +[](Window* w, void** out) -> int32_t {
        if (!is_window(w) || !out) return kParamErr;
        *out = w->content;
        return 0;
    });
    reg(lib, "_HIViewFindByID", +[](View* from, Identity id, void** out) -> int32_t {
        if (!out) return kParamErr;
        *out = find_view(from, id.signature, id.id);
        return *out ? 0 : kNoControl;
    });
    reg(lib, "_GetControlByID", +[](Window* w, const Identity* id, void** out) -> int32_t {
        if (!is_window(w) || !id || !out) return kParamErr;
        *out = find_view(w->root, id->signature, id->id);
        return *out ? 0 : kNoControl;
    });
    reg(lib, "_HIViewSetID", +[](View* v, Identity id) -> int32_t {
        if (!v) return kParamErr;
        v->signature = id.signature;
        v->id = id.id;
        return 0;
    });
    reg(lib, "_SetControlID", +[](View* v, const Identity* id) -> int32_t {
        if (!v || !id) return kParamErr;
        v->signature = id->signature;
        v->id = id->id;
        return 0;
    });
    for (const char* name : {"_HIViewGetID", "_GetControlID"}) {
        reg(lib, name, +[](View* v, Identity* id) -> int32_t {
            if (!v || !id) return kParamErr;
            *id = {v->signature, v->id};
            return 0;
        });
    }
    reg(lib, "_HIViewAddSubview", &put_into);
    reg(lib, "_HIViewRemoveFromSuperview", +[](View* v) -> int32_t {
        if (!v) return kParamErr;
        take_out(v);
        return 0;
    });
    reg(lib, "_HIViewGetSuperview", +[](View* v) -> void* { return v ? v->parent : nullptr; });
    reg(lib, "_HIViewGetFirstSubview", +[](View* v) -> void* { return v && !v->children.empty() ? v->children.back() : nullptr; });
    for (const char* name : {"_HIViewGetWindow", "_GetControlOwner"}) reg(lib, name, +[](View* v) -> void* { return v ? v->window : nullptr; });
    reg(lib, "_HIViewGetFrame", +[](View* v, NSRectD* out) -> int32_t {
        if (!v || !out) return kParamErr;
        *out = v->frame;
        return 0;
    });
    reg(lib, "_HIViewGetBounds", +[](View* v, NSRectD* out) -> int32_t {
        if (!v || !out) return kParamErr;
        *out = {0, 0, v->frame.w, v->frame.h};
        return 0;
    });
    reg(lib, "_HIViewSetFrame", +[](View* v, const NSRectD* to) -> int32_t {
        if (!v || !to) return kParamErr;
        set_frame(v, *to);
        return 0;
    });
    reg(lib, "_GetControlBounds", +[](View* v, int16_t* r) -> void* {  // in the window
        if (!v || !r) return r;
        double x = 0, y = 0;
        for (const View* p = v; p; p = p->parent) x += p->frame.x, y += p->frame.y;
        store_rect(r, static_cast<int>(y), static_cast<int>(x), static_cast<int>(y + v->frame.h), static_cast<int>(x + v->frame.w));
        return r;
    });
    reg(lib, "_HIViewSetBoundsOrigin", +[](void*, double, double) -> int32_t { return 0; });
    for (const char* name : {"_HIViewSetNeedsDisplay", "_HIViewSetNeedsDisplayInRect", "_HIViewSetDrawingEnabled"}) {
        reg(lib, name, +[](void*, uint8_t) -> int32_t { return 0; });
    }
    reg(lib, "_HIViewSetVisible", +[](View* v, uint8_t on) -> int32_t {
        if (!v) return kParamErr;
        v->visible = on != 0;
        view_changed(v);
        return 0;
    });
    reg(lib, "_HIViewIsVisible", +[](View* v) -> uint8_t { return v && v->visible; });
    reg(lib, "_HIViewSetEnabled", +[](View* v, uint8_t on) -> int32_t {
        if (!v) return kParamErr;
        v->enabled = on != 0;
        view_changed(v);
        return 0;
    });
    reg(lib, "_HIViewIsEnabled", +[](View* v, uint8_t* really) -> uint8_t {
        if (really) *really = v && v->enabled;
        return v && v->enabled;
    });
    static void (*const s_say)(View*, int) = +[](View* v, int what) {
        if (!v) return;
        (what < 2 ? v->visible : v->enabled) = (what & 1) != 0;
        view_changed(v);
    };
    reg(lib, "_HideControl", +[](View* v) { s_say(v, 0); });
    reg(lib, "_ShowControl", +[](View* v) { s_say(v, 1); });
    for (const char* name : {"_DisableControl", "_DeactivateControl"}) {
        reg(lib, name, +[](View* v) -> int32_t {
            s_say(v, 2);
            return 0;
        });
    }
    for (const char* name : {"_EnableControl", "_ActivateControl"}) {
        reg(lib, name, +[](View* v) -> int32_t {
            s_say(v, 3);
            return 0;
        });
    }
    reg(lib, "_SetControlTitleWithCFString", +[](View* v, const void* text) -> int32_t {
        if (!v) return kParamErr;
        v->text = cf_more::text_of(text);
        view_changed(v);
        return 0;
    });
    reg(lib, "_SetControlData", +[](View* v, int16_t, uint32_t tag, uint64_t size, const uint8_t* data) -> int32_t {
        if (!v || !data) return kParamErr;
        if (tag == four("cfst")) {  // kControlStaticTextCFStringTag: the address of a string
            if (size < word()) return kParamErr;
            v->text = cf_more::text_of(address_in(std::vector<uint8_t>(data, data + size)));
        } else if (tag == four("text")) {
            v->text.assign(reinterpret_cast<const char*>(data), size);
        } else {
            return 0;
        }
        view_changed(v);
        return 0;
    });
    // HILayoutInfo: kept as it is; its sides say what follows the parent's size (set_frame)
    static size_t (*const s_layout_size)() = +[]() -> size_t { return 4 + 8 * (2 * word() + 2); };  // four sides, two scales, two places
    reg(lib, "_HIViewGetLayoutInfo", +[](View* v, uint8_t* out) -> int32_t {
        if (!v || !out) return kParamErr;
        const size_t most = s_layout_size();
        std::memset(out + 4, 0, most - 4);  // the version is the caller's
        if (v->layout.size() > 4) std::memcpy(out + 4, v->layout.data() + 4, std::min(most, v->layout.size()) - 4);
        return 0;
    });
    reg(lib, "_HIViewSetLayoutInfo", +[](View* v, const uint8_t* in) -> int32_t {
        if (!v || !in) return kParamErr;
        v->layout.assign(in, in + s_layout_size());
        return 0;
    });

    reg(lib, "_HICocoaViewCreate", +[](void* cocoa, uint32_t, void** out) -> int32_t {
        if (!out) return kParamErr;
        View* const v = make_view(Look::kCocoa);
        v->cocoa = cf_more::kept(cocoa);
        if (cocoa) v->frame = msg<NSRectD>(cocoa, "frame");
        *out = v;
        return 0;
    });
    reg(lib, "_HICocoaViewSetView", +[](View* v, void* cocoa) -> int32_t {
        if (!v) return kParamErr;
        drop(std::exchange(v->cocoa, cf_more::kept(cocoa)));
        place_cocoa(v);
        return 0;
    });
    reg(lib, "_HICocoaViewGetView", +[](View* v) -> void* { return v ? v->cocoa : nullptr; });
    reg(lib, "_HIScrollViewCreate", +[](uint32_t, void** out) -> int32_t {
        if (!out) return kParamErr;
        *out = make_view(Look::kScroll);
        return 0;
    });
    reg(lib, "_HITextViewCreate", +[](const NSRectD* frame, uint32_t, uint32_t, void** out) -> int32_t {
        if (!out) return kParamErr;
        *out = make_view(Look::kText, frame ? *frame : NSRectD{});
        return 0;
    });
    reg(lib, "_HITextViewGetTXNObject", +[](void* v) -> void* { return v; });
    reg(lib, "_TXNSetDataFromCFURLRef", +[](View* v, const void* url, uint32_t, uint32_t) -> int32_t { return text_from_url(v, url); });

    reg(lib, "_HIObjectRegisterSubclass", +[](const void* name, const void* base, uint32_t, HandlerFn fn, uint64_t count, const uint32_t* kinds, void* data,
                                              void** out) -> int32_t {
        if (!name || !fn || (count && !kinds)) return kParamErr;
        const std::string called = cf_more::text_of(name);
        if (g_object_classes.count(called)) return -22080;  // hiObjectClassExistsErr
        ObjectClass* const c = objc::make_object<ObjectClass>(g_object_class);
        c->name = called;
        if (const auto b = g_object_classes.find(cf_more::text_of(base)); b != g_object_classes.end()) c->base = b->second;
        c->fn = fn;
        for (uint64_t i = 0; i < count; ++i) c->kinds.push_back({kinds[2 * i], kinds[2 * i + 1]});
        c->data = data;
        g_object_classes[called] = c;
        if (out) *out = c;
        return 0;
    });
    reg(lib, "_HIObjectCreate", &create_object);
    static bool (*const s_is)(const View*, const void*) = +[](const View* v, const void* name) -> bool {
        if (!v || !name || objc::object_class(v) != g_view) return false;
        const std::string asked = cf_more::text_of(name);
        for (const ObjectClass* c = v->cls; c; c = c->base) {
            if (c->name == asked) return true;
        }
        return asked == "com.apple.hiview" || asked == "com.apple.hiobject";
    };
    reg(lib, "_HIObjectDynamicCast", +[](View* v, const void* name) -> void* { return s_is(v, name) ? v->instance : nullptr; });
    reg(lib, "_HIObjectIsOfClass", +[](View* v, const void* name) -> uint8_t { return s_is(v, name); });

    // commands a program sends itself
    reg(lib, "_ProcessHICommand", +[](const uint8_t* command) -> int32_t {
        if (!command) return kParamErr;
        Own<Event> e(make_event(kCommandClass, 1));
        e->set(kDirect, four("hcmd"), std::vector<uint8_t>(command, command + 8 + word() + 2));
        return send(e.p, g_focus);
    });
}

// Message boxes: their text goes to the log and the default button answers.
void register_alerts(auto& reg) {
    const char* const lib = "Carbon";
    reg(lib, "_GetStandardAlertDefaultParams", +[](uint8_t* p, uint32_t version) -> int32_t {  // AlertStdCFStringAlertParamRec, packed to two bytes
        if (!p) return kParamErr;
        std::memset(p, 0, 6 + 3 * word() + 10);
        std::memcpy(p, &version, 4);
        std::memset(p + 6, 0xff, word());  // kAlertDefaultOKText
        const int16_t ok = 1;
        std::memcpy(p + 6 + 3 * word(), &ok, 2);
        return 0;
    });
    reg(lib, "_CreateStandardAlert", +[](int16_t, const void* title, const void* text, const void*, void** out) -> int32_t {
        if (!out) return kParamErr;
        old_mac::alert("CreateStandardAlert", title, text);
        *out = make_opaque();
        return 0;
    });
    reg(lib, "_RunStandardAlert", +[](void* alert, void*, int16_t* hit) -> int32_t {
        if (hit) *hit = 1;  // kAlertStdAlertOKButton
        drop(alert);
        return 0;
    });
    // A message box has no window of its own here: null, which every function of windows takes.
    reg(lib, "_GetDialogWindow", +[](void*) -> void* { return nullptr; });
    reg(lib, "_AutoSizeDialog", +[](void*) -> int32_t { return 0; });
    reg(lib, "_StandardAlert", +[](int16_t, const uint8_t* title, const uint8_t* text, const void*, int16_t* hit) -> int32_t {
        const auto said = [](const uint8_t* s) { return s ? std::string(reinterpret_cast<const char*>(s) + 1, s[0]) : std::string(); };
        MLR_LOGW(kTag, "StandardAlert: '%s' | '%s' -> the default button", said(title).c_str(), said(text).c_str());
        if (hit) *hit = 1;
        return 0;
    });
}

// Aspyr's window before the game (AspyrGameGuide.framework: news, options and "Play", drawn by WebKit). The program hands
// itself over to it and goes on when it returns. What "Play" does is done at once; its options are in the program's preferences.
void show_game_guide(void* delegate) {
    objc::AutoreleasePoolScope pool;
    MLR_LOGI(kTag, "Aspyr's guide before the game is left out: as if \"Play\" had been pressed");
    void* const store = msg(objc::lookup_class("NSUserDefaults"), "standardUserDefaults");
    void* const settings = msg(info_dictionary(), "objectForKey:", framework_string_constant("GameGuide"));
    if (store && settings) {
        void* const key = msg(settings, "objectForKey:", framework_string_constant("PreferenceWindowedKey"));
        void* const full = msg(settings, "objectForKey:", framework_string_constant("FullScreenValue"));
        if (key && full && !msg(store, "objectForKey:", key)) {
            msg<void>(store, "setObject:forKey:", full, key);
            msg<bool>(store, "synchronize");
        }
    }
    const auto knows = [delegate](const char* selector) {
        return delegate && msg<bool>(delegate, "respondsToSelector:", static_cast<const void*>(objc::register_selector(selector)));
    };
    if (knows("willShowGameGuide:")) msg<void>(delegate, "willShowGameGuide:", static_cast<void*>(nullptr));
    if (knows("canLaunchFromGameGuide:") && !msg<bool>(delegate, "canLaunchFromGameGuide:", static_cast<void*>(nullptr))) {
        MLR_LOGW(kTag, "Aspyr's guide: the game says it cannot start now");
    }
}

void register_neighbours(auto& reg) {
    const char* const lib = "Carbon";
    const char* const cg = "CoreGraphics";
    const char* const cf = "CoreFoundation";
    reg("AspyrGameGuide", "_ShowAspyrGameGuide", &show_game_guide);

    static uint32_t (*const s_buttons)() = +[]() -> uint32_t {
        return static_cast<uint32_t>(msg<uint64_t>(objc::lookup_class("NSEvent"), "pressedMouseButtons"));
    };
    for (const char* name : {"_GetCurrentButtonState", "_GetCurrentEventButtonState"}) reg(lib, name, +[]() -> uint32_t { return s_buttons(); });
    reg(lib, "_Button", +[]() -> uint8_t { return (s_buttons() & 1) != 0; });
    reg(lib, "_GetCurrentEventKeyModifiers", +[]() -> uint32_t {
        return modifiers_of(msg<uint64_t>(objc::lookup_class("NSEvent"), "modifierFlags"));
    });
    static cf_more::Point (*const s_mouse)() = +[]() -> cf_more::Point {
        cf_more::Point at{0, 0};
        cf_more::mouse_position(0, nullptr, &at);
        return on_picture(at);
    };
    reg(lib, "_HIGetMousePosition", +[](uint32_t space, void* object, cf_more::Point* out) -> int32_t {
        if (!out) return kParamErr;
        *out = s_mouse();
        if (space == 3 && is_window(object)) {  // kHICoordSpaceWindow
            const auto* const w = static_cast<Window*>(object);
            out->x -= w->left, out->y -= w->top;
        }
        return 0;
    });
    for (const char* name : {"_GetGlobalMouse", "_GetMouse"}) {
        reg(lib, name, +[](int16_t* point) {  // v, h
            if (!point) return;
            const cf_more::Point at = s_mouse();
            point[0] = short_of(std::floor(at.y)), point[1] = short_of(std::floor(at.x));
        });
    }
    for (const char* name : {"_LMGetKeyThresh", "_LMGetKeyRepThresh"}) {  // sixtieths of a second until a key repeats, and between
        reg(lib, name, name[8] == 'K' && name[11] == 'T' ? +[]() -> int16_t { return 24; } : +[]() -> int16_t { return 5; });
    }
    reg("ApplicationServices", "_SetRect", +[](int16_t* r, int16_t left, int16_t top, int16_t right, int16_t bottom) { store_rect(r, top, left, bottom, right); });
    reg("ApplicationServices", "_NewGWorld", +[](void** out, int16_t, const void*, void*, void*, uint32_t) -> int32_t {
        if (out) *out = nullptr;
        return -108;  // memFullErr: QuickDraw draws nothing here
    });

    // QuickTime is there, as on every Mac of its time, and opens no file.
    const char* const qt = "QuickTime";
    for (const char* name : {"_EnterMovies", "_ExitMovies"}) reg(qt, name, +[]() -> int16_t { return 0; });
    reg(qt, "_GetMoviesError", +[]() -> int32_t { return 0; });
    constexpr int16_t kNoMovie = -2048;  // noMovieFound
    reg(qt, "_OpenMovieFile", +[](const void*, int16_t* file, int8_t) -> int32_t {
        if (file) *file = 0;
        return kNoMovie;
    });
    reg(qt, "_NewMovieFromProperties", +[](uint32_t, void*, uint32_t, void*, void** movie) -> int32_t {
        if (movie) *movie = nullptr;
        return kNoMovie;
    });
    for (const char* name : {"_NewMovieFromFile", "_NewMovieFromDataRef", "_NewMovieFromDataFork", "_NewMovieFromDataFork64"}) {
        reg(qt, name, +[](void** movie) -> int16_t {
            if (movie) *movie = nullptr;
            return kNoMovie;
        });
    }
    reg(qt, "_QTNewDataReferenceFromFSRef", +[](const void*, uint32_t, void** data, uint32_t* kind) -> int32_t {
        if (data) *data = nullptr;
        if (kind) *kind = 0;
        return kNoMovie;
    });

    reg(cg, "_CGRectOffset", +[](NSRectD r, double x, double y) -> NSRectD { return {r.x + x, r.y + y, r.w, r.h}; });
    reg(cg, "_CGRectUnion", +[](NSRectD a, NSRectD b) -> NSRectD {
        const double x = std::min(a.x, b.x), y = std::min(a.y, b.y);
        return {x, y, std::max(a.x + a.w, b.x + b.w) - x, std::max(a.y + a.h, b.y + b.h) - y};
    });
    reg(cg, "_CGRectContainsRect", +[](NSRectD a, NSRectD b) -> bool {
        return b.x >= a.x && b.y >= a.y && b.x + b.w <= a.x + a.w && b.y + b.h <= a.y + a.h;
    });
    struct Transform {
        double a, b, c, d, x, y;
    };
    reg(cg, "_CGAffineTransformScale", +[](Transform t, double sx, double sy) -> Transform { return {t.a * sx, t.b * sx, t.c * sy, t.d * sy, t.x, t.y}; });
    reg(cg, "_CGGetDisplaysWithOpenGLDisplayMask", +[](uint32_t mask, uint32_t most, uint32_t* displays, uint32_t* count) -> int32_t {
        const bool ours = (mask & 1) != 0;
        if (displays && most && ours) displays[0] = main_display();
        if (count) *count = ours;
        return 0;
    });

    reg(cf, "_CFBundleGetDevelopmentRegion", +[](void*) -> void* { return msg(info_dictionary(), "objectForKey:", framework_string_constant("CFBundleDevelopmentRegion")); });
    reg(cf, "_CFBundleGetPackageInfo", +[](void*, uint32_t* type, uint32_t* creator) {
        const auto code = [](const char* key, uint32_t otherwise) {
            const std::string s = cf_info_string(info_dictionary(), key);
            return s.size() == 4 ? code_of(s) : otherwise;
        };
        if (type) *type = code("CFBundlePackageType", four("APPL"));
        if (creator) *creator = code("CFBundleSignature", four("????"));
    });
    reg(cf, "_CFArrayGetFirstIndexOfValue", +[](const void* array, cf_more::Range within, const void* value) -> long {
        if (!array) return -1;
        for (long i = within.at; i < within.at + within.length; ++i) {
            void* const o = msg(array, "objectAtIndex:", static_cast<uint64_t>(i));
            if (o == value || (o && value && msg<bool>(o, "isEqual:", value))) return i;
        }
        return -1;
    });
    reg(cf, "_CFStringTrimWhitespace", +[](void* s) {
        if (!s) return;
        const std::string text = cf_more::text_of(s);
        const size_t from = text.find_first_not_of(" \t\r\n"), to = text.find_last_not_of(" \t\r\n");
        drop_text(s, "setString:", from == std::string::npos ? "" : text.substr(from, to - from + 1));
    });
    reg(cf, "_CFStringCreateWithPascalString", +[](void*, const uint8_t* s, uint32_t encoding) -> void* {
        static const auto s_make = reinterpret_cast<void* (*)(void*, const uint8_t*, long, uint32_t, uint8_t)>(
            g_resolver->find("CoreFoundation", "_CFStringCreateWithBytes"));
        return s && s_make ? s_make(nullptr, s + 1, s[0], encoding, 0) : nullptr;
    });
    reg("IOKit", "_IORegistryEntryGetChildEntry", +[](uint32_t, const char*, uint32_t* child) -> int32_t {
        if (child) *child = 0;
        return static_cast<int32_t>(0xE00002C0);  // kIOReturnNoDevice
    });
    reg("libSystem.B.dylib", "_pthread_testcancel", +[]() {});

    // ProcessInfoRec, packed to two bytes: the name goes where the caller points
    reg("ApplicationServices", "_GetProcessInformation", +[](const uint32_t* process, uint8_t* out) -> int32_t {
        if (!process || !out) return kParamErr;
        const size_t p = word();
        std::vector<uint8_t> name_at(out + 4, out + 4 + p);
        if (auto* const name = static_cast<uint8_t*>(address_in(name_at))) {
            const std::string text = app_executable_name().substr(0, 31);
            name[0] = static_cast<uint8_t>(text.size());
            std::memcpy(name + 1, text.data(), text.size());
        }
        const std::string sign = cf_info_string(info_dictionary(), "CFBundleSignature");
        const auto put = [out](size_t at, uint32_t v) { std::memcpy(out + at, &v, 4); };
        put(4 + p, process[0]), put(8 + p, process[1]);
        put(12 + p, four("APPL")), put(16 + p, sign.size() == 4 ? code_of(sign) : four("????"));
        put(20 + p, 0x58e0);  // it is 32-bit clean, can be in the background, takes high level events
        std::memset(out + 24 + p, 0, p);
        for (size_t i = 0; i < 6; ++i) put(24 + 2 * p + 4 * i, 0);
        return 0;
    });
}

void register_all(loader::SymbolResolver& resolver) {
    objc::ObjcClass* const object = objc::lookup_class("NSObject");
    g_event = objc::register_class("__CarbonEvent", object, sizeof(Event));
    g_handler = objc::register_class("__CarbonHandler", object, sizeof(Handler));
    g_view = objc::register_class("__CarbonView", object, sizeof(View));
    g_window = objc::register_class("__CarbonWindow", object, sizeof(Window));
    g_object_class = objc::register_class("__CarbonObjectClass", object, sizeof(ObjectClass));
    g_nib = objc::register_class("__CarbonNib", object, sizeof(Nib));
    objc::ObjcClass* const target = objc::register_class("__CarbonTarget", object, sizeof(Target));
    for (Target** t : {&g_application, &g_dispatcher, &g_focus}) *t = objc::make_object<Target>(target);
    objc::ObjcClass* const form = objc::register_class("__CarbonForm", object, sizeof(objc::ObjcObject));
    objc::register_class_method(form, "shared", x86::host_fn(+[](objc::ObjcClass* c, objc::SEL) -> void* {
        static objc::ObjcObject* const s_one = objc::alloc_object(c, sizeof(objc::ObjcObject));
        return s_one;
    }));
    objc::register_method(form, "carbonPress:", x86::host_fn(+[](void*, objc::SEL, void* button) {
        if (const auto it = g_pressed.find(button); it != g_pressed.end()) press(it->second);
    }));
    auto reg = [&](const char* lib, const char* name, auto fn) {
        resolver.register_host_library_symbol(lib, name, ::machlator::x86::host_fn(fn));
    };
    register_events(reg);
    register_windows(reg);
    register_views(reg);
    register_alerts(reg);
    register_neighbours(reg);
}

}  // namespace carbon
}  // namespace
