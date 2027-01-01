// Generated vertex and control stages of a Metal tessellation draw (see metal_tess.hpp).

#include "metal_tess.hpp"

#include <algorithm>

#include "metal_shaders.hpp"

namespace machlator::gfx::metal {

namespace {

// SPIR-V numbers used here.
constexpr uint32_t kInput = 1, kOutput = 3, kPushConstant = 9, kPsb = 5349;
constexpr uint32_t kDecBlock = 2, kDecBuiltIn = 11, kDecPatch = 15, kDecLocation = 30, kDecOffset = 35;
constexpr uint32_t kOpLoad = 61, kOpStore = 62, kOpAccessChain = 65, kOpBranch = 249,
                   kOpBranchConditional = 250, kOpSelectionMerge = 247, kOpReturn = 253, kOpExtInst = 12,
                   kOpIAdd = 128, kOpISub = 130, kOpIMul = 132, kOpUConvert = 113, kOpShiftLeft = 196,
                   kOpBitwiseOr = 197, kOpIEqual = 170, kOpSelect = 169, kOpConvertUToPtr = 120,
                   kOpCompositeExtract = 81, kOpFOrdGreaterThan = 186;

struct Common {
    SpirvBuilder spv;
    uint32_t t_void = 0, t_bool = 0, t_u32 = 0, t_i32 = 0, t_f32 = 0, t_u64 = 0;
    uint32_t t_vec4[3]{};  // float, uint, sint

    Common() {
        t_void = spv.type_void();
        t_bool = spv.type_bool();
        t_u32 = spv.type_int(32, 0);
        t_i32 = spv.type_int(32, 1);
        t_f32 = spv.type_float(32);
        t_vec4[0] = spv.type_vector(t_f32, 4);
        t_vec4[1] = spv.type_vector(t_u32, 4);
        t_vec4[2] = spv.type_vector(t_i32, 4);
    }
    uint32_t kind(const TessPipelineConfig& cfg, uint32_t loc) const {
        const uint32_t bit = 1u << loc;
        return (cfg.int_mask & bit) ? ((cfg.sint_mask & bit) ? 2u : 1u) : 0u;
    }
    uint32_t var(uint32_t storage, uint32_t type, uint32_t loc_or_builtin, bool builtin) {
        const uint32_t v = spv.add_variable(spv.type_pointer(storage, type), storage);
        spv.add_decorate(v, builtin ? kDecBuiltIn : kDecLocation, {loc_or_builtin});
        return v;
    }
    uint32_t op(uint16_t opcode, uint32_t type, std::vector<uint32_t> args) {
        const uint32_t id = spv.alloc_id();
        args.insert(args.begin(), {type, id});
        spv.emit_op(opcode, args);
        return id;
    }
};

// MLR_MENDS_BEGIN
uint32_t patch_mask(const TessPipelineConfig& cfg) {
    uint32_t mask = 0;
    for (size_t i = 0; cfg.patch && i < cfg.patch->size(); ++i) mask |= 1u << ((*cfg.patch)[i].location & 31);
    return mask;
}

// The value of one attribute of the patch in the control stage: the element's words, then its lanes as the format has them.
struct PatchFetch {
    Common& c;
    uint32_t glsl = 0;
    uint32_t args = 0;      // the vertex stage's StageArgs; for such a pipeline all its buffers are in it (enc_draw_patches_impl)
    uint32_t null_bda = 0;
    uint32_t patch = 0;     // patchStart + PrimitiveId, 64 bits

    uint32_t u32(uint32_t v) { return c.spv.const_u32(v); }
    uint32_t u64(uint64_t v) { return c.spv.const_u64(v); }
    uint32_t pick(uint32_t type, uint32_t cond, uint32_t yes, uint32_t no) { return c.op(kOpSelect, type, {cond, yes, no}); }
    uint32_t load(uint32_t type, uint32_t addr, uint32_t align) {
        const uint32_t p = c.op(kOpConvertUToPtr, c.spv.type_pointer(kPsb, type), {addr});
        return c.op(kOpLoad, type, {p, 0x2 /* Aligned */, align});
    }
    uint32_t add(uint32_t type, uint32_t a, uint32_t b) { return c.op(kOpIAdd, type, {a, b}); }

    uint32_t value(const TessPatchAttribute& a, uint32_t type, uint32_t kind) {
        if (a.components == 0) return c.spv.const_null(type);
        const uint32_t buffer = load(c.t_u64, add(c.t_u64, args, u64((a.buffer & 31u) * 8ull)), 8);
        uint32_t at = add(c.t_u64, buffer, u64(a.offset));
        if (!a.constant) at = add(c.t_u64, at, c.op(kOpIMul, c.t_u64, {patch, u64(a.stride)}));
        at = pick(c.t_u64, c.op(kOpIEqual, c.t_bool, {buffer, u64(0)}), null_bda, at);

        // The words of the element. One that does not begin on a word is put together from two each; never one past it is read.
        const uint32_t lane_bytes = a.kind <= 2 ? 4u : a.kind <= 6 ? 1u : 2u;
        const uint32_t bytes = a.components * lane_bytes, n = (bytes + 3) / 4;
        uint32_t w[4]{};
        if (((a.offset | (a.constant ? 0u : a.stride)) & 3u) == 0) {
            for (uint32_t k = 0; k < n; ++k) w[k] = load(c.t_u32, k ? add(c.t_u64, at, u64(4ull * k)) : at, 4);
        } else {
            const uint32_t skew = c.op(kOpUConvert, c.t_u32, {c.op(199 /* OpBitwiseAnd */, c.t_u64, {at, u64(3)})});
            at = c.op(199 /* OpBitwiseAnd */, c.t_u64, {at, u64(~3ull)});
            for (uint32_t k = 0; k < n; ++k) w[k] = load(c.t_u32, k ? add(c.t_u64, at, u64(4ull * k)) : at, 4);
            const uint32_t past = c.op(172 /* OpUGreaterThan */, c.t_bool, {add(c.t_u32, skew, u32(bytes)), u32(4 * n)});
            const uint32_t last = load(c.t_u32, pick(c.t_u64, past, add(c.t_u64, at, u64(4ull * n)), at), 4);
            const uint32_t down = c.op(kOpIMul, c.t_u32, {skew, u32(8)});
            const uint32_t up = c.op(199 /* OpBitwiseAnd */, c.t_u32, {c.op(kOpISub, c.t_u32, {u32(32), down}), u32(31)});
            const uint32_t whole = c.op(kOpIEqual, c.t_bool, {skew, u32(0)});
            for (uint32_t k = 0; k < n; ++k) {
                const uint32_t next = k + 1 < n ? w[k + 1] : last;
                const uint32_t joined = c.op(kOpBitwiseOr, c.t_u32, {c.op(194 /* OpShiftRightLogical */, c.t_u32, {w[k], down}),
                                                                      c.op(kOpShiftLeft, c.t_u32, {next, up})});
                w[k] = pick(c.t_u32, whole, w[k], joined);
            }
        }

        const bool sign = a.kind == 2 || a.kind == 4 || a.kind == 6 || a.kind == 8 || a.kind == 10;
        const auto field = [&](uint32_t word, uint32_t shift, uint32_t bits, bool extend) {
            return c.op(extend ? 202 /* OpBitFieldSExtract */ : 203 /* OpBitFieldUExtract */, c.t_u32, {word, u32(shift), u32(bits)});
        };
        const auto as_float = [&](uint32_t v, bool extend) { return c.op(extend ? 111 /* OpConvertSToF */ : 112 /* OpConvertUToF */, c.t_f32, {v}); };
        const auto unpack = [&](uint32_t inst, uint32_t lanes, uint32_t word, uint32_t lane) {
            const uint32_t t = lanes == 4 ? c.t_vec4[0] : c.spv.type_vector(c.t_f32, 2);
            return c.op(kOpCompositeExtract, c.t_f32, {c.op(kOpExtInst, t, {glsl, inst, word}), lane});
        };
        std::vector<uint32_t> lanes;
        for (uint32_t k = 0; k < 4; ++k) {
            uint32_t v = 0;
            if (kind != 0) {  // an integer field: the bits, small ones widened by the format's sign; missing lanes 0, 0, 0, 1
                v = k >= a.components ? u32(k == 3 ? 1 : 0)
                    : a.kind <= 2     ? w[k]
                    : a.kind <= 6     ? field(w[0], 8 * k, 8, sign)
                                      : field(w[k / 2], 16 * (k % 2), 16, sign);
            } else if (k >= a.components) {
                v = c.spv.const_f32(k == 3 ? 1.0f : 0.0f);
            } else if (a.packed == 1 || a.packed == 2) {
                const bool s = a.packed == 2;
                const float most = s ? (k == 3 ? 1.0f : 511.0f) : (k == 3 ? 3.0f : 1023.0f);
                v = c.op(133 /* OpFMul */, c.t_f32, {as_float(field(w[0], 10 * k, k == 3 ? 2 : 10, s), s), c.spv.const_f32(1.0f / most)});
                if (s) v = c.op(kOpExtInst, c.t_f32, {glsl, 40 /* FMax */, v, c.spv.const_f32(-1.0f)});
            } else {
                switch (a.kind) {
                    case 3: v = unpack(64 /* UnpackUnorm4x8 */, 4, w[0], a.packed == 3 && k < 3 ? 2 - k : k); break;
                    case 4: v = unpack(63 /* UnpackSnorm4x8 */, 4, w[0], k); break;
                    case 5:
                    case 6: v = as_float(field(w[0], 8 * k, 8, sign), sign); break;
                    case 7: v = unpack(61 /* UnpackUnorm2x16 */, 2, w[k / 2], k % 2); break;
                    case 8: v = unpack(60 /* UnpackSnorm2x16 */, 2, w[k / 2], k % 2); break;
                    case 9:
                    case 10: v = as_float(field(w[k / 2], 16 * (k % 2), 16, sign), sign); break;
                    case 11: v = unpack(62 /* UnpackHalf2x16 */, 2, w[k / 2], k % 2); break;
                    default: v = c.op(124 /* OpBitcast */, c.t_f32, {w[k]}); break;  // 32-bit formats keep their bits
                }
            }
            lanes.push_back(v);
        }
        const uint32_t all = c.op(80 /* OpCompositeConstruct */, c.t_vec4[kind == 0 ? 0 : 1], lanes);
        return kind == 2 ? c.op(124 /* OpBitcast */, type, {all}) : all;
    }
};

// MLR_MENDS_END
}  // namespace

uint32_t tess_instance_location(const TessPipelineConfig& cfg) {
    for (uint32_t l = 31; l > 0; --l) {
        if (!(cfg.input_mask & (1u << l))) return l;
    }
    return 0;
}

std::vector<uint32_t> build_tess_vertex_spirv(const TessPipelineConfig& cfg) {
    Common c;
    SpirvBuilder& spv = c.spv;
    spv.add_capability(1 /* Shader */);
    spv.add_capability(4427 /* DrawParameters */);
    spv.add_extension("SPV_KHR_shader_draw_parameters");
    spv.set_memory_model(0 /* Logical */, 1 /* GLSL450 */);
    std::vector<uint32_t> iface;
    std::vector<std::pair<uint32_t, uint32_t>> copies;  // (in, out)
    std::vector<uint32_t> types;
    for (uint32_t l = 0; l < 32; ++l) {
        if (!(cfg.input_mask & (1u << l))) continue;
        // MLR_MENDS_BEGIN
        if (patch_mask(cfg) & (1u << l)) continue;  // the control stage's
        // MLR_MENDS_END
        const uint32_t t = c.t_vec4[c.kind(cfg, l)];
        const uint32_t in = c.var(kInput, t, l, false), out = c.var(kOutput, t, l, false);
        iface.push_back(in);
        iface.push_back(out);
        copies.emplace_back(in, out);
        types.push_back(t);
    }
    const uint32_t in_inst = c.var(kInput, c.t_u32, 43 /* InstanceIndex */, true);
    const uint32_t in_base = c.var(kInput, c.t_u32, 4425 /* BaseInstance */, true);
    const uint32_t out_inst = c.var(kOutput, c.t_u32, tess_instance_location(cfg), false);
    iface.insert(iface.end(), {in_inst, in_base, out_inst});
    const uint32_t main_id = spv.alloc_id();
    spv.add_entry_point(0 /* Vertex */, main_id, "main", iface);
    spv.begin_function(c.t_void, main_id, spv.type_function(c.t_void, {}));
    spv.add_label();
    for (size_t i = 0; i < copies.size(); ++i) {
        spv.emit_op(kOpStore, {copies[i].second, c.op(kOpLoad, types[i], {copies[i].first})});
    }
    // Metal's instance_id counts from baseInstance; the factor buffer's instance stride applies to it.
    const uint32_t inst = c.op(kOpISub, c.t_u32, {c.op(kOpLoad, c.t_u32, {in_inst}), c.op(kOpLoad, c.t_u32, {in_base})});
    spv.emit_op(kOpStore, {out_inst, inst});
    spv.emit_op(kOpReturn, {});
    spv.end_function();
    return spv.finalize();
}

std::vector<uint32_t> build_tess_control_spirv(const TessPipelineConfig& cfg) {
    Common c;
    SpirvBuilder& spv = c.spv;
    const bool quad = cfg.domain == 2;
    const uint32_t n = std::clamp<uint32_t>(cfg.cps, 1, 32);
    spv.add_capability(1 /* Shader */);
    spv.add_capability(3 /* Tessellation */);
    spv.add_capability(11 /* Int64 */);
    spv.add_capability(5347 /* PhysicalStorageBufferAddresses */);
    spv.add_extension("SPV_KHR_physical_storage_buffer");
    const uint32_t glsl = spv.import_ext_inst("GLSL.std.450");
    spv.set_memory_model(5348 /* PhysicalStorageBuffer64 */, 1 /* GLSL450 */);
    c.t_u64 = spv.type_int(64, 0);
    const uint32_t c_n = spv.const_u32(n);

    std::vector<uint32_t> iface;
    struct Field {
        uint32_t in, out, type;
    };
    std::vector<Field> fields;
    for (uint32_t l = 0; l < 32; ++l) {
        if (!(cfg.input_mask & (1u << l))) continue;
        // MLR_MENDS_BEGIN
        if (patch_mask(cfg) & (1u << l)) continue;
        // MLR_MENDS_END
        const uint32_t t = c.t_vec4[c.kind(cfg, l)];
        const uint32_t at = spv.type_array(t, c_n);
        Field f{c.var(kInput, at, l, false), c.var(kOutput, at, l, false), t};
        iface.push_back(f.in);
        iface.push_back(f.out);
        fields.push_back(f);
    }
    const uint32_t in_inst = c.var(kInput, spv.type_array(c.t_u32, c_n), tess_instance_location(cfg), false);
    const uint32_t in_id = c.var(kInput, c.t_u32, 8 /* InvocationId */, true);
    const uint32_t in_prim = c.var(kInput, c.t_u32, 7 /* PrimitiveId */, true);
    const uint32_t t_outer = spv.type_array(c.t_f32, spv.const_u32(4));
    const uint32_t t_inner = spv.type_array(c.t_f32, spv.const_u32(2));
    const uint32_t out_outer = c.var(kOutput, t_outer, 11 /* TessLevelOuter */, true);
    const uint32_t out_inner = c.var(kOutput, t_inner, 12 /* TessLevelInner */, true);
    spv.add_decorate(out_outer, kDecPatch);
    spv.add_decorate(out_inner, kDecPatch);
    // Push constants: vs_args_bda (offset 0) and null_bda (offset 24) of PushConstantsData.
    const uint32_t t_pc = spv.type_struct_unique({c.t_u64, c.t_u64, c.t_u64, c.t_u64});
    spv.add_decorate(t_pc, kDecBlock);
    for (uint32_t m = 0; m < 4; ++m) spv.add_member_decorate(t_pc, m, kDecOffset, {m * 8});
    const uint32_t var_pc = spv.add_variable(spv.type_pointer(kPushConstant, t_pc), kPushConstant);
    iface.insert(iface.end(), {in_inst, in_id, in_prim, out_outer, out_inner});
    // MLR_MENDS_BEGIN
    struct PatchOut {
        const TessPatchAttribute* from;
        uint32_t var, type, kind;
    };
    std::vector<PatchOut> patch_outs;
    for (size_t i = 0; cfg.patch && i < cfg.patch->size(); ++i) {
        const TessPatchAttribute& a = (*cfg.patch)[i];
        const uint32_t k = c.kind(cfg, a.location & 31);
        patch_outs.push_back({&a, c.var(kOutput, c.t_vec4[k], a.location & 31, false), c.t_vec4[k], k});
        spv.add_decorate(patch_outs.back().var, kDecPatch);
        iface.push_back(patch_outs.back().var);
    }
    // MLR_MENDS_END

    const uint32_t main_id = spv.alloc_id();
    spv.add_entry_point(1 /* TessellationControl */, main_id, "main", iface);
    spv.add_execution_mode(main_id, 26 /* OutputVertices */, {n});
    spv.add_execution_mode(main_id, quad ? 24u /* Quads */ : 22u /* Triangles */);
    // Pow2 is Equal spacing with the factors rounded up to a power of two below; Integer is Equal spacing.
    spv.add_execution_mode(main_id, cfg.partition == 2 ? 3u /* SpacingFractionalOdd */
                                    : cfg.partition == 3 ? 2u /* SpacingFractionalEven */ : 1u /* SpacingEqual */);
    spv.add_execution_mode(main_id, cfg.winding == 1 ? 5u /* VertexOrderCcw */ : 4u /* VertexOrderCw */);

    spv.begin_function(c.t_void, main_id, spv.type_function(c.t_void, {}));
    spv.add_label();
    const uint32_t id = c.op(kOpLoad, c.t_u32, {in_id});
    for (const Field& f : fields) {
        const uint32_t src = c.op(kOpAccessChain, spv.type_pointer(kInput, f.type), {f.in, id});
        const uint32_t dst = c.op(kOpAccessChain, spv.type_pointer(kOutput, f.type), {f.out, id});
        spv.emit_op(kOpStore, {dst, c.op(kOpLoad, f.type, {src})});
    }
    const uint32_t lbl_then = spv.alloc_id(), lbl_merge = spv.alloc_id();
    const uint32_t first = c.op(kOpIEqual, c.t_bool, {id, spv.const_u32(0)});
    spv.emit_op(kOpSelectionMerge, {lbl_merge, 0});
    spv.emit_op(kOpBranchConditional, {first, lbl_then, lbl_merge});
    spv.add_label_id(lbl_then);
    {
        const uint32_t p_u64 = spv.type_pointer(kPushConstant, c.t_u64);
        const uint32_t args = c.op(kOpLoad, c.t_u64, {c.op(kOpAccessChain, p_u64, {var_pc, spv.const_u32(0)})});
        const uint32_t null_bda = c.op(kOpLoad, c.t_u64, {c.op(kOpAccessChain, p_u64, {var_pc, spv.const_u32(3)})});
        const uint32_t p_psb = spv.type_pointer(kPsb, c.t_u32);
        auto load_u32 = [&](uint32_t addr, uint32_t off) {
            const uint32_t a = off ? c.op(kOpIAdd, c.t_u64, {addr, spv.const_u64(off)}) : addr;
            const uint32_t p = c.op(kOpConvertUToPtr, p_psb, {a});
            const uint32_t v = spv.alloc_id();
            spv.emit_op(kOpLoad, {c.t_u32, v, p, 0x2 /* Aligned */, 4});
            return v;
        };
        auto u64 = [&](uint32_t v) { return c.op(kOpUConvert, c.t_u64, {v}); };
        const uint32_t lo = load_u32(args, kTessParamsOffset), hi = load_u32(args, kTessParamsOffset + 4);
        const uint32_t patch_start = load_u32(args, kTessParamsOffset + 8);
        const uint32_t inst_stride = load_u32(args, kTessParamsOffset + 12);
        const uint32_t base =
            c.op(kOpBitwiseOr, c.t_u64, {u64(lo), c.op(kOpShiftLeft, c.t_u64, {u64(hi), spv.const_u64(32)})});
        uint32_t addr = base;
        if (cfg.factor_step & 1u) {
            const uint32_t patch = c.op(kOpIAdd, c.t_u32, {patch_start, c.op(kOpLoad, c.t_u32, {in_prim})});
            const uint32_t off = c.op(kOpIMul, c.t_u64, {u64(patch), spv.const_u64(quad ? 12 : 8)});
            addr = c.op(kOpIAdd, c.t_u64, {addr, off});
        }
        if (cfg.factor_step & 2u) {
            const uint32_t pi = c.op(kOpAccessChain, spv.type_pointer(kInput, c.t_u32), {in_inst, spv.const_u32(0)});
            const uint32_t off =
                c.op(kOpIMul, c.t_u64, {u64(c.op(kOpLoad, c.t_u32, {pi})), u64(inst_stride)});
            addr = c.op(kOpIAdd, c.t_u64, {addr, off});
        }
        // No factor buffer bound: the null buffer reads zeros, and a zero edge factor culls the patch (as in Metal).
        const uint32_t unbound = c.op(kOpIEqual, c.t_bool, {base, spv.const_u64(0)});
        addr = c.op(kOpSelect, c.t_u64, {unbound, null_bda, addr});
        const uint32_t t_v2 = spv.type_vector(c.t_f32, 2);
        std::vector<uint32_t> f;  // the factors in buffer order
        for (uint32_t w = 0; w < (quad ? 3u : 2u); ++w) {
            const uint32_t h = c.op(kOpExtInst, t_v2, {glsl, 62 /* UnpackHalf2x16 */, load_u32(addr, w * 4)});
            f.push_back(c.op(kOpCompositeExtract, c.t_f32, {h, 0}));
            f.push_back(c.op(kOpCompositeExtract, c.t_f32, {h, 1}));
        }
        const uint32_t c_max = spv.const_f32(static_cast<float>(std::clamp<uint32_t>(cfg.max_factor, 1, 64)));
        const uint32_t c_one = spv.const_f32(1.0f), c_zero = spv.const_f32(0.0f);
        auto shape = [&](uint32_t v) {
            uint32_t r = c.op(kOpExtInst, c.t_f32, {glsl, 37 /* FMin */, v, c_max});
            if (cfg.partition == 0) {  // pow2: round up to a power of two (factors <= 0 / NaN stay: patch culled)
                const uint32_t ge1 = c.op(kOpExtInst, c.t_f32, {glsl, 40 /* FMax */, r, c_one});
                const uint32_t lg = c.op(kOpExtInst, c.t_f32, {glsl, 30 /* Log2 */, ge1});
                const uint32_t p2 = c.op(kOpExtInst, c.t_f32,
                                         {glsl, 29 /* Exp2 */, c.op(kOpExtInst, c.t_f32, {glsl, 9 /* Ceil */, lg})});
                const uint32_t pos = c.op(kOpFOrdGreaterThan, c.t_bool, {r, c_zero});
                r = c.op(kOpSelect, c.t_f32, {pos, p2, r});
            }
            return r;
        };
        const uint32_t p_out = spv.type_pointer(kOutput, c.t_f32);
        const uint32_t n_edges = quad ? 4u : 3u;
        for (uint32_t e = 0; e < n_edges; ++e) {
            spv.emit_op(kOpStore, {c.op(kOpAccessChain, p_out, {out_outer, spv.const_u32(e)}), shape(f[e])});
        }
        for (uint32_t i = 0; i < (quad ? 2u : 1u); ++i) {
            spv.emit_op(kOpStore,
                        {c.op(kOpAccessChain, p_out, {out_inner, spv.const_u32(i)}), shape(f[n_edges + i])});
        }
        // MLR_MENDS_BEGIN
        if (!patch_outs.empty()) {
            const uint32_t patch = c.op(kOpIAdd, c.t_u32, {patch_start, c.op(kOpLoad, c.t_u32, {in_prim})});
            PatchFetch fetch{c, glsl, args, null_bda, u64(patch)};
            for (const PatchOut& o : patch_outs) spv.emit_op(kOpStore, {o.var, fetch.value(*o.from, o.type, o.kind)});
        }
        // MLR_MENDS_END
    }
    spv.emit_op(kOpBranch, {lbl_merge});
    spv.add_label_id(lbl_merge);
    spv.emit_op(kOpReturn, {});
    spv.end_function();
    return spv.finalize();
}

}  // namespace machlator::gfx::metal
