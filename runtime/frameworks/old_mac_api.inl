// What macOS had for programs of before about 2013 and what games of that time still name: Carbon's events and process
// calls, the Multiprocessing Services (critical regions, semaphores, events), display modes as dictionaries, message boxes
// as functions, the clipboard of Carbon. Part of darwin_compat_shims.cpp. Hue and Divinity: Original Sin (the Intel
// programs from Steam) were the first to ask for them, 2026-12-29.

namespace old_mac {

using machlator::frameworks::old_mac_logic::DisplayModeValues;
using machlator::frameworks::old_mac_logic::display_mode_exact;
using machlator::frameworks::old_mac_logic::window_level;

// ---- Multiprocessing Services: a Duration is milliseconds, or microseconds when negative; 0x7FFFFFFF waits for ever
constexpr int32_t kForever = 0x7FFFFFFF, kParamErr = -50, kInvalidId = -29299, kTimeout = -29296, kNoResources = -29298;
struct MpObject {
    std::recursive_timed_mutex region;
    std::mutex mtx;
    std::condition_variable cv;
    uint64_t count = 0, most = 1;
    uint32_t flags = 0;
};
std::chrono::microseconds mp_time(int32_t d) { return d < 0 ? std::chrono::microseconds(-int64_t{d}) : std::chrono::milliseconds(d); }

int32_t mp_create(void** out) {
    if (!out) return kParamErr;
    *out = new MpObject();
    return 0;
}
int32_t mp_delete(void* id) {
    if (!id) return kInvalidId;
    delete static_cast<MpObject*>(id);
    return 0;
}
int32_t mp_enter(void* id, int32_t timeout) {
    auto* const o = static_cast<MpObject*>(id);
    if (!o) return kInvalidId;
    if (timeout == kForever) {
        o->region.lock();
        return 0;
    }
    return (timeout == 0 ? o->region.try_lock() : o->region.try_lock_for(mp_time(timeout))) ? 0 : kTimeout;
}
int32_t mp_exit(void* id) {
    if (!id) return kInvalidId;
    static_cast<MpObject*>(id)->region.unlock();
    return 0;
}
template <typename Ready>
bool mp_wait(MpObject* o, std::unique_lock<std::mutex>& lock, int32_t timeout, Ready ready) {
    if (timeout != kForever) return o->cv.wait_for(lock, mp_time(timeout), ready);
    o->cv.wait(lock, ready);
    return true;
}
int32_t mp_semaphore(uint64_t most, uint64_t first, void** out) {
    if (!out || first > most) return kParamErr;
    auto* const o = new MpObject();
    o->most = most;
    o->count = first;
    *out = o;
    return 0;
}
int32_t mp_semaphore_wait(void* id, int32_t timeout) {
    auto* const o = static_cast<MpObject*>(id);
    if (!o) return kInvalidId;
    std::unique_lock lock(o->mtx);
    if (!mp_wait(o, lock, timeout, [o] { return o->count != 0; })) return kTimeout;
    --o->count;
    return 0;
}
int32_t mp_semaphore_signal(void* id) {
    auto* const o = static_cast<MpObject*>(id);
    if (!o) return kInvalidId;
    {
        std::lock_guard lock(o->mtx);
        if (o->count >= o->most) return kNoResources;
        ++o->count;
    }
    o->cv.notify_one();
    return 0;
}
int32_t mp_event_set(void* id, uint32_t flags) {
    auto* const o = static_cast<MpObject*>(id);
    if (!o) return kInvalidId;
    {
        std::lock_guard lock(o->mtx);
        o->flags |= flags;
    }
    o->cv.notify_one();
    return 0;
}
int32_t mp_event_wait(void* id, uint32_t* flags, int32_t timeout) {  // takes the flags away
    auto* const o = static_cast<MpObject*>(id);
    if (!o) return kInvalidId;
    std::unique_lock lock(o->mtx);
    if (!mp_wait(o, lock, timeout, [o] { return o->flags != 0; })) return kTimeout;
    if (flags) *flags = o->flags;
    o->flags = 0;
    return 0;
}

// Queues of three words, and tasks: threads that say their end in a queue.
struct MpQueue {
    std::mutex mtx;
    std::condition_variable cv;
    std::deque<std::array<void*, 3>> waiting;
};
int32_t mp_queue_create(MpQueue** out) {
    if (!out) return kParamErr;
    *out = new MpQueue();
    return 0;
}
int32_t mp_queue_delete(MpQueue* q) {
    if (!q) return kInvalidId;
    delete q;
    return 0;
}
int32_t mp_queue_notify(MpQueue* q, void* a, void* b, void* c) {
    if (!q) return kInvalidId;
    {
        std::lock_guard lock(q->mtx);
        q->waiting.push_back({a, b, c});
    }
    q->cv.notify_one();
    return 0;
}
int32_t mp_queue_wait(MpQueue* q, void** a, void** b, void** c, int32_t timeout) {
    if (!q) return kInvalidId;
    std::unique_lock lock(q->mtx);
    const auto ready = [q] { return !q->waiting.empty(); };
    if (timeout == kForever) q->cv.wait(lock, ready);
    else if (!q->cv.wait_for(lock, mp_time(timeout), ready)) return kTimeout;
    const auto words = q->waiting.front();
    q->waiting.pop_front();
    lock.unlock();
    if (a) *a = words[0];
    if (b) *b = words[1];
    if (c) *c = words[2];
    return 0;
}
// A task's end is a number that its queue hands out as a pointer. Those of a 32-bit program are made of its words on the way in
// and back again on the way out, so there the number is one from the start (guest32.cpp has the signature).
void* mp_status(void* raw) {
    if (::machlator::x86::intel() && !::machlator::x86::active()) return raw;
    return reinterpret_cast<void*>(static_cast<intptr_t>(static_cast<int32_t>(reinterpret_cast<uintptr_t>(raw))));
}
struct MpTask {
    void* (*entry)(void*);
    void* parameter;
    MpQueue* queue;
    void *first, *second;
};
thread_local MpTask* t_task = nullptr;
void mp_task_over(void* status) {
    MpTask* const t = std::exchange(t_task, nullptr);
    if (!t) return;
    if (t->queue) mp_queue_notify(t->queue, t->first, t->second, mp_status(status));
    delete t;
}
int32_t mp_task_create(void* (*entry)(void*), void* parameter, uint64_t stack, MpQueue* queue, void* first, void* second, uint32_t, void** out) {
    if (!entry) return kParamErr;
    auto* const t = new MpTask{entry, parameter, queue, first, second};
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, (std::clamp<uint64_t>(stack, 2u << 20, 64u << 20) + 0xffff) & ~uint64_t{0xffff});
    pthread_t thread{};
    const int r = pthread_create(&thread, &a, [](void* p) -> void* {
        t_task = static_cast<MpTask*>(p);
        mp_task_over(::machlator::x86::callable(t_task->entry)(t_task->parameter));
        return nullptr;
    }, t);
    pthread_attr_destroy(&a);
    if (r != 0) {
        delete t;
        return kNoResources;
    }
    if (out) *out = reinterpret_cast<void*>(thread);  // as MPCurrentTaskID has it
    return 0;
}

// ---- Carbon's atomic functions: they answer what was there before (as an int: a Mac's arm64 program takes a short result for extended)
template <typename T>
void register_atomics(const auto& reg, const char* lib, const std::string& tail) {
    const auto name = [&](const char* n) { return n + tail; };
    reg(lib, name("_AddAtomic").c_str(), [](int32_t v, T* at) -> int32_t { return __atomic_fetch_add(at, static_cast<T>(v), __ATOMIC_SEQ_CST); });
    reg(lib, name("_IncrementAtomic").c_str(), [](T* at) -> int32_t { return __atomic_fetch_add(at, static_cast<T>(1), __ATOMIC_SEQ_CST); });
    reg(lib, name("_DecrementAtomic").c_str(), [](T* at) -> int32_t { return __atomic_fetch_sub(at, static_cast<T>(1), __ATOMIC_SEQ_CST); });
    reg(lib, name("_BitAndAtomic").c_str(), [](uint32_t v, T* at) -> int32_t { return __atomic_fetch_and(at, static_cast<T>(v), __ATOMIC_SEQ_CST); });
    reg(lib, name("_BitOrAtomic").c_str(), [](uint32_t v, T* at) -> int32_t { return __atomic_fetch_or(at, static_cast<T>(v), __ATOMIC_SEQ_CST); });
    reg(lib, name("_BitXorAtomic").c_str(), [](uint32_t v, T* at) -> int32_t { return __atomic_fetch_xor(at, static_cast<T>(v), __ATOMIC_SEQ_CST); });
}

// ---- the display's mode as a dictionary (up to 10.6; CGDisplayMode after that)
DisplayModeValues display_mode_values(loader::SymbolResolver& resolver) {
    static const DisplayModeValues s_values = [&] {
        const auto side = [&](const char* name) {
            auto fn = reinterpret_cast<size_t (*)(uint32_t)>(resolver.find("CoreGraphics", name));
            return fn ? fn(1) : size_t{0};
        };
        const size_t w = side("_CGDisplayPixelsWide"), h = side("_CGDisplayPixelsHigh");
        return DisplayModeValues{static_cast<uint64_t>(w), static_cast<uint64_t>(h), 32, 60.0};
    }();
    return s_values;
}
void* display_mode(loader::SymbolResolver& resolver) {
    static void* const s_mode = [&] {
        const DisplayModeValues mode = display_mode_values(resolver);
        void* const d = msg(objc::lookup_class("NSMutableDictionary"), "new");
        const auto put = [d](const char* key, double v) {
            void* const n = v == std::floor(v) ? msg(objc::lookup_class("NSNumber"), "numberWithLongLong:", static_cast<long long>(v))
                                               : msg(objc::lookup_class("NSNumber"), "numberWithDouble:", v);
            msg<void>(d, "setObject:forKey:", n, framework_string_constant(key));
        };
        put("Width", static_cast<double>(mode.width));
        put("Height", static_cast<double>(mode.height));
        put("Mode", 1);
        put("BitsPerPixel", static_cast<double>(mode.bits_per_pixel));
        put("BitsPerSample", 8);
        put("SamplesPerPixel", 3);
        put("RefreshRate", mode.refresh_rate);
        put("UsableForDesktopGUI", 1);
        put("IOFlags", 7);
        put("kCGDisplayBytesPerRow", static_cast<double>(mode.width * (mode.bits_per_pixel / 8)));
        return d;
    }();
    return s_mode;
}

// ---- message boxes: their text goes to the log and the default button answers, as with NSAlert
long alert(const char* what, const void* title, const void* text) {
    MLR_LOGW(kTag, "%s: '%s' | '%s' -> the default button", what, title ? cf_string_utf8(title).c_str() : "",
             text ? cf_string_utf8(text).c_str() : "");
    return 1;  // NSAlertDefaultReturn
}

// ---- the C library
// get_etext, get_edata, get_end: where the program's segments end, as its file has them (macOS adds no slide either)
uint64_t segment_end(loader::SymbolResolver& resolver, const char* name) {
    auto header = reinterpret_cast<const uint8_t* (*)(uint32_t)>(resolver.find("", "__dyld_get_image_header"));
    const uint8_t* const h = header ? header(0) : nullptr;
    if (!h) return 0;
    uint32_t commands = 0;
    std::memcpy(&commands, h + 16, 4);
    uint64_t end = 0;
    for (const uint8_t* c = h + 32; commands--;) {
        uint32_t cmd = 0, size = 0;
        std::memcpy(&cmd, c, 4);
        std::memcpy(&size, c + 4, 4);
        if (cmd == 0x19 && (!name || !std::strncmp(reinterpret_cast<const char*>(c + 8), name, 16))) {  // LC_SEGMENT_64
            uint64_t at = 0, length = 0;
            std::memcpy(&at, c + 24, 8);
            std::memcpy(&length, c + 32, 8);
            end = std::max(end, at + length);
        }
        c += size;
    }
    return end;
}
int no_system_v() {
    errno = ENOSYS;
    return -1;
}

// Windows and views the old programs make subclasses of: with the class above them, they answer as any window or view.
// Intel programs only, those of 32 bits too: an arm64 game's own unknown classes stay what they were (a class that answers nothing).
void register_classes(loader::SymbolResolver& resolver) {
    using objc::lookup_class;
    // Carbon's name for it, which Unity 4 hands to AGL to draw in; without one the picture was shown nowhere (99 Levels To Hell)
    objc::register_method(lookup_class("NSWindow"), "windowRef", ::machlator::x86::host_fn(+[](void* self, objc::SEL) -> void* { return self; }));
    objc::register_method(lookup_class("NSWindow"), "useOptimizedDrawing:", ::machlator::x86::host_fn(+[](void*, objc::SEL, int8_t) {}));
    if (!x86::intel()) return;
    const auto made = [&](const char* name, const char* above) {
        if (lookup_class(name)) return;
        auto* const c = objc::register_class(name, lookup_class(above));
        resolver.register_host_symbol(std::string("_OBJC_CLASS_$_") + name, c);
        resolver.register_host_symbol(std::string("_OBJC_METACLASS_$_") + name, c->isa);
    };
    made("NSPanel", "NSWindow");
    made("NSTableView", lookup_class("NSControl") ? "NSControl" : "NSView");
    made("NSTabView", "NSView");
    for (const char* name : {"NSTabViewItem", "NSTableColumn", "NSInputManager", "NSGraphicsContext"}) made(name, "NSObject");
    objc::register_method(lookup_class("NSWindow"), "invalidateRestorableState", ::machlator::x86::host_fn(+[](void*, objc::SEL) {}));
}

void register_all(loader::SymbolResolver& resolver) {
    const auto reg = [&](const char* lib, const char* name, auto fn) {
        resolver.register_host_library_symbol(lib, name, ::machlator::x86::host_fn(+fn));
    };
    const char* const cs = "CoreServices";
    const char* const cg = "CoreGraphics";
    const char* const ak = "AppKit";
    const char* const cf = "CoreFoundation";
    const char* const carbon = "Carbon";
    const char* const sys = "libSystem.B.dylib";

    reg(cs, "_MPCreateCriticalRegion", &mp_create);
    reg(cs, "_MPDeleteCriticalRegion", &mp_delete);
    reg(cs, "_MPEnterCriticalRegion", &mp_enter);
    reg(cs, "_MPExitCriticalRegion", &mp_exit);
    reg(cs, "_MPCreateSemaphore", &mp_semaphore);
    reg(cs, "_MPDeleteSemaphore", &mp_delete);
    reg(cs, "_MPWaitOnSemaphore", &mp_semaphore_wait);
    reg(cs, "_MPSignalSemaphore", &mp_semaphore_signal);
    reg(cs, "_MPCreateEvent", &mp_create);
    reg(cs, "_MPDeleteEvent", &mp_delete);
    reg(cs, "_MPSetEvent", &mp_event_set);
    reg(cs, "_MPWaitForEvent", &mp_event_wait);
    reg(cs, "_MPCreateQueue", &mp_queue_create);
    reg(cs, "_MPDeleteQueue", &mp_queue_delete);
    reg(cs, "_MPNotifyQueue", &mp_queue_notify);
    reg(cs, "_MPWaitOnQueue", &mp_queue_wait);
    reg(cs, "_MPSetQueueReserve", [](MpQueue* q, uint64_t) -> int32_t { return q ? 0 : kInvalidId; });
    reg(cs, "_MPCreateTask", &mp_task_create);
    reg(cs, "_MPSetTaskWeight", [](void*, uint32_t) -> int32_t { return 0; });
    reg(cs, "_MPExit", [](void* status) {
        mp_task_over(status);
        pthread_exit(nullptr);
    });
    register_atomics<int8_t>(reg, cs, "8");
    register_atomics<int16_t>(reg, cs, "16");
    register_atomics<int32_t>(reg, cs, "");
    reg(cs, "_CompareAndSwap", [](uint32_t old, uint32_t now, uint32_t* at) -> uint8_t {
        return __atomic_compare_exchange_n(at, &old, now, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    });
    // the bits are counted from the highest one of the first byte
    reg(cs, "_TestAndSet", [](uint32_t bit, uint8_t* at) -> uint8_t {
        const auto mask = static_cast<uint8_t>(0x80u >> (bit & 7));
        return (__atomic_fetch_or(at + (bit >> 3), mask, __ATOMIC_SEQ_CST) & mask) != 0;
    });
    reg(cs, "_TestAndClear", [](uint32_t bit, uint8_t* at) -> uint8_t {
        const auto mask = static_cast<uint8_t>(0x80u >> (bit & 7));
        return (__atomic_fetch_and(at + (bit >> 3), static_cast<uint8_t>(~mask), __ATOMIC_SEQ_CST) & mask) != 0;
    });
    reg(cs, "_MPProcessors", []() -> uint64_t { return static_cast<uint64_t>(std::max(1L, sysconf(_SC_NPROCESSORS_CONF))); });
    reg(cs, "_MPProcessorsScheduled", []() -> uint64_t { return static_cast<uint64_t>(std::max(1L, sysconf(_SC_NPROCESSORS_CONF))); });
    reg(cs, "_MPYield", []() { sched_yield(); });
    // values of a thread's own
    reg(cs, "_MPAllocateTaskStorageIndex", [](uint64_t* index) -> int32_t {
        pthread_key_t key{};
        if (!index) return kParamErr;
        if (pthread_key_create(&key, nullptr) != 0) return kNoResources;
        *index = static_cast<uint32_t>(key);
        return 0;
    });
    reg(cs, "_MPDeallocateTaskStorageIndex", [](uint64_t index) -> int32_t {
        return pthread_key_delete(static_cast<pthread_key_t>(index)) == 0 ? 0 : kInvalidId;
    });
    reg(cs, "_MPSetTaskStorageValue", [](uint64_t index, void* value) -> int32_t {
        return pthread_setspecific(static_cast<pthread_key_t>(index), value) == 0 ? 0 : kInvalidId;
    });
    reg(cs, "_MPGetTaskStorageValue", [](uint64_t index) -> void* { return pthread_getspecific(static_cast<pthread_key_t>(index)); });
    reg(cs, "_MPCurrentTaskID", []() -> void* { return reinterpret_cast<void*>(pthread_self()); });
    // an AbsoluteTime is mach_absolute_time's, which counts nanoseconds here
    for (const char* name : {"_AbsoluteToNanoseconds", "_NanosecondsToAbsolute"}) reg(cs, name, [](uint64_t t) -> uint64_t { return t; });
    reg(cs, "_AddAbsoluteToAbsolute", [](uint64_t a, uint64_t b) -> uint64_t { return a + b; });
    reg(cs, "_SubAbsoluteFromAbsolute", [](uint64_t less, uint64_t from) -> uint64_t { return from > less ? from - less : 0; });
    // numbers with sixteen bits behind the point, strings that begin with their length
    reg(cs, "_FixMul", [](int32_t a, int32_t b) -> int32_t { return static_cast<int32_t>((int64_t{a} * b + 0x8000) >> 16); });
    reg(cs, "_FixDiv", [](int32_t a, int32_t b) -> int32_t { return b ? static_cast<int32_t>(int64_t{a} * 65536 / b) : a < 0 ? INT32_MIN : INT32_MAX; });
    reg(cs, "_Long2Fix", [](int32_t a) -> int32_t { return static_cast<int32_t>(static_cast<uint32_t>(a) << 16); });
    reg(cs, "_Fix2Long", [](int32_t a) -> int32_t { return static_cast<int32_t>((int64_t{a} + 0x8000) >> 16); });
    reg(cs, "_CopyPascalStringToC", [](const uint8_t* from, char* to) {
        if (!from || !to) return;
        const size_t n = from[0];
        std::memmove(to, from + 1, n);
        to[n] = 0;
    });
    reg(cs, "_CopyCStringToPascal", [](const char* from, uint8_t* to) {
        if (!from || !to) return;
        const size_t n = std::min<size_t>(std::strlen(from), 255);
        std::memmove(to + 1, from, n);
        to[0] = static_cast<uint8_t>(n);
    });
    // The Resource Manager: no file has resources here. 0 would be "no error", and the program would go on with what it got.
    reg(cs, "_ResError", []() -> int32_t { return -193; });  // resFNotFound
    reg(cs, "_FSOpenResFile", [](const void*, int8_t) -> int32_t { return -1; });
    reg(cs, "_HomeResFile", [](void*) -> int32_t { return -1; });
    reg(cs, "_FSOpenResourceFile", [](const void*, uint64_t, const void*, int8_t, int16_t* ref) -> int32_t {
        if (ref) *ref = -1;
        return -193;
    });
    reg(cs, "_FSGetForkCBInfo", [](int16_t, int16_t, void*, int16_t*, void*, void*, void*) -> int32_t { return -43; });  // fnfErr
    reg(cs, "_FSpMakeFSRef", [](const void*, void*) -> int32_t { return -43; });
    reg("ApplicationServices", "_ATSFontGetFileSpecification", [](uint32_t, void*) -> int32_t { return kParamErr; });

    reg(cs, "_CSCopyMachineName", []() -> void* { return cf_make_string("Mac"); });
    // an AbsoluteTime is a number of nanoseconds here (mach_timebase_info 1/1)
    reg(cs, "_UpTime", []() -> uint64_t { return darwin_mach_absolute_time(); });
    // Carbon's processes: this one is the only one
    reg("ApplicationServices", "_GetCurrentProcess", [](uint32_t* number) -> int32_t {
        if (!number) return kParamErr;
        number[0] = 0;
        number[1] = 2;  // kCurrentProcess
        return 0;
    });
    reg("ApplicationServices", "_GetProcessPID", [](const uint32_t* number, int32_t* pid) -> int32_t {
        if (!number || !pid) return kParamErr;
        *pid = getpid();
        return 0;
    });
    reg(cs, "_TickCount", []() -> uint32_t { return static_cast<uint32_t>(darwin_mach_absolute_time() / 16'666'667ull); });  // sixtieths of a second
    reg(cs, "_Microseconds", [](uint64_t* out) {
        if (out) *out = darwin_mach_absolute_time() / 1000;
    });
    // Who the user is, from the directory of users: nobody is found, and the program goes on without a name.
    reg(cs, "_CSIdentityQueryCreateForCurrentUser", [](void*) -> void* { return nullptr; });
    reg(cs, "_CSIdentityQueryExecute", [](void*, uint64_t, void**) -> uint8_t { return 0; });
    reg(cs, "_CSIdentityQueryCopyResults", [](void*) -> void* { return nullptr; });
    reg(cs, "_CSIdentityGetUUID", [](void*) -> void* { return nullptr; });
    reg("ApplicationServices", "_SetFrontProcess", [](const uint32_t*) -> int32_t { return 0; });
    reg("ApplicationServices", "_TransformProcessType", [](const uint32_t*, uint32_t) -> int32_t { return 0; });
    reg("ApplicationServices", "_CGSetLocalEventsSuppressionInterval", [](double) -> int32_t { return 0; });
    reg("libobjc.A.dylib", "_objc_collectingEnabled", []() -> int8_t { return 0; });
    reg(cs, "_UTTypeConformsTo", [](const void* type, const void* to) -> uint8_t {
        if (!type || !to) return 0;
        return types::conforms(cf_string_utf8(type), cf_string_utf8(to));
    });
    // Carbon's events and windows are in carbon_events.inl and carbon_windows.inl
    reg(carbon, "_SetSystemUIMode", [](uint32_t, uint32_t) -> int32_t { return 0; });
    reg(carbon, "_SetPortWindowPort", [](void*) {});
    for (const char* name : {"_HideMenuBar", "_ShowMenuBar", "_DrawMenuBar"}) {
        reg(carbon, name, [](void*) {});
    }
    reg(carbon, "_IsMenuBarVisible", [](void*) -> uint8_t { return 0; });
    reg(carbon, "_GetMBarHeight", []() -> int32_t { return 0; });
    reg(carbon, "_GetCaretTime", []() -> uint32_t { return 32; });  // sixtieths of a second
    // text services: a document for them is made and never used
    reg(carbon, "_NewTSMDocument", [](int16_t, const uint32_t*, void** out, int64_t) -> int32_t {
        static uint64_t s_document = 0;
        if (out) *out = &s_document;
        return 0;
    });
    for (const char* name : {"_ActivateTSMDocument", "_DeactivateTSMDocument", "_DeleteTSMDocument", "_FixTSMDocument"}) {
        reg(carbon, name, [](void*) -> int32_t { return 0; });
    }
    reg(carbon, "_UseInputWindow", [](void*, uint8_t) -> int32_t { return 0; });
    // the display as a graphics device, for aglChoosePixelFormat: there is the one
    static uint64_t s_device[16] = {};
    static uint64_t* s_device_handle = s_device;
    reg("ApplicationServices", "_GetMainDevice", []() -> void* { return &s_device_handle; });
    // QuickDraw's current port: kept for the program that puts it back, nothing is drawn into one
    static std::atomic<void*> s_port{nullptr};
    for (const char* name : {"_SetPort", "_MacSetPort"}) reg("ApplicationServices", name, [](void* port) { s_port = port; });
    reg("ApplicationServices", "_GetPort", [](void** port) {
        if (port) *port = s_port;
    });
    reg("ApplicationServices", "_SetGWorld", [](void* port, void*) { s_port = port; });
    reg("ApplicationServices", "_GetGWorld", [](void** port, void** device) {
        if (port) *port = s_port;
        if (device) *device = &s_device_handle;
    });
    reg("ApplicationServices", "_DMGetFirstScreenDevice", [](uint8_t) -> void* { return &s_device_handle; });
    reg("ApplicationServices", "_DMGetNextScreenDevice", [](void*, uint8_t) -> void* { return nullptr; });
    reg("ApplicationServices", "_DMGetGDeviceByDisplayID", [](uint32_t, void** device, uint8_t) -> int32_t {
        if (!device) return kParamErr;
        *device = &s_device_handle;
        return 0;
    });
    reg("ApplicationServices", "_DMGetDisplayIDByGDevice", [](void*, uint32_t* display, uint8_t) -> int32_t {
        if (!display) return kParamErr;
        *display = main_display();
        return 0;
    });
    reg("ApplicationServices", "_ExitToShell", []() {
        MLR_LOGI(kTag, "ExitToShell: the program ends itself");
        darwin::guest_exit(0);  // the program's own end; std::exit would take the phone's libraries down under their threads
    });

    // Carbon's clipboard: a program without one carries on
    reg("ApplicationServices", "_PasteboardCreate", [](const void*, void** out) -> int32_t {
        if (out) *out = nullptr;
        return -4960;  // coreFoundationUnknownErr
    });
    for (const char* name : {"_PasteboardClear", "_PasteboardSynchronize"}) reg("ApplicationServices", name, [](void*) -> int32_t { return 0; });
    reg("ApplicationServices", "_PasteboardGetItemCount", [](void*, uint64_t* n) -> int32_t {
        if (n) *n = 0;
        return 0;
    });
    reg("ApplicationServices", "_PasteboardGetItemIdentifier", [](void*, uint64_t, void** id) -> int32_t {
        if (id) *id = nullptr;
        return -25132;  // badPasteboardIndexErr
    });
    reg("ApplicationServices", "_PasteboardCopyItemFlavors", [](void*, void*, void** out) -> int32_t {
        if (out) *out = nullptr;
        return -25133;  // badPasteboardItemErr
    });
    reg("ApplicationServices", "_PasteboardCopyItemFlavorData", [](void*, void*, const void*, void** out) -> int32_t {
        if (out) *out = nullptr;
        return -25133;
    });
    reg("ApplicationServices", "_PasteboardPutItemFlavor", [](void*, void*, const void*, const void*, uint32_t) -> int32_t { return 0; });

    // the display: always the game's, always in its one mode
    for (const char* name : {"_CGCaptureAllDisplays", "_CGReleaseAllDisplays"}) reg(cg, name, []() -> int32_t { return 0; });
    for (const char* name : {"_CGDisplayCapture", "_CGDisplayRelease"}) reg(cg, name, [](uint32_t) -> int32_t { return 0; });
    reg(cg, "_CGDisplayIsCaptured", [](uint32_t) -> uint32_t { return 0; });
    reg(cg, "_CGRestorePermanentDisplayConfiguration", []() {});
    reg(cg, "_CGWindowLevelForKey", &window_level);
    reg(cg, "_CGShieldingWindowLevel", []() -> int32_t { return INT32_MAX - 19; });
    reg(cg, "_CGGetDisplayTransferByFormula", [](uint32_t, float* r0, float* r1, float* r2, float* g0, float* g1, float* g2, float* b0,
                                                 float* b1, float* b2) -> int32_t {
        for (float* p : {r0, g0, b0}) if (p) *p = 0;
        for (float* p : {r1, g1, b1, r2, g2, b2}) if (p) *p = 1;
        return 0;
    });
    reg(cg, "_CGSetDisplayTransferByFormula", [](uint32_t, float, float, float, float, float, float, float, float, float) -> int32_t { return 0; });
    static loader::SymbolResolver* s_resolver = nullptr;
    s_resolver = &resolver;
    reg(cg, "_CGDisplayCurrentMode", [](uint32_t) -> void* { return display_mode(*s_resolver); });
    reg(cg, "_CGDisplayAvailableModes", [](uint32_t) -> void* {
        static void* const s_all = msg(msg(objc::lookup_class("NSArray"), "arrayWithObject:", display_mode(*s_resolver)), "retain");
        return s_all;
    });
    // The depth comes before the size in both.
    reg(cg, "_CGDisplayBestModeForParameters", [](uint32_t, uint64_t depth, uint64_t width, uint64_t height, uint32_t* exact) -> void* {
        if (exact) *exact = display_mode_exact(display_mode_values(*s_resolver), width, height, depth, 0.0, false) ? 1 : 0;
        return display_mode(*s_resolver);
    });
    reg(cg, "_CGDisplayBestModeForParametersAndRefreshRate", [](uint32_t, uint64_t depth, uint64_t width, uint64_t height, double rate, uint32_t* exact) -> void* {
        if (exact) *exact = display_mode_exact(display_mode_values(*s_resolver), width, height, depth, rate, true) ? 1 : 0;
        return display_mode(*s_resolver);
    });
    reg(cg, "_CGDisplaySwitchToMode", [](uint32_t, const void*) -> int32_t { return 0; });
    reg(cg, "_CGEventPost", [](uint32_t, void*) {});
    reg(cg, "_CGContextScaleCTM", [](void*, double, double) {});
    reg(cg, "_CGContextSetRGBFillColor", [](void*, double, double, double, double) {});
    for (const char* name : {"_CGContextClearRect", "_CGContextFillRect"}) reg(cg, name, [](void*, NSRectD) {});
    reg(cg, "_CGContextTranslateCTM", [](void*, double, double) {});
    reg(cg, "_CGWindowListCopyWindowInfo", [](uint32_t, uint32_t) -> void* { return msg(objc::lookup_class("NSMutableArray"), "new"); });
    resolver.register_host_library_symbol(cg, "_kCGWindowOwnerName", new void*(cf_make_string("kCGWindowOwnerName")));
    resolver.register_host_library_symbol(cf, "_NSURLIsRegularFileKey", new void*(cf_make_string("NSURLIsRegularFileKey")));

    // what is in the brackets of the text stays as it is written: the arguments behind it are not looked at
    for (const char* name : {"_NSRunAlertPanel", "_NSRunCriticalAlertPanel", "_NSRunInformationalAlertPanel"}) {
        reg(ak, name, [](const void* title, const void* text, const void* first, const void* second, const void* third) -> long {
            if (!second && !third) return alert("NSRunAlertPanel", title, text);
            void* const a = msg(objc::lookup_class("NSAlert"), "new");  // the player chooses
            msg<void>(a, "setMessageText:", title), msg<void>(a, "setInformativeText:", text);
            std::vector<long> answers = {1};  // NSAlertDefaultReturn, NSAlertAlternateReturn, NSAlertOtherReturn
            msg(a, "addButtonWithTitle:", first ? first : cf_make_string("OK"));
            if (second) msg(a, "addButtonWithTitle:", second), answers.push_back(0);
            if (third) msg(a, "addButtonWithTitle:", third), answers.push_back(-1);
            const long chosen = msg<long>(a, "runModal") - 1000;
            objc::release_object(static_cast<objc::ObjcObject*>(a));
            return answers[static_cast<size_t>(chosen)];
        });
    }
    for (const char* name : {"_NSBeginAlertSheet", "_NSBeginCriticalAlertSheet", "_NSBeginInformationalAlertSheet"}) {
        reg(ak, name, [](const void* title, const void*, const void*, const void*, void*, void* delegate, objc::SEL ended, objc::SEL,
                         void* context, const void* text) {
            alert("NSBeginAlertSheet", title, text);
            if (delegate && ended) {
                reinterpret_cast<void (*)(void*, objc::SEL, void*, long, void*)>(&objc::mlr_objc_msgSend)(delegate, ended, nullptr, 1, context);
            }
        });
    }

    reg(cf, "_CFShow", [](const void* o) { MLR_LOGI(kTag, "CFShow: %s", o ? cf_string_utf8(msg(o, "description")).c_str() : "(null)"); });
    reg(cf, "_CFBundleUnloadExecutable", [](void*) {});
    // the audio graph's first calls, which ask for a node's class data as well: there is none
    reg("AudioToolbox", "_AUGraphNewNode", [](void* graph, const void* what, uint32_t, const void*, int32_t* node) -> int32_t {
        const auto add = reinterpret_cast<int32_t (*)(void*, const void*, int32_t*)>(s_resolver->find_any("_AUGraphAddNode"));
        return add ? add(graph, what, node) : kParamErr;
    });
    reg("AudioToolbox", "_AUGraphGetNodeInfo", [](void* graph, int32_t node, void* what, uint32_t* size, void** data, void** unit) -> int32_t {
        const auto ask = reinterpret_cast<int32_t (*)(void*, int32_t, void*, void**)>(s_resolver->find_any("_AUGraphNodeInfo"));
        if (size) *size = 0;
        if (data) *data = nullptr;
        return ask ? ask(graph, node, what, unit) : kParamErr;
    });
    reg(cf, "_CFBundleGetAllBundles", []() -> void* {
        static void* const s_all = msg(msg(objc::lookup_class("NSArray"), "arrayWithObject:", main_bundle()), "retain");
        return s_all;
    });
    reg(cf, "_CFStringCreateFromExternalRepresentation", [](void* alloc, const void* data, uint32_t encoding) -> void* {
        auto make = reinterpret_cast<void* (*)(void*, const uint8_t*, long, uint32_t, bool)>(s_resolver->find("CoreFoundation", "_CFStringCreateWithBytes"));
        if (!data || !make) return nullptr;
        return make(alloc, msg<const uint8_t*>(data, "bytes"), msg<long>(data, "length"), encoding, true);
    });
    reg(cf, "_CFStringCreateWithSubstring", [](void*, const void* s, long at, long length) -> void* {
        if (!s || at < 0 || length < 0 || at + length > msg<long>(s, "length")) return nullptr;
        objc::AutoreleasePoolScope pool;  // nothing of it stays in the caller's pool
        return msg(msg(s, "substringWithRange:", at, length), "retain");
    });
    reg(cf, "_CFURLGetFSRef", [](const void* url, uint8_t* ref) -> uint8_t {
        const void* const path = url ? msg(url, "path") : nullptr;
        return path && files::make_ref(cf_string_utf8(path).c_str(), ref, nullptr) == 0;
    });
    reg(cf, "_CFRunLoopGetTypeID", []() -> uint64_t {
        auto type_of = reinterpret_cast<uint64_t (*)(const void*)>(s_resolver->find("CoreFoundation", "_CFGetTypeID"));
        return type_of ? type_of(current_run_loop()) : 0;
    });

    // The first calls to ask for a symbol by name (deprecated since 10.5): an NSSymbol is the address itself. resolve(), not
    // find(): the OpenGL functions, which old games ask for this way, are in no table before their first use.
    reg(sys, "_NSIsSymbolNameDefined", [](const char* name) -> uint32_t { return name && s_resolver->resolve("", name, true) ? 1 : 0; });
    reg(sys, "_NSLookupAndBindSymbol", [](const char* name) -> void* { return name ? s_resolver->resolve("", name, true) : nullptr; });
    reg(sys, "_NSAddressOfSymbol", [](void* symbol) -> void* { return symbol; });
    // The module a symbol is in: the symbol stands for that too, and the library's path is found by its address.
    reg(sys, "_NSModuleForSymbol", [](void* symbol) -> void* { return symbol; });
    for (const char* name : {"_NSLibraryNameForModule", "_NSNameOfModule"}) {
        reg(sys, name, [](void* module) -> const char* {
            struct { const char* file; void* base; const char* symbol; void* at; } found{};
            const auto look = reinterpret_cast<int (*)(const void*, void*)>(s_resolver->find("", "_dladdr"));
            return look && module && look(module, &found) && found.file ? found.file : "";
        });
    }
    // The same for one library: LWJGL 2 opens the OpenAL of its game so. What is handed out for the library is what dlopen
    // answers, which dlsym takes back.
    static void* (*const s_symbol)(void*, const char*) = [](void* image, const char* name) -> void* {
        const auto look = reinterpret_cast<void* (*)(void*, const char*)>(s_resolver->find("", "_dlsym"));
        return look && image && name ? look(image, name[0] == '_' ? name + 1 : name) : nullptr;
    };
    reg(sys, "_NSAddImage", [](const char* path, uint32_t) -> void* {
        const auto open = reinterpret_cast<void* (*)(const char*, int)>(s_resolver->find("", "_dlopen"));
        return open && path ? open(path, 0x9 /* RTLD_LAZY | RTLD_GLOBAL */) : nullptr;
    });
    reg(sys, "_NSLookupSymbolInImage", [](void* image, const char* name, uint32_t) -> void* { return s_symbol(image, name); });
    reg(sys, "_NSIsSymbolNameDefinedInImage", [](void* image, const char* name) -> uint32_t { return s_symbol(image, name) ? 1 : 0; });

    reg(sys, "_get_etext", []() -> uint64_t { return segment_end(*s_resolver, "__TEXT"); });
    reg(sys, "_get_edata", []() -> uint64_t { return segment_end(*s_resolver, "__DATA"); });
    reg(sys, "_get_end", []() -> uint64_t { return segment_end(*s_resolver, nullptr); });
    // what a class of the old layout names where the methods it was last sent would be
    static uint64_t s_no_methods[2] = {};
    resolver.register_host_library_symbol("libobjc.A.dylib", "__objc_empty_vtable", s_no_methods);

    // System V's semaphores and shared memory: Android has none
    reg(sys, "_semget", [](int, int, int) -> int { return no_system_v(); });
    reg(sys, "_semop", [](int, void*, size_t) -> int { return no_system_v(); });
    reg(sys, "_semctl", [](int, int, int, void*) -> int { return no_system_v(); });
    reg(sys, "_wordexp", [](const char*, void* out, int) -> int {
        if (out) std::memset(out, 0, 24);  // no words
        return 6;                          // WRDE_SYNTAX
    });
    reg(sys, "_wordfree", [](void*) {});
    static int s_h_errno = 0;
    resolver.register_host_library_symbol(sys, "_h_errno", &s_h_errno);
}

}  // namespace old_mac
