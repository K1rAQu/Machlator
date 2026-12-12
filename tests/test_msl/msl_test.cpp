// GoogleTest tests of the MSL source compiler (runtime/graphics/metal/msl_*.cpp) on synthetic MSL written for the
// tests (no game sources). Every SPIR-V module a test produces is also written to $MLR_MSL_TEST_OUT (when set) for
// spirv-val (run_msl_test.py).

#include <gtest/gtest.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "core/logger.hpp"
#include "graphics/metal/constexpr_sampler.hpp"
#include "graphics/metal/metal_shaders.hpp"
#include "graphics/metal/msl_lexer.hpp"
#include "graphics/metal/msl_parser.hpp"
#include "graphics/metal/msl_preprocess.hpp"
#include "graphics/metal/msl_to_air.hpp"

namespace machlator {
void log_msg(LogLevel, const char*, const char*, ...) {}
}  // namespace machlator

using namespace machlator::gfx::metal;
using namespace machlator::gfx::metal::msl;

namespace {

std::string pp(const std::string& src, std::vector<std::pair<std::string, std::string>> defs = {}) {
    std::string out, err;
    EXPECT_TRUE(preprocess(src, defs, out, err)) << err;
    return out;
}

// Compiles to SPIR-V, writes the module for spirv-val, returns the error (empty on success).
std::string spirv(const std::string& name, const std::string& src, std::vector<uint32_t>* words = nullptr,
                   MslOptions opts = {}) {
    std::vector<uint32_t> spv;
    MetallibFunction fn;
    std::string err;
    if (!compile_msl_to_spirv(src, "", opts, spv, fn, err)) return err.empty() ? "?" : err;
    if (spv.empty() || spv[0] != 0x07230203u) return "not a SPIR-V module";
    if (const char* dir = std::getenv("MLR_MSL_TEST_OUT")) {
        std::ofstream o(std::string(dir) + "/" + name + ".spv", std::ios::binary);
        o.write(reinterpret_cast<const char*>(spv.data()), static_cast<std::streamsize>(spv.size() * 4));
    }
    if (words) *words = spv;
    return "";
}

std::string compile_air(const std::string& src, air::AirModule& mod) {
    MetallibFunction fn;
    std::string err;
    compile_msl_to_air(src, "", MslOptions{}, mod, fn, err);
    return err;
}

const char* kPrelude =
    "#include <metal_stdlib>\n"
    "#include <metal_texture>\n"
    "using namespace metal;\n";

}  // namespace

// ---- preprocessor ----

TEST(MslPreprocess, ObjectAndFunctionMacros) {
    const std::string out = pp("#define N 4\n#define MUL(a,b) ((a)*(b))\nint x = MUL(N, 2);\n");
    EXPECT_NE(out.find("int x = ((4)*(2));"), std::string::npos) << out;
}

TEST(MslPreprocess, ConditionalsAndUndefinedIsZero) {
    const std::string out = pp("#if !UNDEFINED_THING\nA\n#else\nB\n#endif\n#ifdef X\nC\n#elif defined(Y) && Y > 1\nD\n#endif\n",
                               {{"Y", "2"}});
    EXPECT_NE(out.find('A'), std::string::npos);
    EXPECT_EQ(out.find('B'), std::string::npos);
    EXPECT_EQ(out.find('C'), std::string::npos);
    EXPECT_NE(out.find('D'), std::string::npos);
}

TEST(MslPreprocess, KeepsLineCount) {
    const std::string out = pp("#include <metal_stdlib>\n/* a\nb */\n#define Q 1\nline5\n");
    size_t line = 1;
    for (char c : out.substr(0, out.find("line5"))) line += c == '\n';
    EXPECT_EQ(line, 5u);
}

TEST(MslPreprocess, ArrayInitializerDefineAndOverride) {
    const char* src = "#ifndef R\n#define R {0, 1, 2}\n#endif\nconstant uint r[] = R;\n";
    EXPECT_NE(pp(src).find("{0, 1, 2}"), std::string::npos);
    EXPECT_NE(pp(src, {{"R", "{2, 1, 0}"}}).find("{2, 1, 0}"), std::string::npos);
}

TEST(MslPreprocess, ErrorHasLineAndColumn) {
    std::string out, err;
    EXPECT_FALSE(preprocess("\n#error stop here\n", {}, out, err));
    EXPECT_EQ(err.rfind("2:", 0), 0u) << err;
    EXPECT_FALSE(preprocess("#if 1\nA\n", {}, out, err));  // unterminated
}

// ---- lexer / parser ----

TEST(MslLexer, Literals) {
    std::vector<Token> t;
    std::string err;
    ASSERT_TRUE(tokenize("0x80000000 12u 1.5h 2.0f 3e2 a[b[c]]", t, err)) << err;
    EXPECT_TRUE(t[0].is_unsigned);
    EXPECT_EQ(t[0].int_value, 0x80000000u);
    EXPECT_TRUE(t[1].is_unsigned);
    EXPECT_EQ(t[2].float_suffix, 'h');
    EXPECT_DOUBLE_EQ(t[4].float_value, 300.0);
}

TEST(MslLexer, BadCharacterReportsPosition) {
    std::vector<Token> t;
    std::string err;
    EXPECT_FALSE(tokenize("int a;\n  @", t, err));
    EXPECT_EQ(err.rfind("2:3:", 0), 0u) << err;
}

TEST(MslParser, SyntaxErrorReportsPosition) {
    std::vector<Token> t;
    std::string err;
    ASSERT_TRUE(tokenize("fragment float4 f() { return float4(1; }", t, err));
    Program p;
    EXPECT_FALSE(parse_program(t, p, err));
    EXPECT_EQ(err.rfind("1:", 0), 0u) << err;
}

// ---- compiler ----

static const std::string kVertex = std::string(kPrelude) + R"(
struct VGlobals_Type
{
    float4 hlslcc_mtx4x4unity_ObjectToWorld[4];
    float3 _Pad;
    float4 _MainTex_ST;
};
struct Mtl_VertexIn
{
    float4 POSITION0 [[ attribute(0) ]] ;
    float2 TEXCOORD0 [[ attribute(1) ]] ;
};
struct Mtl_VertexOut
{
    float4 mtl_Position [[ position ]];
    float2 TEXCOORD0 [[ user(TEXCOORD0) ]];
};
vertex Mtl_VertexOut xlatMtlMain(
    constant VGlobals_Type& VGlobals [[ buffer(0) ]],
    Mtl_VertexIn input [[ stage_in ]])
{
    Mtl_VertexOut output;
    float4 u_xlat0;
    u_xlat0 = input.POSITION0.yyyy * VGlobals.hlslcc_mtx4x4unity_ObjectToWorld[1];
    u_xlat0 = fma(VGlobals.hlslcc_mtx4x4unity_ObjectToWorld[0], input.POSITION0.xxxx, u_xlat0);
    output.mtl_Position = u_xlat0 + VGlobals._Pad.xyzz;
    output.TEXCOORD0.xy = fma(input.TEXCOORD0.xy, VGlobals._MainTex_ST.xy, VGlobals._MainTex_ST.zw);
    return output;
}
)";

TEST(MslCompile, VertexMetadata) {
    air::AirModule m;
    ASSERT_EQ(compile_air(kVertex, m), "");
    EXPECT_EQ(m.stage, ShaderStage::Vertex);
    ASSERT_EQ(m.param_meta.size(), 3u);  // buffer + two stage_in members
    EXPECT_EQ(m.param_meta[0].semantic, "air.buffer");
    EXPECT_EQ(m.param_meta[0].location_idx, 0u);
    EXPECT_EQ(m.param_meta[1].semantic, "air.vertex_input");
    EXPECT_EQ(m.param_meta[2].location_idx, 1u);
    ASSERT_EQ(m.output_meta.size(), 2u);
    EXPECT_EQ(m.output_meta[0].semantic, "air.position");
    EXPECT_EQ(m.output_meta[1].semantic, "air.vertex_output");
    EXPECT_EQ(m.output_meta[1].user_name, "locn0");
    EXPECT_EQ(spirv("vertex", kVertex), "");
}

// Civilization VI 1.4.6's generated MSL: array buffer parameters, the attribute between the name and the bound
// (`T name [[buffer(n)]] [N]`), and the usual order (`T name[N] [[buffer(n)]]`). Both are pointers, as in C++.
TEST(MslCompile, ArrayBufferParameters) {
    const std::string src = std::string(kPrelude) + R"(
kernel void cs_main_test(
    const constant float4 CB0_cb0 [[ buffer(0) ]] [2],
    const device float4 cb1[64] [[ buffer(1) ]],
    device float4* out [[ buffer(2) ]],
    uint tid [[ thread_position_in_grid ]])
{
    out[tid] = CB0_cb0[1] + cb1[tid & 63u];
}
)";
    air::AirModule m;
    ASSERT_EQ(compile_air(src, m), "");
    ASSERT_GE(m.param_meta.size(), 3u);
    EXPECT_EQ(m.param_meta[0].semantic, "air.buffer");
    EXPECT_EQ(m.param_meta[1].location_idx, 1u);
    EXPECT_EQ(spirv("cs_main_test", src), "");
}

// Civilization VI 1.4.6 as well: helpers in `namespace aspyr { ... }` called as `aspyr::f(...)`, sincos with its
// cosine written to a local, and texture size queries.
TEST(MslCompile, NamespaceSincosAndTextureSize) {
    const std::string src = std::string(kPrelude) + R"(
namespace aspyr {
using metal::insert_bits;
using metal::extract_bits;
struct Pair { float a; float b; };
uint pack(uint base, uint v) { return insert_bits(base, v, 4u, 8u); }
int field(int v) { return extract_bits(v, 2u, 5u); }
float twice(float x) { return x * 2.0; }
}
kernel void cs_main_ns(
    texture2d<float, access::read> T0 [[ texture(0) ]],
    device float4* out [[ buffer(0) ]],
    uint tid [[ thread_position_in_grid ]])
{
    aspyr::Pair p;
    float cosTemp0;
    p.a = sincos(float(tid), cosTemp0);
    p.b = aspyr::twice(cosTemp0);
    uint2 wh = uint2(T0.get_width(uint(0)), T0.get_height());
    uint packed = aspyr::pack(tid, wh.x) + extract_bits(uint2(tid, 7u), 1u, tid & 31u).y;
    out[tid] = float4(p.a, p.b, float(packed), float(aspyr::field(int(tid)) + int(T0.get_num_mip_levels())));
}
)";
    air::AirModule m;
    ASSERT_EQ(compile_air(src, m), "");
    EXPECT_EQ(spirv("cs_main_ns", src), "");
}

// Civilization VI 1.4.6's text / menu vertex shaders read `device packed_float4 *`; a packed vector in a struct is
// refused (its offset would differ).
TEST(MslCompile, PackedVectorPointers) {
    const std::string src = std::string(kPrelude) + R"(
kernel void cs_main_packed(
    device packed_float4* in [[ buffer(0) ]],
    device float4* out [[ buffer(1) ]],
    uint tid [[ thread_position_in_grid ]])
{
    packed_float2 h = packed_float2(1.0, 2.0);
    out[tid] = float4(in[tid]) + float4(h, h);
}
)";
    air::AirModule m;
    ASSERT_EQ(compile_air(src, m), "");
    EXPECT_EQ(spirv("cs_main_packed", src), "");
    // Local pointers as Civilization VI's compute shaders use them: into a threadgroup array and into a buffer.
    const std::string ptrs = std::string(kPrelude) + R"(
kernel void cs_main_ptrs(
    const device float4 cb0 [[ buffer(0) ]] [64],
    device float4* out [[ buffer(1) ]],
    uint tid [[ thread_position_in_threadgroup ]])
{
    threadgroup float g0[320];
    threadgroup packed_float4 *f4p;
    const device packed_float4 *f4dp;
    g0[tid] = float(tid);
    threadgroup_barrier(mem_flags::mem_threadgroup);
    float4 r1;
    for (uint i = 0; i < 4u; ++i) {
        f4p = (threadgroup packed_float4 *)(g0 + (tid * 20) + i); r1.x = float4(f4p[0]).x;
    }
    f4dp = (const device packed_float4 *)(cb0 + (tid & 15u)); r1.yzw = float4(f4dp[1]).yzw;
    out[tid] = r1;
}
)";
    air::AirModule m3;
    ASSERT_EQ(compile_air(ptrs, m3), "");
    EXPECT_EQ(spirv("cs_main_ptrs", ptrs), "");
    const std::string bad = std::string(kPrelude) + R"(
struct S { float a; packed_float4 b; };
kernel void cs_main_bad(device S* s [[ buffer(0) ]], uint tid [[ thread_position_in_grid ]]) { s[tid].a = 1.0; }
)";
    air::AirModule m2;
    EXPECT_NE(compile_air(bad, m2).find("packed_float4"), std::string::npos);
}

// Civilization VI 1.4.6's texture-buffer emulation: a struct template holding one texture, with methods.
// Unity's indirect-draw kernels bump an argument buffer's uint through an atomic_int pointer:
// `atomic_fetch_add_explicit(reinterpret_cast<device atomic_int *>(&args[0].value[0]), 6, ...)` (Haste, 2026-12-12).
// reinterpret_cast<T*> is the C-style pointer cast, and int* <-> uint* is allowed (one i32 in AIR).
TEST(MslCompile, ReinterpretCastPointerToAtomic) {
    const std::string src = std::string(kPrelude) + R"(
struct Args_Type { uint value[4]; };
kernel void cs_main_reinterpret(
    device Args_Type *Args [[ buffer(0) ]],
    device atomic_uint* Counter [[ buffer(1) ]],
    uint tid [[ thread_position_in_grid ]])
{
    uint n = atomic_fetch_add_explicit(Counter, 1, memory_order::memory_order_relaxed);
    if (n == 0u) {
        atomic_fetch_add_explicit(reinterpret_cast<device atomic_int *>(&Args[int(0x0)].value[int(0x0) >> 2]), 0x6,
                                  memory_order::memory_order_relaxed);
        atomic_fetch_add_explicit((device atomic_uint *)(&Args[0].value[1]), tid, memory_order::memory_order_relaxed);
    }
    return;
}
)";
    EXPECT_EQ(spirv("reinterpret_atomic", src), "");
    const std::string bad = std::string(kPrelude) + R"(
kernel void cs_main_reinterpret_value(device float* b [[ buffer(0) ]], uint tid [[ thread_position_in_grid ]]) {
    b[tid] = reinterpret_cast<float>(tid);
}
)";
    const std::string err = spirv("reinterpret_value", bad);
    EXPECT_NE(err.find("reinterpret_cast"), std::string::npos) << err;
}

TEST(MslCompile, TextureWrapperTemplate) {
    const std::string src = std::string(kPrelude) + R"(
namespace aspyr {
template<typename T, access a>
struct TBuffer
{
  typedef texture2d<T,a> TY;
  TY t2d;
  TBuffer(TY t) : t2d(t) {}
  METAL_FUNC vec<T,4> read(uint coord) const {
    const uint w = t2d.get_width();
    return t2d.read(uint2(coord % w, coord / w));
  }
  METAL_FUNC uint get_width() const { return t2d.get_width() * t2d.get_height(); }
};
}
kernel void cs_main_tbuf(
    texture2d<float, access::read> T0_t0 [[ texture(0) ]],
    texture2d<uint, access::read> T1_t1 [[ texture(1) ]],
    device float4* out [[ buffer(0) ]],
    uint tid [[ thread_position_in_grid ]])
{
    aspyr::TBuffer<float, access::read> tbuffer_T0_t0(T0_t0);
    #define T0_t0 tbuffer_T0_t0
    aspyr::TBuffer<uint, access::read> tb1(T1_t1);
    out[tid] = T0_t0.read(tid) + float4(tb1.read(tid + 1u)) + float(T0_t0.get_width());
}
)";
    air::AirModule m;
    ASSERT_EQ(compile_air(src, m), "");
    EXPECT_EQ(spirv("cs_main_tbuf", src), "");
    const std::string wrong = std::string(kPrelude) + R"(
template<typename T, access a>
struct TB { typedef texture2d<T,a> TY; TY t; TB(TY x) : t(x) {} };
kernel void cs_main_wrong(texture2d<float, access::read> t0 [[ texture(0) ]]) { TB<uint, access::read> b(t0); }
)";
    air::AirModule m2;
    EXPECT_NE(compile_air(wrong, m2).find("cannot construct TB"), std::string::npos);
}

TEST(MslCompile, BufferLayoutFloat3TakesSixteenBytes) {
    air::AirModule m;
    ASSERT_EQ(compile_air(kVertex, m), "");
    // The struct of the buffer: float4[4] at 0, float3 at 64, float4 at 80.
    uint32_t sid = ~0u;
    for (uint32_t i = 0; i < m.types.size(); ++i) {
        if (m.types[i].kind == air::AirType::Struct && m.types[i].name == "struct.VGlobals_Type") sid = i;
    }
    ASSERT_NE(sid, ~0u);
    EXPECT_EQ(air::air_struct_field_offset(m, sid, 1), 64u);
    EXPECT_EQ(air::air_struct_field_offset(m, sid, 2), 80u);
    EXPECT_EQ(air::air_type_byte_size(m, sid, 0), 96u);
}

static const std::string kFragment = std::string(kPrelude) + R"(
#ifndef XLT_REMAP_O
    #define XLT_REMAP_O {0, 1, 2, 3, 4, 5, 6, 7}
#endif
constexpr constant uint xlt_remap_o[] = XLT_REMAP_O;
constant float4 ImmCB_0[3] = { float4(1.0, 0.0, 0.0, 0.0), float4(0.0, 1.0, 0.0, 0.0), float4(0.0, 0.0, 1.0, 0.0) };
struct FGlobals_Type
{
    float4 _Color;
    float _Cutoff;
    int _Mode;
};
struct Mtl_FragmentIn
{
    float2 TEXCOORD0 [[ user(TEXCOORD0) ]] ;
    half4 COLOR0 [[ user(COLOR0) ]] ;
};
struct Mtl_FragmentOut
{
    float4 SV_Target0 [[ color(xlt_remap_o[0]) ]];
};
fragment Mtl_FragmentOut xlatMtlMain(
    constant FGlobals_Type& FGlobals [[ buffer(0) ]],
    sampler sampler_MainTex [[ sampler (0) ]],
    texture2d<half, access::sample > _MainTex [[ texture(0) ]] ,
    depth2d<float, access::sample > _Shadow [[ texture(1) ]] ,
    float4 mtl_FragCoord [[ position ]],
    Mtl_FragmentIn input [[ stage_in ]])
{
    constexpr sampler _mtl_xl_shadow_sampler(address::clamp_to_edge, filter::linear, compare_func::greater_equal);
    Mtl_FragmentOut output;
    half4 u_xlat16_0;
    float4 u_xlat1;
    int u_xlati2;
    bool u_xlatb3;
    u_xlat16_0 = _MainTex.sample(sampler_MainTex, input.TEXCOORD0.xy, bias(0.5));
    u_xlat1 = float4(u_xlat16_0) * FGlobals._Color;
    u_xlatb3 = u_xlat1.w < FGlobals._Cutoff;
    if(u_xlatb3){discard_fragment();}
    u_xlat1.x = u_xlat1.x * _Shadow.sample_compare(_mtl_xl_shadow_sampler, input.TEXCOORD0.xy, saturate(0.5), level(0.0));
    u_xlati2 = 0;
    while(true){
        u_xlatb3 = u_xlati2>=FGlobals._Mode;
        if(u_xlatb3){break;}
        u_xlat1.xyz = u_xlat1.xyz + ImmCB_0[u_xlati2].xyz;
        u_xlati2 = u_xlati2 + 0x1;
    }
    switch(int(FGlobals._Mode)){
        case 0x0:
            u_xlat1.x = 0.0;
        case 0x1:
            u_xlat1.y = select(1.0, 2.0, bool(u_xlat1.x > 0.0));
            break;
        default:
            u_xlat1.z = mtl_FragCoord.x;
            break;
    }
    output.SV_Target0 = u_xlat1 + float4(input.COLOR0);
    return output;
}
)";

TEST(MslCompile, FragmentWithControlFlowTexturesAndConstants) {
    air::AirModule m;
    ASSERT_EQ(compile_air(kFragment, m), "");
    EXPECT_EQ(m.stage, ShaderStage::Fragment);
    ASSERT_EQ(m.output_meta.size(), 1u);
    EXPECT_EQ(m.output_meta[0].semantic, "air.render_target");
    EXPECT_EQ(m.output_meta[0].render_target, 0u);
    bool color = false, tex = false;
    for (const auto& p : m.param_meta) {
        color = color || p.user_name == "locn14";
        tex = tex || (p.semantic == "air.texture" && p.location_idx == 1);
    }
    EXPECT_TRUE(color);
    EXPECT_TRUE(tex);
    EXPECT_GT(m.num_bbs, 5u);
    EXPECT_EQ(spirv("fragment", kFragment), "");
}

TEST(MslCompile, RemapDefineFromOptions) {
    air::AirModule m;
    MetallibFunction fn;
    std::string err;
    MslOptions o;
    o.defines.push_back({"XLT_REMAP_O", "{3, 1, 2, 0, 4, 5, 6, 7}"});
    ASSERT_TRUE(compile_msl_to_air(kFragment, "", o, m, fn, err)) << err;
    EXPECT_EQ(m.output_meta[0].render_target, 3u);
}

TEST(MslCompile, UnsupportedConstructFailsWithPosition) {
    const std::string src = std::string(kPrelude) +
                            "struct O { float4 c [[ color(0) ]]; };\n"
                            "fragment O f(texture2d<float, access::read_write> t [[ texture(0) ]]) { O o; o.c = 0; return o; }\n";
    air::AirModule m;
    const std::string err = compile_air(src, m);
    ASSERT_FALSE(err.empty());
    EXPECT_EQ(err.rfind("5:", 0), 0u) << err;
}

TEST(MslCompile, UnknownFunctionAndIdentifier) {
    const std::string a = std::string(kPrelude) +
                          "struct O { float4 c [[ color(0) ]]; };\n"
                          "fragment O f() { O o; o.c = float4(frobnicate(1.0)); return o; }\n";
    air::AirModule m;
    EXPECT_NE(compile_air(a, m).find("unknown function 'frobnicate'"), std::string::npos);
    const std::string b = std::string(kPrelude) +
                          "struct O { float4 c [[ color(0) ]]; };\n"
                          "fragment O f() { O o; o.c = nope; return o; }\n";
    EXPECT_NE(compile_air(b, m).find("unknown identifier 'nope'"), std::string::npos);
}

TEST(MslCompile, MissingReturnIsAnError) {
    const std::string src = std::string(kPrelude) +
                            "struct O { float4 c [[ color(0) ]]; };\n"
                            "fragment O f() { O o; o.c = float4(1.0); }\n";
    air::AirModule m;
    EXPECT_NE(compile_air(src, m).find("end of a non-void function"), std::string::npos);
}

TEST(MslCompile, IntegerMathAndBitOps) {
    const std::string src = std::string(kPrelude) + R"(
struct FGlobals_Type { uint4 _Bits; int _Shift; };
struct O { float4 c [[ color(0) ]]; uint u [[ color(1) ]]; };
fragment O f(constant FGlobals_Type& G [[ buffer(0) ]], texture2d<uint, access::read> T [[ texture(0) ]],
             float4 fc [[ position ]]) {
    O o;
    uint4 v = T.read(uint2(fc.xy), 0);
    int i = int(v.x) >> G._Shift;
    uint u = (G._Bits.x & 0xFFu) | (uint(i) << 2) ^ ~G._Bits.y;
    o.u = u % 7u + uint(abs(i)) + max(u, 3u);
    o.c = float4(float(i), as_float(1u), 0.0, 1.0);
    return o;
}
)";
    // as_type / as_float is outside the subset: an explicit error, not a stub.
    air::AirModule m;
    EXPECT_FALSE(compile_air(src, m).empty());
    std::string ok = src;
    ok.replace(ok.find("as_float(1u)"), 12, "float(u)");
    EXPECT_EQ(spirv("intmath", ok), "");
}

TEST(MslCompile, CubeAndArrayTexturesAndGradients) {
    const std::string src = std::string(kPrelude) + R"(
struct I { float3 TEXCOORD1 [[ user(TEXCOORD1) ]]; };
struct O { half4 c [[ color(0) ]]; };
fragment O f(sampler s [[ sampler(0) ]], texturecube<half, access::sample> C [[ texture(0) ]],
             texture2d_array<float, access::sample> A [[ texture(1) ]],
             texture2d<float, access::sample> T [[ texture(2) ]],
             depthcube<float, access::sample> D [[ texture(3) ]],
             I input [[ stage_in ]]) {
    constexpr sampler cs(compare_func::less, filter::linear);
    O o;
    float4 a = A.sample(s, input.TEXCOORD1.xy, round(input.TEXCOORD1.z), level(0.0));
    float4 g = T.sample(s, input.TEXCOORD1.xy, gradient2d(dfdx(input.TEXCOORD1.xy), dfdy(input.TEXCOORD1.xy)));
    float4 h = T.gather(s, input.TEXCOORD1.xy, int2(0), component::y);
    float d = D.sample_compare(cs, input.TEXCOORD1, 0.5);
    o.c = C.sample(s, input.TEXCOORD1) + half4(a + g + h) * half(d);
    return o;
}
)";
    EXPECT_EQ(spirv("textures", src), "");
}

// The texture calls of Civilization VI's generated MSL (HLSL bytecode -> MSL): shadow gathers with an offset, cube map
// arrays (the reflection probes) and the size of a cube map.
TEST(MslCompile, GatherCompareCubeArraysAndCubeSizes) {
    const std::string src = std::string(kPrelude) + R"(
struct I { float4 uv [[ user(TEXCOORD0) ]]; };
struct O { float4 c [[ color(0) ]]; };
fragment O f(depth2d<float, access::sample> D [[ texture(0) ]], depth2d_array<float, access::sample> DA [[ texture(1) ]],
             texturecube<float, access::sample> C [[ texture(2) ]], texturecube_array<float, access::sample> CA [[ texture(3) ]],
             sampler s [[ sampler(0) ]], sampler sc [[ sampler(1) ]], I input [[ stage_in ]]) {
    O o;
    float4 r0 = input.uv, r1, r2;
    r1.xyzw = D.gather_compare(sc, r0.xy, r0.z, int2(-1, 1)) + D.gather_compare(sc, r0.xy, r0.z);
    r1.xyzw += DA.gather_compare(sc, r0.xy, uint(r0.w), r0.z, int2(1, -1));
    r2.xyz = CA.sample(s, r0.xyz, uint(r0.w)).xyz;
    r2.xyz += CA.sample(s, r0.xyz, uint(r0.w), level(r0.x)).xyz + CA.sample(s, r0.xyz, 1u, bias(0.5)).xyz;
    r2.xyz += C.sample(s, r0.xyz, gradientcube(dfdx(r0.xyz), dfdy(r0.xyz))).xyz;
    r2.xyz += CA.sample(s, r0.xyz, 2u, gradientcube(dfdx(r0.xyz), dfdy(r0.xyz))).xyz;
    r2.zw = as_type<float2>(uint4(C.get_width(uint(uint(0x0u))), C.get_height(uint(uint(0x0u))), 0, C.get_num_mip_levels()).xy);
    r2.w += float(CA.get_array_size() + CA.get_width() + CA.get_num_mip_levels());
    r2.w += D.sample(s, r0.xy) + D.read(uint2(r0.xy)) + D.gather(s, r0.xy).x;
    o.c = r1 + r2;
    return o;
}
)";
    std::vector<uint32_t> spv;
    ASSERT_EQ(spirv("gather_compare_cubes", src, &spv), "");
    // Three OpImageDrefGather with the reference; the two with an offset carry it as ConstOffset.
    int gathers = 0, offsets = 0;
    for (size_t i = 5; i < spv.size();) {
        const uint32_t wc = spv[i] >> 16, op = spv[i] & 0xFFFF;
        if (op == 97) {
            ++gathers;
            if (wc > 6 && (spv[i + 6] & 0x8)) ++offsets;
        }
        i += wc ? wc : 1;
    }
    EXPECT_EQ(gathers, 3);
    EXPECT_EQ(offsets, 2);
    EXPECT_NE(spirv("bad", std::string(kPrelude) +
                               "fragment float4 f(texture2d<float> T [[texture(0)]], sampler s [[sampler(0)]]) {\n"
                               "  return T.gather_compare(s, float2(0.5), 0.5); }\n")
                  .find("gather_compare() on this texture type is not supported"),
              std::string::npos);
}
TEST(MslCompile, InstanceIdAndBaseInstanceParameter) {
    const std::string src = std::string(kPrelude) + R"(
struct O { float4 p [[ position ]]; uint id [[ user(SV_InstanceID0) ]] [[ flat ]]; };
vertex O v(uint mtl_InstanceID [[ instance_id ]], uint mtl_BaseInstance [[ base_instance ]]) {
#if !UNITY_SUPPORT_INDIRECT_BUFFERS
    mtl_BaseInstance = 0;
#endif
    mtl_InstanceID = mtl_InstanceID - mtl_BaseInstance;
    O o;
    o.p = float4(0.0);
    o.id = mtl_InstanceID;
    return o;
}
)";
    air::AirModule m;
    ASSERT_EQ(compile_air(src, m), "");
    EXPECT_EQ(m.output_meta[1].user_name, "locn19");
    EXPECT_EQ(spirv("instance", src), "");
}

TEST(MslNames, VaryingLinkNames) {
    EXPECT_EQ(varying_link_name("TEXCOORD0"), "locn0");
    EXPECT_EQ(varying_link_name("TEXCOORD13"), "locn13");
    EXPECT_EQ(varying_link_name("COLOR1"), "locn15");
    EXPECT_EQ(varying_link_name("NORMAL0"), "locn18");
    EXPECT_EQ(varying_link_name("SV_InstanceID0"), "locn19");
    EXPECT_EQ(varying_link_name("TEXCOORD14"), "TEXCOORD14");
    EXPECT_EQ(varying_link_name("foo"), "foo");
}

// ---- constexpr samplers ----

TEST(ConstexprSampler, EncodesLikeAppleAir) {
    // Stray 1.5's interface shaders: clamp_to_edge, linear mag / min, no mip filter, lod [0, 65504].
    ConstexprSampler s;
    s.mag_filter = s.min_filter = 1;
    EXPECT_EQ(encode_constexpr_sampler(s), 0x807bff0000080a49ULL);
}

TEST(ConstexprSampler, RoundTrip) {
    ConstexprSampler s;
    s.s_address = 2;
    s.t_address = 3;
    s.r_address = 4;
    s.mag_filter = 1;
    s.mip_filter = 2;
    s.pixel_coord = true;
    s.max_anisotropy = 8;
    s.lod_min = 0.5f;
    s.lod_max = 4.0f;
    s.compare_func = 4;
    s.border_color = 2;
    ConstexprSampler d;
    std::string why;
    ASSERT_TRUE(decode_constexpr_sampler(encode_constexpr_sampler(s), d, why)) << why;
    EXPECT_EQ(d.s_address, 2u);
    EXPECT_EQ(d.t_address, 3u);
    EXPECT_EQ(d.r_address, 4u);
    EXPECT_EQ(d.mag_filter, 1u);
    EXPECT_EQ(d.min_filter, 0u);
    EXPECT_EQ(d.mip_filter, 2u);
    EXPECT_TRUE(d.pixel_coord);
    EXPECT_EQ(d.max_anisotropy, 8u);
    EXPECT_FLOAT_EQ(d.lod_min, 0.5f);
    EXPECT_FLOAT_EQ(d.lod_max, 4.0f);
    EXPECT_EQ(d.compare_func, 4u);
    EXPECT_EQ(d.border_color, 2u);
    EXPECT_FALSE(decode_constexpr_sampler(0x8000000000000007ULL, d, why));  // address 7
}

static const std::string kSamplerFrag = std::string(kPrelude) + R"(
constexpr sampler smp(address::repeat, t_address::mirrored_repeat, mag_filter::linear, min_filter::nearest,
                      mip_filter::linear, max_anisotropy(4), lod_clamp(1.0f, MAXFLOAT));
fragment half4 f(texture2d<half> tex [[texture(0)]], float4 pos [[position]])
{
    return tex.sample(smp, pos.xy);
}
)";

TEST(ConstexprSampler, MslStateGoesIntoTheGlobal) {
    air::AirModule m;
    ASSERT_EQ(compile_air(kSamplerFrag, m), "");
    ConstexprSampler want;
    want.s_address = 2;
    want.t_address = 3;
    want.r_address = 2;
    want.mag_filter = 1;
    want.mip_filter = 2;
    want.max_anisotropy = 4;
    want.lod_min = 1.0f;
    bool found = false;
    for (const auto& v : m.values) {
        if (v.kind != air::AirValue::Global || v.name.rfind("__air_sampler_state", 0) != 0) continue;
        ASSERT_GT(v.init_id, 0u);
        EXPECT_EQ(m.values[v.init_id - 1].u_val, encode_constexpr_sampler(want)) << v.name;
        found = true;
    }
    EXPECT_TRUE(found);
}

TEST(ConstexprSampler, TranslationReservesASlot) {
    constexpr_sampler_registry_open("");  // in memory
    std::vector<uint32_t> spv;
    ASSERT_EQ(spirv("constexpr_sampler", kSamplerFrag, &spv), "");
    ASSERT_EQ(constexpr_sampler_count(), 1u);
    uint64_t bits = 0;
    uint32_t slot = 0;
    ASSERT_TRUE(constexpr_sampler_at(0, bits, slot));
    EXPECT_EQ(slot, kConstexprSamplerFirstSlot);
    // The handle kSmpGpuIdBase + slot is a 64-bit constant of the module (OpConstant, low word first).
    const uint64_t handle = 0x20000001ULL + slot;
    bool has_handle = false;
    for (size_t i = 5; i + 4 < spv.size();) {
        const uint32_t op = spv[i] & 0xFFFF, n = spv[i] >> 16;
        if (n == 0) break;
        if (op == 43 && n == 5 && spv[i + 3] == static_cast<uint32_t>(handle) && spv[i + 4] == (handle >> 32)) {
            has_handle = true;
        }
        i += n;
    }
    EXPECT_TRUE(has_handle);
    // The same state again: the same slot.
    ASSERT_EQ(spirv("constexpr_sampler_again", kSamplerFrag), "");
    EXPECT_EQ(constexpr_sampler_count(), 1u);
}

TEST(ConstexprSampler, UnknownArgumentIsAnError) {
    air::AirModule m;
    const std::string err = compile_air(std::string(kPrelude) +
                                            "constexpr sampler s(filter::cubic);\n"
                                            "fragment half4 f(texture2d<half> t [[texture(0)]]) "
                                            "{ return t.sample(s, float2(0)); }\n",
                                        m);
    EXPECT_NE(err.find("4:21: constexpr sampler: unknown argument 'filter::cubic'"), std::string::npos) << err;
}

// ---- UnityPlayer built-in shapes (synthetic) ----

TEST(MslCompile, DesignatedInitializersCompoundLiteralsAndColorReturn) {
    const std::string src = std::string(kPrelude) + R"(
struct VIn { float4 pos [[attribute(0)]]; float4 color [[attribute(1)]]; };
struct Raster { float4 pos [[position]]; float4 color; float2 uv; };
vertex Raster v(VIn input [[stage_in]])
{
    Raster r = { input.pos, .uv = input.pos.zw, };
    r.color = input.color;
    return (Raster) { .pos = r.pos, .color = r.color, .uv = r.uv };
}
fragment half4 f(Raster input [[stage_in]], texture2d<half> tex [[texture(0)]])
{
    constexpr sampler s(address::clamp_to_edge, filter::linear);
    return half4(input.color) * tex.sample(s, input.uv);
}
)";
    std::vector<MslEntryPoint> eps;
    std::string err;
    ASSERT_TRUE(list_msl_entry_points(src, MslOptions{}, eps, err)) << err;
    ASSERT_EQ(eps.size(), 2u);
    std::vector<uint32_t> spv;
    MetallibFunction fn;
    for (const auto& e : eps) {
        ASSERT_TRUE(compile_msl_to_spirv(src, e.name, MslOptions{}, spv, fn, err)) << e.name << ": " << err;
        if (const char* dir = std::getenv("MLR_MSL_TEST_OUT")) {
            std::ofstream o(std::string(dir) + "/builtin_shape_" + e.name + ".spv", std::ios::binary);
            o.write(reinterpret_cast<const char*>(spv.data()), static_cast<std::streamsize>(spv.size() * 4));
        }
    }
    air::AirModule m;
    MetallibFunction f2;
    ASSERT_TRUE(compile_msl_to_air(src, "v", MslOptions{}, m, f2, err)) << err;
    ASSERT_EQ(m.output_meta.size(), 3u);
    EXPECT_EQ(m.output_meta[1].semantic, "air.vertex_output");
    EXPECT_EQ(m.output_meta[1].user_name, "color");
    ASSERT_TRUE(compile_msl_to_air(src, "f", MslOptions{}, m, f2, err)) << err;
    ASSERT_EQ(m.output_meta.size(), 1u);
    EXPECT_EQ(m.output_meta[0].semantic, "air.render_target");
    EXPECT_FALSE(compile_msl_to_air(std::string(kPrelude) +
                                        "struct R { float4 p [[position]]; };\n"
                                        "vertex R v() { return (R){ .q = float4(0) }; }\n",
                                    "", MslOptions{}, m, f2, err));
    EXPECT_NE(err.find("has no member 'q'"), std::string::npos) << err;
}

// HLSLcc's bit-field helpers (Unity UI shaders, Saleblazers 0.2.20): `template <int N>` over vec<T, N> next to a
// scalar function of the same name; N is deduced from the lane count and reads as a constant in the body.
TEST(MslCompile, IntegerTemplateParametersVecAndOverloads) {
    const std::string src = std::string(kPrelude) + R"(
struct Globals_Type { uint count; };
struct Vtx_Type { int value[4]; };
template <int N> vec<int, N> bitFieldExtractI(const vec<uint, N> width, const vec<uint, N> offset, const vec<int, N> src)
{
    vec<bool, N> isWidthZero = (width == 0);
    vec<bool, N> needsClamp = ((width + offset) < 32);
    vec<int, N> clampVersion = src << (32-(width+offset));
    clampVersion = clampVersion >> (32 - width);
    vec<int, N> simpleVersion = src >> offset;
    vec<int, N> res = select(simpleVersion, clampVersion, needsClamp);
    return select(res, vec<int, N>(0), isWidthZero) + vec<int, N>(N - N);
};
int bitFieldExtractI(uint width, uint offset, int src)
{
    return (width == 0) ? 0 : ((src << (32 - (width + offset))) >> (32 - width));
};
kernel void computeMain(
    constant Globals_Type& Globals [[ buffer(1) ]],
    device Vtx_Type *outV [[ buffer(0) ]],
    uint3 tid [[ thread_position_in_grid ]])
{
    int4 v = int4(tid.xyzx) * int(Globals.count);
    int4 a = bitFieldExtractI(uint4(8u), uint4(4u), v);
    int2 b = bitFieldExtractI(uint2(3u), uint2(1u), v.xy);
    int c = bitFieldExtractI(5u, 2u, v.x);
    outV[tid.x].value[0] = a.x + b.y + c;
}
)";
    std::vector<uint32_t> spv;
    ASSERT_EQ(spirv("kernel_int_template", src, &spv), "");
    air::AirModule m;
    // A lane count that the arguments do not agree on, and one outside 1..4, stay errors.
    EXPECT_NE(compile_air(std::string(kPrelude) +
                              "template <int N> vec<float, N> f(vec<float, N> a, vec<float, N> b) { return a + b; }\n"
                              "kernel void k(device float* o [[buffer(0)]]) { o[0] = f(float2(1.0), float3(1.0)).x; }\n",
                          m)
                  .find("two different values"),
              std::string::npos);
    EXPECT_NE(compile_air(std::string(kPrelude) +
                              "kernel void k(device float* o [[buffer(0)]]) { vec<float, 5> a = 0.0; o[0] = 0.0; }\n",
                          m)
                  .find("lane count"),
              std::string::npos);
}

// ---- kernels (Unity compute shaders, synthetic) ----

TEST(MslCompile, KernelWithDeviceWritesAsTypeTemplatesAndTextureWrite) {
    const std::string src = std::string(kPrelude) + R"(
struct Globals_Type { uint count; };
struct Vtx_Type { uint value[3]; };
template <typename U> U insertBits(const U width, const U offset, const U a, const U b)
{
    U mask = (((U(1) << width) - 1) << offset) & 0xffffffff;
    return ((a << offset) & mask) | (b & ~mask);
};
float scale2(float x) { if (x < 0.0) { return 0.0; } return x * 2.0; }
kernel void computeMain(
    constant Globals_Type& Globals [[ buffer(1) ]],
    const device Vtx_Type *inV [[ buffer(2) ]],
    device Vtx_Type *outV [[ buffer(0) ]],
    texture2d<float, access::write> outTex [[ texture(0) ]],
    uint3 tid [[ thread_position_in_grid ]],
    uint3 gid [[ threadgroup_position_in_grid ]],
    uint3 lid [[ thread_position_in_threadgroup ]])
{
    if (tid.x >= Globals.count) { return; }
    float3 p = float3(as_type<float>(inV[tid.x].value[0]), as_type<float>(inV[tid.x].value[1]),
                      as_type<float>(inV[tid.x].value[2]));
    p.x = scale2(p.x);
    outV[tid.x].value[0] = as_type<uint>(p.x);
    outV[tid.x].value[1] = insertBits(0x1u, 0x1u, gid.x, lid.x);
    outV[tid.x].value[2] = as_type<uint>(static_cast<float>(lid.y));
    outTex.write(float4(p, 1.0), tid.xy);
}
)";
    std::vector<uint32_t> spv;
    ASSERT_EQ(spirv("kernel_unity_like", src, &spv), "");
    air::AirModule m;
    ASSERT_EQ(compile_air(src, m), "");
    EXPECT_EQ(m.stage, ShaderStage::Compute);
    bool tid = false, write = false;
    for (const auto& pm : m.param_meta) tid |= pm.semantic == "air.thread_position_in_grid";
    for (const auto& v : m.values) write |= v.name.rfind("air.write_texture_2d", 0) == 0;
    EXPECT_TRUE(tid);
    EXPECT_TRUE(write);
    // A kernel must return void; device writes outside kernels, a helper without a final return and a half / 32-bit
    // as_type stay errors.
    EXPECT_NE(compile_air(std::string(kPrelude) + "kernel float k() { return 1.0; }\n", m).find("must return void"),
              std::string::npos);
    // Device memory writes outside kernels are allowed since 0.2.28 (vertex / fragment stores, Unity 6's shaders).
    EXPECT_EQ(compile_air(std::string(kPrelude) +
                              "struct R { float4 p [[position]]; };\n"
                              "vertex R v(device float* b [[buffer(0)]]) { b[0] = 1.0; R r; r.p = float4(0); return r; }\n",
                          m),
              "");
    EXPECT_NE(compile_air(std::string(kPrelude) + "float f(float x) { if (x > 0.0) { return x; } }\n"
                                                  "kernel void k(device float* b [[buffer(0)]]) { b[0] = f(1.0); }\n",
                          m)
                  .find("can end without returning a value"),
              std::string::npos);
    EXPECT_NE(compile_air(std::string(kPrelude) + "kernel void k(device half* b [[buffer(0)]]) { b[0] = as_type<half>(1u); }\n",
                          m)
                  .find("as_type<half> of uint is not supported"),
              std::string::npos);
}

// ---- packed library functions (newLibraryWithSource:) ----

TEST(MslPacked, RoundTripAndKey) {
    MslOptions a, b;
    b.defines = {{"XLT_REMAP_O", "{0, 1, 2, 3, 4, 5, 6, 7}"}};
    MetallibFunction fa, fb;
    make_msl_function(kVertex, a, {"xlatMtlMain", ShaderStage::Vertex}, fa);
    make_msl_function(kVertex, b, {"xlatMtlMain", ShaderStage::Vertex}, fb);
    EXPECT_TRUE(is_msl_function(fa));
    EXPECT_EQ(fa.name, "xlatMtlMain");
    EXPECT_EQ(fa.stage, ShaderStage::Vertex);
    EXPECT_NE(fa.hash, fb.hash);
    std::string src, entry;
    MslOptions back;
    ASSERT_TRUE(unpack_msl_function(fb, src, entry, back));
    EXPECT_EQ(src, kVertex);
    EXPECT_EQ(entry, "xlatMtlMain");
    ASSERT_EQ(back.defines.size(), 1u);
    EXPECT_EQ(back.defines[0].second, "{0, 1, 2, 3, 4, 5, 6, 7}");
    std::vector<uint32_t> spv;
    std::string err;
    ASSERT_TRUE(compile_msl_function_to_spirv(fa, spv, err)) << err;
    EXPECT_EQ(spv[0], 0x07230203u);
    fa.bitcode.pop_back();
    EXPECT_FALSE(compile_msl_function_to_spirv(fa, spv, err));
    MetallibFunction plain;
    plain.bitcode = {0xDE, 0xC0, 0x17, 0x0B, 0, 0, 0, 0};
    EXPECT_FALSE(is_msl_function(plain));
}

// ---- function constants (Unity 6 HLSLcc style: render pass output remap, conditional base vertex) ----

namespace {

template <typename T>
FunctionConstantValue fcv(uint32_t index, uint32_t mtl_type, T value, const std::string& name = "") {
    FunctionConstantValue v;
    v.index = index;
    v.name = name;
    v.type = mtl_type;
    v.bytes.resize(sizeof(T));
    std::memcpy(v.bytes.data(), &value, sizeof(T));
    return v;
}

const std::string kFcVertex = std::string(kPrelude) + R"(
constant uint32_t rp_output_remap_mask [[ function_constant(1) ]];
constant const uint rp_output_remap_0 = (rp_output_remap_mask >> 0) & 0xF;
constant bool has_base_vertex_instance [[ function_constant(4) ]];
struct VGlobals_Type
{
    float4 _BlitScaleBias;
};
struct Mtl_VertexOut
{
    float4 mtl_Position [[ position ]];
    float2 TEXCOORD0 [[ user(TEXCOORD0) ]];
};
vertex Mtl_VertexOut xlatMtlMain(
    constant VGlobals_Type& VGlobals [[ buffer(0) ]],
    uint mtl_VertexID [[ vertex_id ]],
    uint mtl_BaseVertex [[ base_vertex, function_constant(has_base_vertex_instance) ]])
{
    if(has_base_vertex_instance)
        mtl_VertexID = mtl_VertexID - mtl_BaseVertex;
    Mtl_VertexOut output;
    int32_t u_xlati0 = int32_t(mtl_VertexID & 1u);
    uint32_t u_xlatu1 = uint32_t(mtl_VertexID >> 1u);
    output.TEXCOORD0.xy = float2(float(u_xlati0), float(u_xlatu1)) * VGlobals._BlitScaleBias.xy + VGlobals._BlitScaleBias.zw;
    output.mtl_Position = float4(float2(float(u_xlati0), float(u_xlatu1)) * 2.0 - 1.0, 0.0, 1.0);
    return output;
}
)";

const std::string kFcFragment = std::string(kPrelude) + R"(
constant uint32_t rp_output_remap_mask [[ function_constant(1) ]];
constant const uint rp_output_remap_0 = (rp_output_remap_mask >> 0) & 0xF;
constant const uint rp_output_remap_1 = (rp_output_remap_mask >> 4) & 0xF;
constant float fc_scale [[ function_constant(2) ]];
constant int2 fc_offset [[ function_constant(3) ]];
struct Mtl_FragmentIn
{
    float2 TEXCOORD0 [[ user(TEXCOORD0) ]] ;
};
struct Mtl_FragmentOut
{
    half4 SV_Target0 [[ color(rp_output_remap_0) ]];
    half4 SV_Target1 [[ color(rp_output_remap_1) ]];
};
fragment Mtl_FragmentOut xlatMtlMain(
    texture2d<half, access::sample > _BlitTexture [[ texture(0) ]] ,
    sampler sampler_BlitTexture [[ sampler (0) ]] ,
    Mtl_FragmentIn input [[ stage_in ]])
{
    Mtl_FragmentOut output;
    float s = is_function_constant_defined(fc_scale) ? fc_scale : 1.0;
    output.SV_Target0 = _BlitTexture.sample(sampler_BlitTexture, input.TEXCOORD0.xy) * half(s);
    output.SV_Target1 = half4(float4(float2(fc_offset), 0.0, 1.0));
    return output;
}
)";

}  // namespace

TEST(MslFunctionConstants, ConditionalParameterExistsOnlyWhenTheConstantIsTrue) {
    MetallibFunction fn;
    std::string err;
    air::AirModule plain, with_bv, without_bv;
    // No values: every constant undefined, has_base_vertex_instance false, no base_vertex parameter.
    ASSERT_TRUE(compile_msl_to_air(kFcVertex, "", MslOptions{}, plain, fn, err)) << err;
    ASSERT_EQ(plain.param_meta.size(), 2u);
    EXPECT_EQ(plain.param_meta[1].semantic, "air.vertex_id");
    MslOptions on;
    on.constants = {fcv<uint8_t>(4, 53 /* MTLDataTypeBool */, 1)};
    ASSERT_TRUE(compile_msl_to_air(kFcVertex, "", on, with_bv, fn, err)) << err;
    ASSERT_EQ(with_bv.param_meta.size(), 3u);
    EXPECT_EQ(with_bv.param_meta[2].semantic, "air.base_vertex");
    MslOptions off;
    off.constants = {fcv<uint8_t>(0, 53, 1, ""), fcv<uint8_t>(UINT32_MAX, 53, 0, "has_base_vertex_instance")};
    ASSERT_TRUE(compile_msl_to_air(kFcVertex, "", off, without_bv, fn, err)) << err;  // set by name, false
    EXPECT_EQ(without_bv.param_meta.size(), 2u);
    EXPECT_EQ(spirv("fc_vertex_plain", kFcVertex), "");
    EXPECT_EQ(spirv("fc_vertex_base_vertex", kFcVertex, nullptr, on), "");
}

TEST(MslFunctionConstants, OutputRemapFollowsTheMask) {
    MetallibFunction fn;
    std::string err;
    for (uint32_t mask : {0x10u, 0x01u}) {
        MslOptions o;
        struct I2 {
            int32_t x, y;
        };
        o.constants = {fcv<uint32_t>(1, 33 /* MTLDataTypeUInt */, mask), fcv<float>(2, 3 /* Float */, 0.5f),
                       fcv<I2>(3, 30 /* Int2 */, I2{-3, 7})};
        air::AirModule m;
        ASSERT_TRUE(compile_msl_to_air(kFcFragment, "", o, m, fn, err)) << err;
        ASSERT_EQ(m.output_meta.size(), 2u);
        EXPECT_EQ(m.output_meta[0].render_target, mask & 0xF);
        EXPECT_EQ(m.output_meta[1].render_target, (mask >> 4) & 0xF);
        EXPECT_EQ(spirv("fc_fragment_" + std::to_string(mask), kFcFragment, nullptr, o), "");
    }
}

// A clear shader as UnityPlayer builds it: each color output exists only when its bit of the mask constant is set.
TEST(MslFunctionConstants, ConditionalOutputExistsOnlyWhenTheConstantIsTrue) {
    const std::string src = std::string(kPrelude) + R"(
constant uint mask [[function_constant(120)]];
constant const bool on0 = mask & 1;
constant const bool on1 = mask & 2;
constant const bool on2 = mask & 4;
struct Out
{
    float4 c0 [[color(0), function_constant(on0)]];
    float4 c1 [[color(1), function_constant(on1)]];
    float4 c2 [[color(2), function_constant(on2)]];
};
fragment Out clear_fs(float4 p [[position]])
{
    Out o;
    if (on0) o.c0 = p;
    if (on1) o.c1 = p;
    if (on2) o.c2 = p;
    return o;
}
)";
    MetallibFunction fn;
    std::string err;
    MslOptions some;
    some.constants = {fcv<uint32_t>(120, 33 /* MTLDataTypeUInt */, 5u)};
    air::AirModule m;
    ASSERT_TRUE(compile_msl_to_air(src, "", some, m, fn, err)) << err;
    ASSERT_EQ(m.output_meta.size(), 2u);
    EXPECT_EQ(m.output_meta[0].render_target, 0u);
    EXPECT_EQ(m.output_meta[1].render_target, 2u);
    EXPECT_EQ(m.output_meta[1].field_idx, 2u);
    EXPECT_EQ(spirv("fc_outputs_0_2", src, nullptr, some), "");
    // No value (how a library is checked when it is made) and mask 0: no color output at all.
    air::AirModule none;
    ASSERT_TRUE(compile_msl_to_air(src, "", MslOptions{}, none, fn, err)) << err;
    for (const auto& om : none.output_meta) EXPECT_NE(om.semantic, "air.render_target");
    EXPECT_EQ(spirv("fc_outputs_none", src), "");
}

TEST(MslFunctionConstants, IsDefinedNeedsAFunctionConstant) {
    const std::string src = std::string(kPrelude) + R"(
constant float k = 1.0;
fragment float4 f() { return is_function_constant_defined(k) ? float4(1.0) : float4(0.0); }
)";
    air::AirModule m;
    EXPECT_NE(compile_air(src, m).find("takes the name of a function constant"), std::string::npos);
    const std::string bad = std::string(kPrelude) + "constant float g [[ function_constant(0) ]] = 1.0;\n"
                                                    "fragment float4 f() { return float4(g); }\n";
    EXPECT_NE(compile_air(bad, m).find("no initializer"), std::string::npos);
}

TEST(MslFunctionConstants, FixedWidthTypedefs) {
    const std::string src = std::string(kPrelude) + R"(
constant uint32_t kMask = 0xF0u;
constant int32_t kBias = -2;
fragment float4 f(float4 p [[ position ]]) {
    uint32_t x = uint32_t(p.x) & kMask;
    int32_t y = int32_t(x) + kBias;
    return float4(float(y));
}
)";
    EXPECT_EQ(spirv("typedefs", src), "");
    const std::string wide = std::string(kPrelude) + "fragment float4 f() { uint64_t z = 0; return float4(0.0); }\n";
    air::AirModule m;
    EXPECT_NE(compile_air(wide, m), "");  // 64-bit integers stay unsupported, with a message
}

TEST(MslFunctionConstants, SpecialisedPackedFunction) {
    MetallibFunction base, spec_a, spec_b, spec_none;
    make_msl_function(kFcVertex, MslOptions{}, {"xlatMtlMain", ShaderStage::Vertex}, base);
    make_specialized_function(base, {fcv<uint8_t>(4, 53, 1)}, spec_a);
    make_specialized_function(base, {fcv<uint8_t>(4, 53, 0)}, spec_b);
    make_specialized_function(base, {}, spec_none);
    EXPECT_FALSE(is_msl_function(spec_a));  // wrapped
    EXPECT_NE(spec_a.hash, base.hash);
    EXPECT_NE(spec_a.hash, spec_b.hash);
    EXPECT_NE(spec_none.hash, base.hash);
    EXPECT_EQ(spec_a.name, base.name);
    EXPECT_EQ(spec_a.stage, base.stage);
    std::vector<FunctionConstantValue> vals;
    MetallibFunction inner;
    ASSERT_TRUE(split_specialized_function(spec_a, &vals, &inner));
    ASSERT_EQ(vals.size(), 1u);
    EXPECT_EQ(vals[0].index, 4u);
    EXPECT_EQ(vals[0].type, 53u);
    EXPECT_EQ(inner.bitcode, base.bitcode);
    EXPECT_FALSE(split_specialized_function(base, &vals, &inner));
    std::vector<uint32_t> spv_a, spv_b;
    std::string err;
    ASSERT_TRUE(compile_msl_function_to_spirv(spec_a, spv_a, err)) << err;
    ASSERT_TRUE(compile_msl_function_to_spirv(spec_b, spv_b, err)) << err;
    EXPECT_NE(spv_a, spv_b);  // the base_vertex input exists only in spec_a
    bool is_f = false;
    double f = 0;
    int64_t i = 0;
    const FunctionConstantValue neg = fcv<int16_t>(0, 37 /* Short */, -5);
    ASSERT_TRUE(function_constant_component(neg, 0, is_f, f, i));
    EXPECT_FALSE(is_f);
    EXPECT_EQ(i, -5);
    const FunctionConstantValue h = fcv<uint16_t>(0, 16 /* Half */, 0x3C00);
    ASSERT_TRUE(function_constant_component(h, 0, is_f, f, i));
    EXPECT_TRUE(is_f);
    EXPECT_DOUBLE_EQ(f, 1.0);
    EXPECT_EQ(function_constant_bytes(5 /* Float3 */), 12u);
    EXPECT_EQ(function_constant_bytes(60 /* struct */), 0u);
}

// ---- Unity 6 shapes (synthetic, written for the tests): framebuffer fetch, 16-bit ints, atomics, MS arrays, VRR ----

namespace {
const std::string kFetchFragment = std::string(kPrelude) + R"(
constant uint32_t rp_input_remap_mask [[ function_constant(0) ]];
constant const uint rp_input_remap_0 = (rp_input_remap_mask >> 0) & 0xF;
constant const uint rp_input_remap_1 = (rp_input_remap_mask >> 4) & 0xF;
constant bool has_framebuffer_fetch [[ function_constant(2) ]];
constant bool has_no_framebuffer_fetch = !has_framebuffer_fetch;
struct Mtl_FragmentOut { half4 SV_Target0 [[ color(0) ]]; };
fragment Mtl_FragmentOut xlatMtlMain(
    float4 hlslcc_FragCoord [[ position ]],
    half4 inColor [[ color(rp_input_remap_0), function_constant(has_framebuffer_fetch) ]],
    uint4 inIds [[ color(rp_input_remap_1), function_constant(has_framebuffer_fetch) ]],
    texture2d<half, access::read> fallback [[ texture(0), function_constant(has_no_framebuffer_fetch) ]])
{
    Mtl_FragmentOut output;
    half4 c = has_framebuffer_fetch ? inColor : fallback.read(uint2(hlslcc_FragCoord.xy));
    if (has_framebuffer_fetch && inIds.x == 3u) c = c * half(0.5);
    output.SV_Target0 = c;
    return output;
}
)";
}  // namespace

TEST(MslUnity6, FramebufferFetchIsAnInputAttachment) {
    MetallibFunction fn;
    std::string err;
    MslOptions on;
    on.constants = {fcv<uint32_t>(0, 33, 0x10u), fcv<uint8_t>(2, 53, 1)};
    air::AirModule m;
    ASSERT_TRUE(compile_msl_to_air(kFetchFragment, "", on, m, fn, err)) << err;
    int targets = 0;
    for (const auto& p : m.param_meta) {
        if (p.semantic == "air.render_target") {
            EXPECT_EQ(p.location_idx, targets == 0 ? 0u : 1u);  // the input remap mask 0x10: color0 -> 0, color1 -> 1
            ++targets;
        }
    }
    EXPECT_EQ(targets, 2);
    std::vector<uint32_t> words;
    ASSERT_EQ(spirv("unity_fetch_on", kFetchFragment, &words, on), "");
    EXPECT_EQ(spirv_fetch_attachment_mask(words), 0x3u);
    MslOptions off;
    off.constants = {fcv<uint32_t>(0, 33, 0x10u), fcv<uint8_t>(2, 53, 0)};
    ASSERT_EQ(spirv("unity_fetch_off", kFetchFragment, &words, off), "");
    EXPECT_EQ(spirv_fetch_attachment_mask(words), 0u);  // the texture read instead, no input attachment
}

TEST(MslUnity6, ShortsPopcountAtomicsAndFragmentWrites) {
    const std::string src = std::string(kPrelude) + R"(
kernel void k(device atomic_uint* counter [[ buffer(0) ]], device uint* out [[ buffer(1) ]],
              texture2d_ms_array<float, access::read> ms [[ texture(0) ]],
              ushort2 tid [[ thread_position_in_grid ]], ushort2 gid [[ threadgroup_position_in_grid ]])
{
    ushort3 a = ushort3(tid, gid.x);
    short s = short(a.x) - short(a.y);
    uint bits = popcount(uint(a.z) | 0xF0u);
    uint prev = atomic_fetch_add_explicit(counter, bits, memory_order::memory_order_relaxed);
    atomic_fetch_max_explicit(counter, uint(int(s) & 0xFF), memory_order_relaxed);
    float4 v = ms.read(uint2(tid), 1u, 0u);
    out[tid.x] = prev + uint(v.x) + atomic_load_explicit(counter, memory_order_relaxed);
}
fragment float4 f(float4 p [[ position ]], device uint* hist [[ buffer(0) ]],
                  texture2d<float, access::write> o [[ texture(1) ]])
{
    hist[uint(p.x)] = 1u;
    o.write(float4(1.0), uint2(p.xy));
    return float4(0.0);
}
)";
    std::vector<MslEntryPoint> eps;
    std::string err;
    ASSERT_TRUE(list_msl_entry_points(src, MslOptions{}, eps, err)) << err;
    ASSERT_EQ(eps.size(), 2u);
    for (const auto& ep : eps) {
        MetallibFunction fn;
        std::vector<uint32_t> spv;
        ASSERT_TRUE(compile_msl_to_spirv(src, ep.name, MslOptions{}, spv, fn, err)) << ep.name << ": " << err;
        if (const char* dir = std::getenv("MLR_MSL_TEST_OUT")) {
            std::ofstream f(std::string(dir) + "/unity_misc_" + ep.name + ".spv", std::ios::binary);
            f.write(reinterpret_cast<const char*>(spv.data()), static_cast<std::streamsize>(spv.size() * 4));
        }
    }
}

TEST(MslUnity6, VrrDecoderIsTheIdentity) {
    const std::string src = std::string(kPrelude) + R"(
constant bool has_vrr_api [[ function_constant(3) ]];
struct Mtl_VrrData { constant rasterization_rate_map_decoder* vrrData; };
fragment float4 f(float4 p [[ position ]], constant Mtl_VrrData& mtl_VrrBuffer [[ buffer(27), function_constant(has_vrr_api) ]])
{
    float2 q = p.xy;
    if (has_vrr_api) {
        rasterization_rate_map_decoder mtl_VrrMap(*(constant rasterization_rate_map_data*)(&mtl_VrrBuffer.vrrData));
        q = mtl_VrrMap.map_physical_to_screen_coordinates(p.xy, 0);
    }
    return float4(q, 0.0, 1.0);
}
)";
    MslOptions on;
    on.constants = {fcv<uint8_t>(3, 53, 1)};
    EXPECT_EQ(spirv("unity_vrr_on", src, nullptr, on), "");
    MslOptions off;
    off.constants = {fcv<uint8_t>(3, 53, 0)};
    EXPECT_EQ(spirv("unity_vrr_off", src, nullptr, off), "");
}

TEST(MslEntryPoints, ListsAll) {
    std::vector<MslEntryPoint> eps;
    std::string err;
    ASSERT_TRUE(list_msl_entry_points(kVertex + "\nfragment void f2() { }\n", MslOptions{}, eps, err)) << err;
    ASSERT_EQ(eps.size(), 2u);
    EXPECT_EQ(eps[0].name, "xlatMtlMain");
    EXPECT_EQ(eps[1].stage, ShaderStage::Fragment);
}

// ---- tessellation (HLSLcc's hull kernel + post-tessellation vertex function) ----

namespace {

const char* kTessCommon = R"(
struct Params_Type { float4 scale; };
struct VIn { float4 pos [[ attribute(0) ]]; float2 uv [[ attribute(1) ]]; };
struct VOut { float4 P [[ user(P0) ]]; float3 N [[ user(N0) ]]; uint inst [[ user(I0) ]]; };
struct CP { float4 P [[ user(P0) ]]; float3 N [[ user(N0) ]]; uint inst [[ user(I0) ]]; };
struct CPIn { float4 P [[ attribute(2) ]]; float3 N [[ attribute(3) ]]; uint inst [[ attribute(4) ]]; };
struct PatchInfo { uint numPatches; ushort numControlPointsPerPatch; };
struct HullIn { VOut cp[3]; };
)";

}  // namespace

TEST(MslTessellation, HullKernelWithThreadgroupPatchesAndFactorBuffer) {
    const std::string src = std::string(kPrelude) + kTessCommon + R"(
static VOut vertexFunction(constant Params_Type& Params [[ buffer(0) ]], const constant float4* Offsets [[ buffer(1) ]],
                           texture2d<float, access::sample > Height [[ texture(0) ]], uint inst, VIn input)
{
    constexpr sampler s(filter::linear, address::clamp_to_edge);
    VOut o;
    o.P = input.pos * Params.scale + Offsets[inst];
    o.P.y += Height.sample(s, input.uv, level(0.0)).x;
    o.N = float3(0.0, 1.0, 0.0);
    o.inst = inst;
    return o;
}
kernel void patchKernel(
    constant Params_Type& Params [[ buffer(0) ]],
    const constant float4* Offsets [[ buffer(1) ]],
    texture2d<float, access::sample > Height [[ texture(0) ]],
    VIn vertexInput [[ stage_in ]],
    uint2 tID [[ thread_position_in_grid ]],
    ushort2 groupID [[ threadgroup_position_in_grid ]],
    device CP *controlPoints [[ buffer(5) ]],
    device MTLTriangleTessellationFactorsHalf *tessFactors [[ buffer(6) ]],
    constant PatchInfo &patchInfo [[ buffer(7) ]])
{
    CP output;
    const uint numPatchesInThreadGroup = 10;
    const uint patchID = (tID.x / patchInfo.numControlPointsPerPatch);
    const bool patchValid = (patchID < patchInfo.numPatches);
    const uint inst = groupID.y;
    const uint controlPointID = (tID.x % patchInfo.numControlPointsPerPatch);
    threadgroup HullIn inputGroup[numPatchesInThreadGroup];
    threadgroup HullIn &input = inputGroup[patchID % numPatchesInThreadGroup];
    MTLTriangleTessellationFactorsHalf tessFactor;
    if (patchValid) {
        input.cp[controlPointID] = vertexFunction(Params, Offsets, Height, inst, vertexInput);
        output.P = input.cp[controlPointID].P;
        output.N = input.cp[controlPointID].N;
        output.inst = input.cp[controlPointID].inst;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if (!patchValid) {
        return;
    }
    float4 f = min(float4(input.cp[0].P.x, input.cp[1].P.x, input.cp[2].P.x, 1.0), float4(64.0));
    tessFactor.edgeTessellationFactor[0] = f.x;
    tessFactor.edgeTessellationFactor[1] = f.y;
    tessFactor.edgeTessellationFactor[2] = f.z;
    tessFactor.insideTessellationFactor = f.w;
    controlPoints[tID.x] = output;
    tessFactors[inst * patchInfo.numPatches + patchID] = tessFactor;
}
)";
    std::vector<uint32_t> spv;
    ASSERT_EQ(spirv("tess_hull_kernel", src, &spv), "");
    air::AirModule m;
    ASSERT_EQ(compile_air(src, m), "");
    EXPECT_EQ(m.stage, ShaderStage::Compute);
    // [[stage_in]] of a kernel: one air.stage_in parameter per attribute.
    std::vector<uint32_t> stage_in;
    for (const auto& pm : m.param_meta) {
        if (pm.semantic == "air.stage_in") stage_in.push_back(pm.location_idx);
    }
    EXPECT_EQ(stage_in, (std::vector<uint32_t>{0, 1}));
    // The threadgroup array is an addrspace(3) global; the barrier is air.wg.barrier(mem_threadgroup = 2, 1).
    bool tg = false, barrier = false;
    for (const auto& v : m.values) {
        tg |= v.kind == air::AirValue::Global && v.addrspace == 3 && v.name == "inputGroup";
        barrier |= v.name == "air.wg.barrier";
    }
    EXPECT_TRUE(tg);
    EXPECT_TRUE(barrier);
    // The factor record is 8 bytes: half[3] + half.
    bool rec = false;
    for (size_t t = 0; t < m.types.size(); ++t) {
        if (m.types[t].name == "struct.MTLTriangleTessellationFactorsHalf") {
            rec = true;
            EXPECT_EQ(air::air_type_byte_size(m, static_cast<uint32_t>(t)), 8u);
        }
    }
    EXPECT_TRUE(rec);

    // A barrier outside a kernel, threadgroup memory outside a kernel and an unknown mem_flags stay errors.
    EXPECT_NE(compile_air(std::string(kPrelude) + "kernel void k() { threadgroup_barrier(mem_flags::mem_bogus); }\n", m)
                  .find("mem_flags"),
              std::string::npos);
    EXPECT_NE(compile_air(std::string(kPrelude) +
                              "fragment float4 f() { threadgroup float x[4]; return float4(0.0); }\n", m)
                  .find("threadgroup variable outside a kernel"),
              std::string::npos);
}

TEST(MslTessellation, PostTessellationVertexFunction) {
    const std::string src = std::string(kPrelude) + kTessCommon + R"(
constant bool has_base_vertex_instance [[ function_constant(4) ]];
struct VInPostTess { patch_control_point<CPIn> cp; };
struct VOutPostTess { float4 pos [[ position, invariant ]]; float3 N [[ user(N0) ]]; uint inst [[ user(I0) ]]; };
[[patch(triangle, 3)]] vertex VOutPostTess xlatMtlMain(
    constant Params_Type& Params [[ buffer(0) ]],
    uint mtl_InstanceID [[ instance_id ]],
    uint mtl_BaseInstance [[ base_instance, function_constant(has_base_vertex_instance) ]],
    float3 tc [[ position_in_patch ]],
    uint patchID [[ patch_id ]],
    const device MTLTriangleTessellationFactorsHalf *tessFactors [[ buffer(6) ]],
    VInPostTess input [[ stage_in ]])
{
    VOutPostTess o;
    MTLTriangleTessellationFactorsHalf tessFactor;
    tessFactor = tessFactors[patchID];
    float3 p = tc.x * input.cp[0].P.xyz + tc.y * input.cp[1].P.xyz + tc.z * input.cp[2].P.xyz;
    o.pos = float4(p * Params.scale.xyz, float(tessFactor.insideTessellationFactor));
    o.N = input.cp[0].N;
    o.inst = input.cp[0].inst;
    return o;
}
)";
    std::vector<uint32_t> spv;
    ASSERT_EQ(spirv("tess_post_vertex", src, &spv), "");
    air::AirModule m;
    ASSERT_EQ(compile_air(src, m), "");
    EXPECT_EQ(m.stage, ShaderStage::Vertex);
    EXPECT_EQ(m.patch_type, 1u);
    EXPECT_EQ(m.patch_cps, 3u);
    ASSERT_EQ(m.patch_cp_inputs.size(), 3u);
    EXPECT_EQ(m.patch_cp_inputs[0].location, 2u);
    EXPECT_EQ(m.patch_cp_inputs[1].type_name, "float3");
    EXPECT_EQ(m.patch_cp_inputs[2].location, 4u);
    bool cp = false, pip = false, pid = false, iid = false;
    for (const auto& pm : m.param_meta) {
        cp |= pm.semantic == "air.patch_control_point_input";
        pip |= pm.semantic == "air.position_in_patch";
        pid |= pm.semantic == "air.patch_id";
        iid |= pm.semantic == "air.instance_id";
    }
    EXPECT_TRUE(cp && pip && pid);
    EXPECT_FALSE(iid);  // declared but unused: left out (TessellationEvaluation has no instance index)
    bool cpfn = false;
    for (const auto& v : m.values) cpfn |= v.name == "xlatMtlMain.MTL_CONTROL_POINT_FN";
    EXPECT_TRUE(cpfn);
    // The module is a TessellationEvaluation shader (OpEntryPoint execution model 2).
    bool tes = false;
    for (size_t i = 5; i < spv.size();) {
        const uint32_t wc = spv[i] >> 16, op = spv[i] & 0xFFFF;
        if (op == 15 && wc > 1) tes = spv[i + 1] == 2;
        i += wc ? wc : 1;
    }
    EXPECT_TRUE(tes);

    // Reading the instance index there is not supported, and position_in_patch outside one is an error.
    std::string bad = src;
    bad.replace(bad.find("o.inst = input.cp[0].inst;"), 26, "o.inst = mtl_InstanceID;  ");
    EXPECT_NE(compile_air(bad, m).find("post-tessellation vertex function is not supported"), std::string::npos);
    EXPECT_NE(compile_air(std::string(kPrelude) +
                              "struct R { float4 p [[position]]; };\n"
                              "vertex R v(float3 tc [[position_in_patch]]) { R r; r.p = float4(tc, 1.0); return r; }\n",
                          m)
                  .find("outside a post-tessellation vertex function"),
              std::string::npos);
}