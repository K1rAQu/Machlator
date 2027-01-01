// Carbon's events for programs that live on them (Aspyr's layer under BioShock Infinite, 2027-01-01): events with parameters,
// targets with handlers, the queue and the loops over it. Part of darwin_compat_shims.cpp, after core_foundation_more.inl;
// the windows and views that are such targets are in carbon_windows.inl.
//
// What the player does arrives as NSEvents. They become Carbon's here when the program asks for its next event. An event no
// handler takes goes on to -[NSApplication sendEvent:] as long as the program has no window of Carbon's: that is how a
// Cocoa program turns Carbon's loop (Sleeping Dogs).

namespace {
namespace carbon {

constexpr uint32_t four(const char (&s)[5]) {
    return static_cast<uint32_t>(static_cast<uint8_t>(s[0])) << 24 | static_cast<uint32_t>(static_cast<uint8_t>(s[1])) << 16 |
           static_cast<uint32_t>(static_cast<uint8_t>(s[2])) << 8 | static_cast<uint8_t>(s[3]);
}
constexpr uint32_t kMouse = four("mous"), kKeyboard = four("keyb"), kWindowClass = four("wind"), kCommandClass = four("cmds"),
                   kControlClass = four("cntl"), kObjectClass = four("hiob"), kOther = four("cgs ");
constexpr uint32_t kDirect = four("----");
constexpr int32_t kParamErr = -50, kNotHandled = -9874, kTimedOut = -9875, kNoParameter = -9870, kQuitLoop = -9876;

// ---- what the program keeps in memory: an address has four bytes in a 32-bit one, a CGFloat as well
bool small() { return x86::g_guest.load(std::memory_order_relaxed) == x86::Guest::kIntel32; }
size_t word() { return small() ? 4 : 8; }
std::vector<uint8_t> address_bytes(const void* p) {
    std::vector<uint8_t> out(word());
    if (small()) {
        const uint32_t at = x86::address32(p);
        std::memcpy(out.data(), &at, 4);
    } else {
        std::memcpy(out.data(), &p, 8);
    }
    return out;
}
void* address_in(const std::vector<uint8_t>& bytes) {
    if (bytes.size() < word()) return nullptr;
    if (!small()) {
        void* p = nullptr;
        std::memcpy(&p, bytes.data(), 8);
        return p;
    }
    uint32_t at = 0;
    std::memcpy(&at, bytes.data(), 4);
    return x86::address64(at);
}
std::vector<uint8_t> float_bytes(std::initializer_list<double> values) {
    std::vector<uint8_t> out;
    for (const double v : values) {
        const float f = static_cast<float>(v);
        const auto* const from = small() ? reinterpret_cast<const uint8_t*>(&f) : reinterpret_cast<const uint8_t*>(&v);
        out.insert(out.end(), from, from + word());
    }
    return out;
}
std::vector<double> floats_in(const std::vector<uint8_t>& bytes) {
    std::vector<double> out;
    for (size_t at = 0; at + word() <= bytes.size(); at += word()) {
        if (small()) {
            float f = 0;
            std::memcpy(&f, bytes.data() + at, 4);
            out.push_back(f);
        } else {
            double d = 0;
            std::memcpy(&d, bytes.data() + at, 8);
            out.push_back(d);
        }
    }
    return out;
}
template <typename T>
std::vector<uint8_t> value_bytes(std::initializer_list<T> values) {
    std::vector<uint8_t> out(values.size() * sizeof(T));
    std::memcpy(out.data(), values.begin(), out.size());
    return out;
}
int16_t short_of(double v) { return static_cast<int16_t>(std::clamp(std::lround(v), -32768L, 32767L)); }

// ---- events
struct Parameter {
    uint32_t name = 0, type = 0;
    std::vector<uint8_t> data;
};
struct Event : objc::ObjcObject {
    uint32_t cls = 0, kind = 0;
    double time = 0;
    std::vector<Parameter> parameters;
    void* ns = nullptr;  // the NSEvent it was made of
    ~Event() {
        if (ns) objc::release_object(static_cast<objc::ObjcObject*>(ns));
    }
    Parameter* find(uint32_t name) {
        for (Parameter& p : parameters) {
            if (p.name == name) return &p;
        }
        return nullptr;
    }
    void set(uint32_t name, uint32_t type, std::vector<uint8_t> data) {
        Parameter* p = find(name);
        if (!p) p = &parameters.emplace_back();
        p->name = name;
        p->type = type;
        p->data = std::move(data);
    }
    void set_object(uint32_t name, uint32_t type, const void* object) { set(name, type, address_bytes(object)); }
    void* object(uint32_t name) {
        const Parameter* const p = find(name);
        return p ? address_in(p->data) : nullptr;
    }
};
objc::ObjcClass* g_event = nullptr;
bool is_event(const void* e) { return e && objc::object_class(e) == g_event; }

double now() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}
Event* make_event(uint32_t cls, uint32_t kind) {
    Event* const e = objc::make_object<Event>(g_event);
    e->cls = cls;
    e->kind = kind;
    e->time = now();
    return e;
}
void drop(void* object) {
    if (object) objc::release_object(static_cast<objc::ObjcObject*>(object));
}
// Released at the end of the block.
template <typename T>
struct Own {
    T* p;
    explicit Own(T* object) : p(object) {}
    Own(const Own&) = delete;
    Own& operator=(const Own&) = delete;
    ~Own() { drop(p); }
    T* operator->() const { return p; }
};

// A parameter as the asker wants it: points and rectangles of QuickDraw and of CoreGraphics, whole numbers of any size.
bool as_type(const Parameter& p, uint32_t type, std::vector<uint8_t>* out) {
    *out = p.data;
    if (type == p.type || type == four("****")) return true;
    const auto shorts = [&] {
        std::vector<int16_t> v(p.data.size() / 2);
        std::memcpy(v.data(), p.data.data(), v.size() * 2);
        return v;
    };
    if (p.type == four("hipt") && type == four("QDpt")) {  // x, y -> v, h
        const auto v = floats_in(p.data);
        if (v.size() < 2) return false;
        *out = value_bytes<int16_t>({short_of(std::floor(v[1])), short_of(std::floor(v[0]))});
        return true;
    }
    if (p.type == four("QDpt") && type == four("hipt")) {
        const auto v = shorts();
        if (v.size() < 2) return false;
        *out = float_bytes({static_cast<double>(v[1]), static_cast<double>(v[0])});
        return true;
    }
    if (p.type == four("hirc") && type == four("qdrt")) {  // x, y, width, height -> top, left, bottom, right
        const auto v = floats_in(p.data);
        if (v.size() < 4) return false;
        *out = value_bytes<int16_t>({short_of(v[1]), short_of(v[0]), short_of(v[1] + v[3]), short_of(v[0] + v[2])});
        return true;
    }
    if (p.type == four("qdrt") && type == four("hirc")) {
        const auto v = shorts();
        if (v.size() < 4) return false;
        *out = float_bytes({static_cast<double>(v[1]), static_cast<double>(v[0]), static_cast<double>(v[3] - v[1]), static_cast<double>(v[2] - v[0])});
        return true;
    }
    const auto size_of = [](uint32_t t) -> size_t {
        for (const uint32_t x : {four("magn"), four("long")}) {
            if (t == x) return 4;
        }
        for (const uint32_t x : {four("shor"), four("ushr"), four("mbtn"), four("mwax")}) {
            if (t == x) return 2;
        }
        for (const uint32_t x : {four("bool"), four("TEXT")}) {
            if (t == x) return 1;
        }
        return t == four("comp") || t == four("ucom") ? 8 : 0;
    };
    const size_t from = size_of(p.type), to = size_of(type);
    if (from && to && p.data.size() >= from) {
        int64_t v = 0;
        std::memcpy(&v, p.data.data(), from);
        if (p.type == four("long")) v = static_cast<int32_t>(v);
        if (p.type == four("shor")) v = static_cast<int16_t>(v);
        out->assign(to, 0);
        std::memcpy(out->data(), &v, to);
        return true;
    }
    // what is a control to one is a view to another
    const auto object_type = [](uint32_t t) { return t == four("ctrl") || t == kObjectClass; };
    return object_type(p.type) && object_type(type);
}

int32_t get_parameter(Event* e, uint32_t name, uint32_t type, uint32_t* actual_type, uint64_t room, uint64_t* actual, void* to) {
    if (!is_event(e)) return kParamErr;
    const Parameter* const p = e->find(name);
    if (!p) return kNoParameter;
    std::vector<uint8_t> data;
    if (!as_type(*p, type, &data)) return kNoParameter;
    if (actual_type) *actual_type = type == four("****") ? p->type : type;
    if (actual) *actual = data.size();
    if (to && !data.empty()) std::memcpy(to, data.data(), std::min<size_t>(room, data.size()));
    return 0;
}

// ---- targets and their handlers. A handler is called newest first; what none of a target's takes goes to the next target.
using HandlerFn = int32_t (*)(void* next, void* event, void* data);
struct Kind {
    uint32_t cls, kind;
};
struct Target;
struct Handler : objc::ObjcObject {
    HandlerFn fn = nullptr;
    void* data = nullptr;
    std::vector<Kind> kinds;
    Target* target = nullptr;  // null: removed
    bool wants(const Event* e) const {
        return std::any_of(kinds.begin(), kinds.end(), [e](const Kind& k) { return k.cls == e->cls && k.kind == e->kind; });
    }
};
struct Target : objc::ObjcObject {
    std::vector<Handler*> handlers;
    ~Target() {
        for (Handler* h : handlers) {
            h->target = nullptr;
            drop(h);
        }
    }
};
objc::ObjcClass* g_handler = nullptr;
std::recursive_mutex g_handlers_mtx;
Target *g_application = nullptr, *g_dispatcher = nullptr, *g_focus = nullptr;
Event* g_current = nullptr;  // the one a handler is called with (the main thread's)

// The targets an event passes, the first one first (carbon_windows.inl knows the windows and views).
std::vector<Target*> way_of(Event* e, Target* target);
bool has_windows();

struct Call {  // EventHandlerCallRef: what is left of the way while a handler runs
    std::vector<Handler*> steps;
    size_t at = 0;
};
// For a 32-bit program each of them is a handle for good, so they are used again.
std::vector<Call*> g_free_calls;

int32_t call_next(Call* call, Event* e) {
    while (call->at < call->steps.size()) {
        Handler* const h = call->steps[call->at++];
        HandlerFn fn = nullptr;
        void* data = nullptr;
        {
            std::lock_guard lock(g_handlers_mtx);
            if (!h->target || !h->wants(e)) continue;  // removed on the way here
            fn = h->fn;
            data = h->data;
        }
        Event* const before = std::exchange(g_current, e);
        const int32_t r = x86::callable(fn)(call, e, data);
        g_current = before;
        if (r != kNotHandled) return r;
    }
    // what the system's own class does at the end of the way: an object of a class of the program's asks it first
    return e->cls == kObjectClass && e->kind <= 3 ? 0 : kNotHandled;
}

int32_t send(Event* e, Target* target) {
    Call* call = nullptr;
    {
        std::lock_guard lock(g_handlers_mtx);
        if (g_free_calls.empty()) {
            call = new Call;
        } else {
            call = g_free_calls.back();
            g_free_calls.pop_back();
        }
        call->at = 0;
        for (Target* t : way_of(e, target)) {
            for (auto h = t->handlers.rbegin(); h != t->handlers.rend(); ++h) {
                if (!(*h)->wants(e)) continue;
                objc::retain_object(*h);
                call->steps.push_back(*h);
            }
        }
    }
    objc::retain_object(e);
    const int32_t r = call_next(call, e);
    drop(e);
    std::lock_guard lock(g_handlers_mtx);
    for (Handler* h : call->steps) drop(h);
    call->steps.clear();
    g_free_calls.push_back(call);
    return r;
}

int32_t send_to_target(void* event, void* target) {
    if (!event) return kParamErr;
    if (!is_event(event)) {
        msg<void>(cf_more::the_application(), "sendEvent:", event);
        return 0;
    }
    auto* const e = static_cast<Event*>(event);
    const int32_t r = send(e, target ? static_cast<Target*>(target) : g_dispatcher);
    if (r == kNotHandled && e->ns && (e->cls == kOther || !has_windows())) {
        msg<void>(cf_more::the_application(), "sendEvent:", e->ns);
        return 0;
    }
    return r;
}

int32_t install_handler(Target* target, HandlerFn fn, uint64_t count, const uint32_t* kinds, void* data, void** out) {
    if (out) *out = nullptr;
    if (!target || !fn || (count && !kinds)) return kParamErr;
    Handler* const h = objc::make_object<Handler>(g_handler);
    h->fn = fn;
    h->data = data;
    for (uint64_t i = 0; i < count; ++i) h->kinds.push_back({kinds[2 * i], kinds[2 * i + 1]});
    h->target = target;
    std::lock_guard lock(g_handlers_mtx);
    target->handlers.push_back(h);
    if (out) *out = h;
    return 0;
}
int32_t remove_handler(Handler* h) {
    if (!h) return kParamErr;
    std::lock_guard lock(g_handlers_mtx);
    Target* const t = std::exchange(h->target, nullptr);
    if (!t) return kParamErr;
    t->handlers.erase(std::remove(t->handlers.begin(), t->handlers.end(), h), t->handlers.end());
    drop(h);
    return 0;
}
int32_t change_kinds(Handler* h, uint64_t count, const uint32_t* kinds, bool add) {
    if (!h || (count && !kinds)) return kParamErr;
    std::lock_guard lock(g_handlers_mtx);
    for (uint64_t i = 0; i < count; ++i) {
        const Kind k{kinds[2 * i], kinds[2 * i + 1]};
        h->kinds.erase(std::remove_if(h->kinds.begin(), h->kinds.end(), [k](const Kind& x) { return x.cls == k.cls && x.kind == k.kind; }), h->kinds.end());
        if (add) h->kinds.push_back(k);
    }
    return 0;
}

// ---- the main thread's queue
struct Queued {
    Event* event;
    int priority;  // 0 low, 1 standard, 2 high
};
std::mutex g_queue_mtx;
std::deque<Queued> g_queue;
std::atomic<bool> g_waiting{false};  // the main thread sleeps until an NSEvent comes
constexpr int16_t kWakeSubtype = 0x4d4c;

void wake_queue() {
    if (!g_waiting.load(std::memory_order_seq_cst)) return;
    objc::AutoreleasePoolScope pool;
    void* const ns = msg(objc::lookup_class("NSEvent"),
                         "otherEventWithType:location:modifierFlags:timestamp:windowNumber:context:subtype:data1:data2:", uint64_t{15},
                         cf_more::Point{0, 0}, uint64_t{0}, now(), 0L, static_cast<void*>(nullptr), static_cast<short>(kWakeSubtype), 0L, 0L);
    if (ns) msg<void>(cf_more::the_application(), "postEvent:atStart:", ns, false);
}
int32_t post_event(Event* e, int priority) {
    if (!is_event(e)) return kParamErr;
    objc::retain_object(e);
    {
        std::lock_guard lock(g_queue_mtx);
        auto at = g_queue.end();
        while (at != g_queue.begin() && std::prev(at)->priority < priority) --at;
        g_queue.insert(at, {e, priority});
    }
    wake_queue();
    return 0;
}
bool among(const Event* e, uint64_t count, const uint32_t* kinds) {
    if (!count) return true;
    for (uint64_t i = 0; i < count; ++i) {
        if (kinds[2 * i] == e->cls && kinds[2 * i + 1] == e->kind) return true;
    }
    return false;
}
// The first of these kinds; taken out it is the caller's.
Event* first_queued(uint64_t count, const uint32_t* kinds, bool take) {
    std::lock_guard lock(g_queue_mtx);
    for (auto it = g_queue.begin(); it != g_queue.end(); ++it) {
        if (!among(it->event, count, kinds)) continue;
        Event* const e = it->event;
        if (take) g_queue.erase(it);
        else objc::retain_object(e);
        return e;
    }
    return nullptr;
}

// ---- the player's input
Event* event_of(void* ns);  // carbon_windows.inl: where the mouse is depends on the windows
void tidy_windows();

uint32_t modifiers_of(uint64_t flags) {  // NSEventModifierFlags -> cmdKey, shiftKey, alphaLock, optionKey, controlKey
    uint32_t out = 0;
    if (flags & 1u << 20) out |= 0x100;
    if (flags & 1u << 17) out |= 0x200;
    if (flags & 1u << 16) out |= 0x400;
    if (flags & 1u << 19) out |= 0x800;
    if (flags & 1u << 18) out |= 0x1000;
    return out;
}

// Takes what has come in meanwhile; `wait` seconds at most when nothing has.
void collect(double wait, bool input) {
    objc::AutoreleasePoolScope pool;
    const uint64_t mask = input ? ~uint64_t{0} : uint64_t{1} << 15;
    void* const until = wait > 0 ? msg(objc::lookup_class("NSDate"), "dateWithTimeIntervalSinceNow:", wait) : nullptr;
    void* const ns = msg(cf_more::the_application(), "nextEventMatchingMask:untilDate:inMode:dequeue:", mask, until,
                         static_cast<void*>(nullptr), true);
    if (!ns) return;
    if (msg<uint64_t>(ns, "type") == 15 && msg<int16_t>(ns, "subtype") == kWakeSubtype) return;
    Event* const e = event_of(ns);
    std::lock_guard lock(g_queue_mtx);
    // Nobody asks for the mouse's way: the last place is enough.
    if (e->cls == kMouse && (e->kind == 5 || e->kind == 6) && !g_queue.empty()) {
        Event* const last = g_queue.back().event;
        if (last->cls == e->cls && last->kind == e->kind && g_queue.size() > 64) {
            drop(last);
            g_queue.back().event = e;
            return;
        }
    }
    g_queue.push_back({e, 1});
}

int32_t receive_next(uint64_t count, const uint32_t* kinds, double timeout, uint8_t take, void** out) {
    if (out) *out = nullptr;
    if (count && !kinds) return kParamErr;
    const double wait = timeout < 0 ? 1.0e9 : timeout;  // kEventDurationForever
    if (!on_main_thread()) {                            // no input comes to another thread, and nothing is posted to it
        if (wait > 0) run_in_mode(kDefaultMode, std::min(wait, 3600.0), true);
        return kTimedOut;
    }
    bool input = count == 0;
    for (uint64_t i = 0; i < count; ++i) input = input || kinds[2 * i] == kMouse || kinds[2 * i] == kKeyboard;
    const double end = now() + wait;
    tidy_windows();
    for (bool first = true;; first = false) {
        g_waiting.store(true, std::memory_order_seq_cst);
        Event* e = first_queued(count, kinds, take != 0);
        const double left = end - now();
        if (!e && (first || left > 0)) {
            const double before = now();
            collect(first ? 0 : std::min(left, 3600.0), input);
            if (!first && now() - before < 0.0002) std::this_thread::sleep_for(std::chrono::milliseconds(1));  // told to quit: no wait any more
            e = first_queued(count, kinds, take != 0);
        }
        g_waiting.store(false, std::memory_order_seq_cst);
        if (e) {
            if (out) *out = e;
            else drop(e);
            return 0;
        }
        if (!first && left <= 0) return kTimedOut;
    }
}

// ---- the loops a program hands itself over to
struct Loop {
    void* window;  // the modal one's; null: the application's
    bool over = false;
};
std::vector<Loop*> g_loops;  // the innermost last
void run_loop(void* window) {
    Loop loop{window};
    g_loops.push_back(&loop);
    while (!loop.over) {
        void* event = nullptr;
        if (receive_next(0, nullptr, -1.0, 1, &event) != 0) continue;
        objc::AutoreleasePoolScope pool;
        send_to_target(event, g_dispatcher);
        drop(event);
    }
    g_loops.erase(std::remove(g_loops.begin(), g_loops.end(), &loop), g_loops.end());
}
bool quit_loop(void* window) {
    for (auto it = g_loops.rbegin(); it != g_loops.rend(); ++it) {
        if ((*it)->window != window || (*it)->over) continue;
        (*it)->over = true;
        Own<Event> wake(make_event(four("mlrt"), 1));  // the loop waits for an event
        post_event(wake.p, 1);
        return true;
    }
    return false;
}

void register_events(auto& reg) {
    const char* const lib = "Carbon";
    reg(lib, "_CreateEvent", +[](void*, uint32_t cls, uint32_t kind, double when, uint32_t, void** out) -> int32_t {
        if (!out) return kParamErr;
        Event* const e = make_event(cls, kind);
        if (when > 0) e->time = when;
        *out = e;
        return 0;
    });
    reg(lib, "_CopyEvent", +[](Event* e) -> void* {
        if (!is_event(e)) return nullptr;
        Event* const made = make_event(e->cls, e->kind);
        made->time = e->time;
        made->parameters = e->parameters;
        made->ns = cf_more::kept(e->ns);
        return made;
    });
    reg(lib, "_GetEventRetainCount", +[](void* e) -> uint64_t { return e ? msg<uint64_t>(e, "retainCount") : 0; });
    reg(lib, "_GetEventClass", +[](Event* e) -> uint32_t { return is_event(e) ? e->cls : 0; });
    reg(lib, "_GetEventKind", +[](Event* e) -> uint32_t { return is_event(e) ? e->kind : 0; });
    reg(lib, "_GetEventTime", +[](Event* e) -> double { return is_event(e) ? e->time : e ? msg<double>(e, "timestamp") : 0.0; });
    reg(lib, "_SetEventTime", +[](Event* e, double when) -> int32_t {
        if (!is_event(e)) return kParamErr;
        e->time = when;
        return 0;
    });
    reg(lib, "_GetEventParameter", &get_parameter);
    reg(lib, "_SetEventParameter", +[](Event* e, uint32_t name, uint32_t type, uint64_t size, const uint8_t* data) -> int32_t {
        if (!is_event(e) || (size && !data)) return kParamErr;
        e->set(name, type, std::vector<uint8_t>(data, data + size));
        return 0;
    });
    reg(lib, "_GetCurrentEvent", +[]() -> void* { return on_main_thread() ? g_current : nullptr; });

    reg(lib, "_GetApplicationEventTarget", +[]() -> void* { return g_application; });
    reg(lib, "_GetEventDispatcherTarget", +[]() -> void* { return g_dispatcher; });
    reg(lib, "_GetEventMonitorTarget", +[]() -> void* { return g_dispatcher; });
    reg(lib, "_GetUserFocusEventTarget", +[]() -> void* { return g_focus; });
    for (const char* name : {"_GetWindowEventTarget", "_GetControlEventTarget", "_HIViewGetEventTarget", "_HIObjectGetEventTarget"}) {
        reg(lib, name, +[](void* object) -> void* { return object; });  // each of them is a Target
    }
    reg(lib, "_InstallEventHandler", &install_handler);
    reg(lib, "_RemoveEventHandler", &remove_handler);
    reg(lib, "_InstallStandardEventHandler", +[](void*) -> int32_t { return 0; });
    reg(lib, "_AddEventTypesToHandler", +[](Handler* h, uint64_t n, const uint32_t* kinds) -> int32_t { return change_kinds(h, n, kinds, true); });
    reg(lib, "_RemoveEventTypesFromHandler", +[](Handler* h, uint64_t n, const uint32_t* kinds) -> int32_t { return change_kinds(h, n, kinds, false); });
    reg(lib, "_CallNextEventHandler", +[](Call* next, Event* e) -> int32_t { return next && is_event(e) ? call_next(next, e) : kNotHandled; });
    reg(lib, "_SendEventToEventTarget", &send_to_target);
    reg(lib, "_SendEventToEventTargetWithOptions", +[](void* e, void* target, uint32_t) -> int32_t { return send_to_target(e, target); });
    reg(lib, "_NewEventHandlerUPP", +[](void* fn) -> void* { return fn; });
    reg(lib, "_DisposeEventHandlerUPP", +[](void*) {});

    for (const char* name : {"_GetMainEventQueue", "_GetCurrentEventQueue", "_GetEventQueueFromEventLoop"}) {
        reg(lib, name, +[]() -> void* { return &g_queue; });
    }
    reg(lib, "_PostEventToQueue", +[](void*, Event* e, int16_t priority) -> int32_t { return post_event(e, priority); });
    reg(lib, "_GetNumEventsInQueue", +[](void*) -> uint64_t {
        std::lock_guard lock(g_queue_mtx);
        return g_queue.size();
    });
    reg(lib, "_IsEventInQueue", +[](void*, Event* e) -> uint8_t {
        std::lock_guard lock(g_queue_mtx);
        return std::any_of(g_queue.begin(), g_queue.end(), [e](const Queued& q) { return q.event == e; });
    });
    reg(lib, "_RemoveEventFromQueue", +[](void*, Event* e) -> int32_t {
        std::lock_guard lock(g_queue_mtx);
        for (auto it = g_queue.begin(); it != g_queue.end(); ++it) {
            if (it->event != e) continue;
            g_queue.erase(it);
            drop(e);
            return 0;
        }
        return -9877;  // eventNotInQueueErr
    });
    static void (*const s_flush)(uint64_t, const uint32_t*) = +[](uint64_t n, const uint32_t* kinds) {
        while (Event* const e = first_queued(n, kinds, true)) drop(e);
    };
    reg(lib, "_FlushEventQueue", +[](void*) -> int32_t {
        s_flush(0, nullptr);
        return 0;
    });
    reg(lib, "_FlushEventsMatchingListFromQueue", +[](void*, uint64_t n, const uint32_t* kinds) -> int32_t {
        if (!n || !kinds) return kParamErr;
        s_flush(n, kinds);
        return 0;
    });
    reg(lib, "_ReceiveNextEvent", &receive_next);
    reg(lib, "_RunCurrentEventLoop", +[](double timeout) -> int32_t {
        const double wait = timeout < 0 ? 3600.0 : timeout;
        if (on_main_thread()) {
            run_in_mode(kDefaultMode, wait, false);
        } else if (wait > 0) {
            run_in_mode(kDefaultMode, wait, true);
        }
        return kTimedOut;
    });
    reg(lib, "_RunApplicationEventLoop", +[]() {
        MLR_LOGI(kTag, "RunApplicationEventLoop: the program lives in Carbon's loop");
        run_loop(nullptr);
        MLR_LOGI(kTag, "RunApplicationEventLoop: the program has left it");
    });
    reg(lib, "_QuitApplicationEventLoop", +[]() {
        if (!quit_loop(nullptr)) MLR_LOGI(kTag, "QuitApplicationEventLoop: no loop runs");
    });
    reg(lib, "_RunAppModalLoopForWindow", +[](void* window) -> int32_t {
        if (!window) return kParamErr;
        run_loop(window);
        return 0;
    });
    reg(lib, "_QuitAppModalLoopForWindow", +[](void* window) -> int32_t { return window && quit_loop(window) ? 0 : kParamErr; });
    reg(lib, "_BeginAppModalStateForWindow", +[](void*) -> int32_t { return 0; });
    reg(lib, "_EndAppModalStateForWindow", +[](void*) -> int32_t { return 0; });
}

}  // namespace carbon
}  // namespace
