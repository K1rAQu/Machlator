// Part of metal_runtime.cpp: MTLArgumentEncoder (argument buffers written by the CPU).
// Included there, inside namespace machlator::gfx::metal and its anonymous namespace, after the shader library and
// PSO library parts: it is not a translation unit of its own and relies on everything defined above the include.
//
// Resident Evil Village (0.2.57): every shader reads its resources through one argument buffer (SPIRV-Cross's
// spvDescriptorSetBuffer0 at [[buffer(0)]]) that the game fills with -[MTLFunction newArgumentEncoderWithBufferIndex:]
// and setTexture: / setBuffer: / setSamplerState:. Without the encoder those buffers stayed zero and every pass of
// every frame wrote zeros: a black screen (frame probe 583, 0.2.56).
//
// The translator reads an argument buffer as plain memory: a texture or sampler member is its gpuResourceID (the
// bindless slot, air_lower_textures.cpp), a buffer member its gpuAddress - the Tier 2 layout games that write
// those ids themselves already use. The encoder writes the same values at the offsets the function's AIR names
// (air.struct_type_info of its air.indirect_buffer, air_argument_buffer_layout); [[id(n)]] is the member's
// air.location_index, and element i of an array member has id + i, one element size after element i - 1.
namespace argenc {

struct ReflMember : objc::ObjcObject {
    void* ns_name = nullptr;
    uint64_t offset = 0;
    uint64_t argument_index = 0;
    uint64_t data_type = 0;
};

struct ReflStruct : objc::ObjcObject {
    void* members_arr = nullptr;
};

struct ReflArgument : objc::ObjcObject {
    void* ns_name = nullptr;
    uint64_t index = 0;
    uint64_t buffer_data_size = 0;
    uint64_t buffer_alignment = 8;
    ReflStruct* struct_type = nullptr;
};

struct Layout {
    std::string fn_name;
    uint32_t buffer_index = 0;
    uint32_t size = 0, align = 8;
    std::vector<air::AirParamMeta::ArgBufMember> members;
    mutable std::atomic<ReflArgument*> refl{nullptr};
};

struct Encoder : objc::ObjcObject {
    std::shared_ptr<const Layout> layout;
    MlrMTLBuffer* buffer = nullptr;  // retained
    uint64_t offset = 0;
    ~Encoder() {
        if (buffer) objc::release_object(buffer);
    }
};

objc::ObjcClass* g_cls = nullptr;
objc::ObjcClass* g_cls_refl_arg = nullptr;
objc::ObjcClass* g_cls_refl_struct = nullptr;
objc::ObjcClass* g_cls_refl_member = nullptr;
std::mutex g_mtx;
std::unordered_map<uint64_t, std::shared_ptr<const Layout>> g_layouts;  // guarded by g_mtx
std::atomic<uint64_t> g_created{0}, g_writes{0}, g_misses{0};

// Builds (once per cached Layout) the MTLArgument / MTLStructType / MTLStructMember reflection tree returned via
// -[MTLFunction newArgumentEncoderWithBufferIndex:reflection:]. No Man's Sky's createFunction hashes each member's
// -name and records its -argumentIndex into a lookup table; when *refl was nil the table stayed empty, so the engine
// never wrote a single uniform, texture or sampler into any argument buffer and every draw rendered nothing.
ReflArgument* ensure_reflection(const Layout& l) {
    if (ReflArgument* r = l.refl.load(std::memory_order_acquire)) return r;
    std::lock_guard lock(g_mtx);
    if (ReflArgument* r = l.refl.load(std::memory_order_relaxed)) return r;
    auto* arr_cls = objc::lookup_class("NSMutableArray");
    void* arr = arr_cls ? objc::mlr_objc_msgSend(arr_cls, objc::register_selector("alloc")) : nullptr;
    if (arr) arr = objc::mlr_objc_msgSend(arr, objc::register_selector("init"));
    if (arr && g_cls_refl_member) {
        const objc::SEL add_sel = objc::register_selector("addObject:");
        for (const auto& m : l.members) {
            auto* rm = static_cast<ReflMember*>(objc::alloc_object(g_cls_refl_member, sizeof(ReflMember)));
            rm->ns_name = frameworks::cf_make_string(m.name.c_str());
            rm->offset = m.offset;
            rm->argument_index = (m.id == UINT32_MAX) ? 0u : static_cast<uint64_t>(m.id);
            rm->data_type = (m.kind == "air.texture") ? 58u : (m.kind == "air.sampler") ? 59u :
                            (m.kind == "air.buffer") ? 60u : 0u;
            objc::mlr_objc_msgSend(arr, add_sel, rm);
            objc::release_object(rm);
        }
    }
    auto* st = static_cast<ReflStruct*>(objc::alloc_object(g_cls_refl_struct, sizeof(ReflStruct)));
    st->members_arr = arr;
    auto* arg = static_cast<ReflArgument*>(objc::alloc_object(g_cls_refl_arg, sizeof(ReflArgument)));
    arg->ns_name = frameworks::cf_make_string(l.fn_name.c_str());
    arg->index = l.buffer_index;
    arg->buffer_data_size = l.size;
    arg->buffer_alignment = l.align;
    arg->struct_type = st;
    l.refl.store(arg, std::memory_order_release);
    return arg;
}

uint64_t fnv1a(const uint8_t* p, size_t n, uint64_t h = 1469598103934665603ULL) {
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ULL;
    return h;
}

// The layout of `fn`'s argument buffer at `index`, decoded once per function bitcode and index.
std::shared_ptr<const Layout> layout_of(MlrMTLFunction* fn, uint32_t index) {
    if (!fn || fn->is_passthrough) return nullptr;
    MetallibFunction tmp;
    const MetallibFunction* src = &fn->meta;
    if (fn->meta.bitcode.empty()) {
        std::string dir;
        {
            std::lock_guard dl(g_dump_mtx);
            dir = g_debug_opts.pso_library_dir;
        }
        if (!fn->lib_key || !psolib_load_fn(dir, fn->lib_key, tmp)) {
            MLR_LOGW(kTag, "MTLArgumentEncoder: the AIR of '%s' is no longer held and not in the PSO library: no encoder "
                     "for buffer %u", fn->meta.name.c_str(), index);
            return nullptr;
        }
        tmp.name = fn->meta.name;
        tmp.stage = fn->meta.stage;
        src = &tmp;
    }
    const uint64_t key = fnv1a(src->bitcode.data(), src->bitcode.size(), fnv1a(reinterpret_cast<const uint8_t*>(&index),
                                                                                sizeof(index)));
    {
        std::lock_guard lock(g_mtx);
        if (auto it = g_layouts.find(key); it != g_layouts.end()) return it->second;
    }
    air::AirParamMeta pm;
    std::string err;
    if (!air::air_argument_buffer_layout(*src, index, pm, err)) {
        MLR_LOGW(kTag, "MTLArgumentEncoder for '%s' buffer %u: %s (nil returned)", fn->meta.name.c_str(), index,
                 err.c_str());
        return nullptr;
    }
    auto l = std::make_shared<Layout>();
    l->fn_name = fn->meta.name;
    l->buffer_index = index;
    l->size = pm.arg_size;
    l->align = pm.arg_align ? pm.arg_align : 8;
    l->members = std::move(pm.arg_members);
    for (const auto& m : l->members) l->size = std::max(l->size, m.offset + m.size * m.count);
    static std::atomic<uint32_t> s_logs{0};
    if (s_logs.fetch_add(1, std::memory_order_relaxed) < 6) {
        std::string s;
        for (const auto& m : l->members) {
            char b[96];
            if (m.id == UINT32_MAX) {
                std::snprintf(b, sizeof(b), " %s@%u(%u)", m.name.c_str(), m.offset, m.size);
            } else {
                std::snprintf(b, sizeof(b), " [%u%s%u]%s:%s@%u(%u)", m.id, m.count > 1 ? "+" : "", m.count > 1 ? m.count : 0,
                              m.kind.size() > 4 ? m.kind.c_str() + 4 : m.kind.c_str(), m.name.c_str(), m.offset, m.size);
            }
            if (s.size() < 900) s += b;
        }
        MLR_LOGI(kTag, "MTLArgumentEncoder layout of '%s' buffer %u: %u bytes, align %u, %zu members:%s",
                 l->fn_name.c_str(), index, l->size, l->align, l->members.size(), s.c_str());
    }
    std::lock_guard lock(g_mtx);
    return g_layouts.emplace(key, std::move(l)).first->second;
}

// Address of [[id(id)]] in the bound argument buffer, nullptr (logged) when the layout has no such id.
uint8_t* slot_of(Encoder* e, uint64_t id, const char* what) {
    if (!e || !e->layout || !e->buffer) return nullptr;
    for (const auto& m : e->layout->members) {
        if (m.id == UINT32_MAX || id < m.id || id >= static_cast<uint64_t>(m.id) + m.count) continue;
        const uint64_t elem = m.size;
        const uint64_t off = e->offset + m.offset + (id - m.id) * elem;
        auto* base = static_cast<uint8_t*>(e->buffer->vk_buf.mapped);
        if (!base || off + std::min<uint64_t>(elem, 8) > e->buffer->vk_buf.size) {
            g_misses.fetch_add(1, std::memory_order_relaxed);
            if (log_first_time("argenc.unmapped")) {
                MLR_LOGW(kTag, "MTLArgumentEncoder (%s buffer %u): %s at id %llu lands outside the CPU mapping of the "
                         "argument buffer (offset %llu, length %llu, mapped %d): dropped",
                         e->layout->fn_name.c_str(), e->layout->buffer_index, what, static_cast<unsigned long long>(id),
                         static_cast<unsigned long long>(off), static_cast<unsigned long long>(e->buffer->vk_buf.size),
                         base ? 1 : 0);
            }
            return nullptr;
        }
        g_writes.fetch_add(1, std::memory_order_relaxed);
        return base + off;
    }
    g_misses.fetch_add(1, std::memory_order_relaxed);
    static std::atomic<uint32_t> s_logs{0};
    if (s_logs.fetch_add(1, std::memory_order_relaxed) < 16) {
        MLR_LOGW(kTag, "MTLArgumentEncoder (%s buffer %u): %s at id %llu, which its argument buffer does not have: "
                 "dropped", e->layout->fn_name.c_str(), e->layout->buffer_index, what,
                 static_cast<unsigned long long>(id));
    }
    return nullptr;
}

void put64(Encoder* e, uint64_t id, uint64_t v, const char* what) {
    if (uint8_t* p = slot_of(e, id, what)) std::memcpy(p, &v, sizeof(v));
}

// The resource's gpuResourceID (textures and sampler states answer it with their bindless slot id).
uint64_t resource_id(void* o) {
    static const objc::SEL sel = objc::register_selector("gpuResourceID");
    if (!o) return 0;
    return reinterpret_cast<uint64_t (*)(void*, objc::SEL)>(&objc::mlr_objc_msgSend)(o, sel);
}
uint64_t tex_id(void* t) { return resource_id(t); }
uint64_t smp_id(void* s) { return resource_id(s); }
uint64_t buf_addr(void* b, uint64_t off) {
    return b ? static_cast<MlrMTLBuffer*>(b)->vk_buf.device_address + off : 0;
}

void* new_encoder(MlrMTLFunction* fn, uint64_t index) {
    auto l = layout_of(fn, static_cast<uint32_t>(index));
    if (!l) return nullptr;
    auto* e = objc::make_object<Encoder>(g_cls);
    e->layout = std::move(l);
    const uint64_t n = g_created.fetch_add(1, std::memory_order_relaxed) + 1;
    if ((n & (n - 1)) == 0 && n >= 64) {
        size_t layouts = 0;
        {
            std::lock_guard lock(g_mtx);
            layouts = g_layouts.size();
        }
        MLR_LOGI(kTag, "MTLArgumentEncoder: %llu encoders made, %zu layouts, %llu members written, %llu dropped",
                 static_cast<unsigned long long>(n), layouts,
                 static_cast<unsigned long long>(g_writes.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(g_misses.load(std::memory_order_relaxed)));
    }
    return e;
}

void register_classes(objc::ObjcClass* nsobj) {
    g_cls = objc::register_class("MlrMTLArgumentEncoder", nsobj, sizeof(Encoder));
    g_cls_refl_member = objc::register_class("MlrMTLStructMember", nsobj, sizeof(ReflMember));
    g_cls_refl_struct = objc::register_class("MlrMTLStructType", nsobj, sizeof(ReflStruct));
    g_cls_refl_arg = objc::register_class("MlrMTLArgument", nsobj, sizeof(ReflArgument));
    using objc::IMP;
    objc::register_method(g_cls_refl_member, "name",
        reinterpret_cast<IMP>(+[](ReflMember* m, objc::SEL) -> void* { return m ? m->ns_name : nullptr; }));
    objc::register_method(g_cls_refl_member, "offset",
        reinterpret_cast<IMP>(+[](ReflMember* m, objc::SEL) -> uint64_t { return m ? m->offset : 0; }));
    objc::register_method(g_cls_refl_member, "argumentIndex",
        reinterpret_cast<IMP>(+[](ReflMember* m, objc::SEL) -> uint64_t { return m ? m->argument_index : 0; }));
    objc::register_method(g_cls_refl_member, "dataType",
        reinterpret_cast<IMP>(+[](ReflMember* m, objc::SEL) -> uint64_t { return m ? m->data_type : 0; }));
    objc::register_method(g_cls_refl_struct, "members",
        reinterpret_cast<IMP>(+[](ReflStruct* s, objc::SEL) -> void* { return s ? s->members_arr : nullptr; }));
    objc::register_method(g_cls_refl_arg, "name",
        reinterpret_cast<IMP>(+[](ReflArgument* a, objc::SEL) -> void* { return a ? a->ns_name : nullptr; }));
    objc::register_method(g_cls_refl_arg, "type",
        reinterpret_cast<IMP>(+[](ReflArgument*, objc::SEL) -> uint64_t { return 0; }));  // MTLArgumentTypeBuffer
    objc::register_method(g_cls_refl_arg, "index",
        reinterpret_cast<IMP>(+[](ReflArgument* a, objc::SEL) -> uint64_t { return a ? a->index : 0; }));
    objc::register_method(g_cls_refl_arg, "access",
        reinterpret_cast<IMP>(+[](ReflArgument*, objc::SEL) -> uint64_t { return 0; }));  // MTLArgumentAccessReadOnly
    objc::register_method(g_cls_refl_arg, "isActive",
        reinterpret_cast<IMP>(+[](ReflArgument*, objc::SEL) -> bool { return true; }));
    objc::register_method(g_cls_refl_arg, "bufferDataSize",
        reinterpret_cast<IMP>(+[](ReflArgument* a, objc::SEL) -> uint64_t { return a ? a->buffer_data_size : 0; }));
    objc::register_method(g_cls_refl_arg, "bufferAlignment",
        reinterpret_cast<IMP>(+[](ReflArgument* a, objc::SEL) -> uint64_t { return a ? a->buffer_alignment : 8; }));
    objc::register_method(g_cls_refl_arg, "bufferDataType",
        reinterpret_cast<IMP>(+[](ReflArgument*, objc::SEL) -> uint64_t { return 1; }));  // MTLDataTypeStruct
    objc::register_method(g_cls_refl_arg, "bufferStructType",
        reinterpret_cast<IMP>(+[](ReflArgument* a, objc::SEL) -> void* { return a ? a->struct_type : nullptr; }));
    objc::register_method(g_cls_function, "newArgumentEncoderWithBufferIndex:",
        reinterpret_cast<IMP>(+[](MlrMTLFunction* fn, objc::SEL, uint64_t index) -> void* { return new_encoder(fn, index); }));
    objc::register_method(g_cls_function, "newArgumentEncoderWithBufferIndex:reflection:",
        reinterpret_cast<IMP>(+[](MlrMTLFunction* fn, objc::SEL, uint64_t index, void** refl) -> void* {
            auto* e = static_cast<Encoder*>(new_encoder(fn, index));
            if (refl) *refl = (e && e->layout) ? ensure_reflection(*e->layout) : nullptr;
            return e;
        }));
    objc::register_method(g_cls, "encodedLength", reinterpret_cast<IMP>(+[](Encoder* e, objc::SEL) -> uint64_t {
        return e && e->layout ? e->layout->size : 0;
    }));
    objc::register_method(g_cls, "alignment", reinterpret_cast<IMP>(+[](Encoder* e, objc::SEL) -> uint64_t {
        return e && e->layout ? e->layout->align : 8;
    }));
    objc::register_method(g_cls, "device", reinterpret_cast<IMP>(+[](Encoder*, objc::SEL) -> void* { return g_default_device; }));
    objc::register_method(g_cls, "label", reinterpret_cast<IMP>(+[](Encoder*, objc::SEL) -> void* { return nullptr; }));
    objc::register_method(g_cls, "setLabel:", reinterpret_cast<IMP>(&objc::unkept_arg_method));
    objc::register_method(g_cls, "setArgumentBuffer:offset:",
        reinterpret_cast<IMP>(+[](Encoder* e, objc::SEL, MlrMTLBuffer* b, uint64_t off) {
            if (!e) return;
            if (b) objc::retain_object(b);
            if (e->buffer) objc::release_object(e->buffer);
            e->buffer = b;
            e->offset = off;
        }));
    objc::register_method(g_cls, "setArgumentBuffer:startOffset:arrayElement:",
        reinterpret_cast<IMP>(+[](Encoder* e, objc::SEL, MlrMTLBuffer* b, uint64_t start, uint64_t elem) {
            if (!e || !e->layout) return;
            if (b) objc::retain_object(b);
            if (e->buffer) objc::release_object(e->buffer);
            e->buffer = b;
            const uint64_t a = std::max<uint64_t>(1, e->layout->align);
            e->offset = start + elem * ((e->layout->size + a - 1) / a * a);
        }));
    objc::register_method(g_cls, "setTexture:atIndex:",
        reinterpret_cast<IMP>(+[](Encoder* e, objc::SEL, void* t, uint64_t i) { put64(e, i, tex_id(t), "texture"); }));
    objc::register_method(g_cls, "setTextures:withRange:",
        reinterpret_cast<IMP>(+[](Encoder* e, objc::SEL, void* const* ts, NSRange r) {
            for (uint64_t k = 0; k < r.length; ++k) put64(e, r.location + k, tex_id(ts ? ts[k] : nullptr), "texture");
        }));
    objc::register_method(g_cls, "setSamplerState:atIndex:",
        reinterpret_cast<IMP>(+[](Encoder* e, objc::SEL, void* s, uint64_t i) { put64(e, i, smp_id(s), "sampler"); }));
    objc::register_method(g_cls, "setSamplerStates:withRange:",
        reinterpret_cast<IMP>(+[](Encoder* e, objc::SEL, void* const* ss, NSRange r) {
            for (uint64_t k = 0; k < r.length; ++k) put64(e, r.location + k, smp_id(ss ? ss[k] : nullptr), "sampler");
        }));
    objc::register_method(g_cls, "setBuffer:offset:atIndex:",
        reinterpret_cast<IMP>(+[](Encoder* e, objc::SEL, void* b, uint64_t off, uint64_t i) {
            put64(e, i, buf_addr(b, off), "buffer");
        }));
    objc::register_method(g_cls, "setBuffers:offsets:withRange:",
        reinterpret_cast<IMP>(+[](Encoder* e, objc::SEL, void* const* bs, const uint64_t* offs, NSRange r) {
            for (uint64_t k = 0; k < r.length; ++k) {
                put64(e, r.location + k, buf_addr(bs ? bs[k] : nullptr, offs ? offs[k] : 0), "buffer");
            }
        }));
    // Inline constants ([[id(n)]] data members): the game writes them through the returned pointer.
    objc::register_method(g_cls, "constantDataAtIndex:",
        reinterpret_cast<IMP>(+[](Encoder* e, objc::SEL, uint64_t i) -> void* { return slot_of(e, i, "constant data"); }));
    // Nested argument buffers and indirect command buffers: not met yet (Resident Evil Village encodes flat
    // descriptor sets); logged with the game's call site when a game uses them.
    objc::register_method(g_cls, "newArgumentEncoderForBufferAtIndex:",
        reinterpret_cast<IMP>(+[](Encoder* e, objc::SEL, uint64_t i) -> void* {
            MLR_LOGW(kTag, "MTLArgumentEncoder (%s): newArgumentEncoderForBufferAtIndex:%llu (nested argument buffer) "
                     "not implemented: nil (caller %p)", e && e->layout ? e->layout->fn_name.c_str() : "?",
                     static_cast<unsigned long long>(i), __builtin_return_address(0));
            return nullptr;
        }));
    for (const char* sel : {"setIndirectCommandBuffer:atIndex:", "setRenderPipelineState:atIndex:",
                            "setComputePipelineState:atIndex:", "setAccelerationStructure:atIndex:",
                            "setVisibleFunctionTable:atIndex:", "setIntersectionFunctionTable:atIndex:"}) {
        objc::register_method(g_cls, sel, reinterpret_cast<IMP>(+[](Encoder* e, objc::SEL s, void* v, uint64_t i) {
            if (!v) return;
            static std::atomic<uint32_t> n{0};
            if (n.fetch_add(1, std::memory_order_relaxed) < 8) {
                MLR_LOGW(kTag, "MTLArgumentEncoder (%s): %s id %llu not implemented: dropped (caller %p)",
                         e && e->layout ? e->layout->fn_name.c_str() : "?", s ? s : "?",
                         static_cast<unsigned long long>(i), __builtin_return_address(0));
            }
        }));
    }
}

}  // namespace argenc
