// AGL, OpenGL for Carbon's windows: the calls CGL's have taken the place of, over the same contexts and pixel formats, so that a
// program may take either from the other (aglGetCGLContext). Part of gl_context.cpp. macOS had it up to 10.15.
//
// There are no Carbon windows here: whatever is handed over to draw in, the picture fills the screen. Unity 4.3 makes the first of
// its contexts so, without a window, and ends when it gets no pixel format (99 Levels To Hell, 2027-01-01).
namespace agl {

enum : int32_t {
    kBufferSize = 2, kLevel = 3, kRgba = 4, kRedSize = 8, kGreenSize = 9, kBlueSize = 10, kAccumRed = 14, kAccumAlpha = 17,
    kPixelSize = 50, kVirtualScreen = 82, kVideoMemory = 120, kTextureMemory = 121,
};
thread_local CGLError t_error = kCGLNoError;  // the numbers are CGL's
uint8_t done(CGLError e) {
    if (e != kCGLNoError) t_error = e;
    return e == kCGLNoError;
}

// The attributes have CGL's numbers, but for the color, which has one for each of its parts.
PixelFormat* choose(const int32_t* attributes) {
    std::vector<int32_t> out;
    int32_t color = 0;
    for (const int32_t* a = attributes; a && *a; ++a) {
        const int32_t key = *a;
        const bool has_value = key == kBufferSize || key == kLevel || key == kPixelSize || key == kVirtualScreen ||
                               (key >= kPfaAuxBuffers && key <= kAccumAlpha) || takes_value(key);
        const int32_t value = has_value ? *++a : 0;
        if (key == kRedSize || key == kGreenSize || key == kBlueSize) {
            color += value;
        } else if (key == kBufferSize || key == kPixelSize) {
            color = std::max(color, value);
        } else if (key == kPfaAlphaSize || key == kPfaDepthSize || key == kPfaStencilSize || key == kPfaSampleBuffers || key == kPfaSamples) {
            out.insert(out.end(), {key, value});
        } else if (!has_value && key != kPfaAllRenderers && key != kRgba) {
            out.push_back(key);
        }
    }
    if (color > 0) out.insert(out.end(), {kPfaColorSize, color});
    out.push_back(0);
    return new_pixel_format(out.data());
}
PixelFormat* choose_for(const void*, int32_t, const int32_t* attributes) { return choose(attributes); }
uint8_t describe_format(PixelFormat* pf, int32_t key, int32_t* value) {
    if (!pf) return done(kCGLBadPixelFormat);
    if (!value) return done(kCGLBadValue);
    switch (key) {
    case kRgba: *value = 1; break;
    case kRedSize: case kGreenSize: case kBlueSize: *value = 8; break;
    case kBufferSize: case kPixelSize: *value = 32; break;
    case kLevel: case kVirtualScreen: *value = 0; break;
    default: *value = key >= kAccumRed && key <= kAccumAlpha ? 0 : describe(pf, key); break;
    }
    return 1;
}

Context* create(PixelFormat* pf, Context* share) {
    Context* c = nullptr;
    done(cgl_create_context(pf, share, &c));
    return c;
}
uint8_t destroy(Context* c) {
    if (c && t_current == c) make_current(nullptr);
    return done(c ? cgl_destroy_context(c) : kCGLBadContext);
}
// A Carbon window, a view, a port or the whole screen; none: the picture is shown nowhere.
uint8_t draw_in(Context* c, const void* where) {
    if (!c) return done(kCGLBadContext);
    if (!where) return done(cgl_clear_drawable(c));
    fill_screen(c);
    return 1;
}

void register_all(loader::SymbolResolver& resolver) {
    const auto reg = [&](const char* name, auto fn) {
        resolver.register_host_library_symbol("AGL", name, ::machlator::x86::host_fn(+fn));
    };
    reg("_aglChoosePixelFormat", &choose_for);
    reg("_aglCreatePixelFormat", &choose);
    reg("_aglDestroyPixelFormat", [](PixelFormat* pf) { release_pixel_format(pf); });
    reg("_aglNextPixelFormat", [](PixelFormat*) -> PixelFormat* { return nullptr; });
    reg("_aglDescribePixelFormat", &describe_format);
    reg("_aglGetCGLPixelFormat", [](PixelFormat* pf, void** out) -> uint8_t {
        if (out) *out = pf;
        return done(pf ? kCGLNoError : kCGLBadPixelFormat);
    });

    for (const char* name : {"_aglQueryRendererInfo", "_aglQueryRendererInfoForCGDirectDisplayIDs"}) {
        reg(name, [](const void*, int32_t) -> void* { return &g_renderer_info; });
    }
    reg("_aglNextRendererInfo", [](void*) -> void* { return nullptr; });
    reg("_aglDestroyRendererInfo", [](void*) {});
    reg("_aglDescribeRenderer", [](void* renderer, int32_t key, int32_t* value) -> uint8_t {
        const CGLError e = cgl_describe_renderer(renderer, 0, key, value);
        if (e == kCGLNoError && (key == kVideoMemory || key == kTextureMemory)) *value = 1 << 30;  // bytes
        return done(e);
    });

    reg("_aglCreateContext", &create);
    reg("_aglDestroyContext", &destroy);
    reg("_aglUpdateContext", [](Context* c) -> uint8_t { return done(cgl_update_context(c)); });
    reg("_aglSetCurrentContext", [](Context* c) -> uint8_t { return done(make_current(c)); });
    reg("_aglGetCurrentContext", []() -> Context* { return t_current; });
    reg("_aglGetCGLContext", [](Context* c, void** out) -> uint8_t {
        if (out) *out = c;
        return done(c ? kCGLNoError : kCGLBadContext);
    });
    for (const char* name : {"_aglSetDrawable", "_aglSetWindowRef", "_aglSetHIViewRef"}) reg(name, &draw_in);
    for (const char* name : {"_aglGetDrawable", "_aglGetWindowRef", "_aglGetHIViewRef"}) {
        reg(name, [](Context* c) -> void* { return c ? c->view : nullptr; });
    }
    reg("_aglSetFullScreen", [](Context* c, int32_t, int32_t, int32_t, int32_t) -> uint8_t { return draw_in(c, c); });
    reg("_aglSetOffScreen", [](Context*, int32_t, int32_t, int32_t, void*) -> uint8_t { return done(kCGLBadDrawable); });
    reg("_aglSwapBuffers", [](Context* c) { done(cgl_flush_drawable(c)); });
    reg("_aglSetVirtualScreen", [](Context* c, int32_t screen) -> uint8_t { return done(cgl_set_virtual_screen(c, screen)); });
    reg("_aglGetVirtualScreen", [](Context*) -> int32_t { return 0; });

    reg("_aglEnable", [](Context* c, uint32_t what) -> uint8_t { return done(cgl_enable(c, static_cast<int32_t>(what))); });
    reg("_aglDisable", [](Context* c, uint32_t what) -> uint8_t { return done(cgl_disable(c, static_cast<int32_t>(what))); });
    reg("_aglIsEnabled", [](Context* c, uint32_t what) -> uint8_t {
        int32_t on = 0;
        done(cgl_is_enabled(c, static_cast<int32_t>(what), &on));
        return on != 0;
    });
    reg("_aglSetInteger", [](Context* c, uint32_t what, const int32_t* v) -> uint8_t { return done(cgl_set_parameter(c, static_cast<int32_t>(what), v)); });
    reg("_aglGetInteger", [](Context* c, uint32_t what, int32_t* v) -> uint8_t { return done(cgl_get_parameter(c, static_cast<int32_t>(what), v)); });

    reg("_aglGetVersion", &cgl_get_version);
    reg("_aglConfigure", [](uint32_t, uint32_t) -> uint8_t { return 1; });
    reg("_aglGetError", []() -> uint32_t { return static_cast<uint32_t>(std::exchange(t_error, kCGLNoError)); });
    reg("_aglErrorString", [](uint32_t e) -> const char* { return cgl_error_string(static_cast<CGLError>(e)); });
    reg("_aglResetLibrary", []() -> int32_t { return 0; });
}

}  // namespace agl

void register_agl(loader::SymbolResolver& resolver) { agl::register_all(resolver); }
