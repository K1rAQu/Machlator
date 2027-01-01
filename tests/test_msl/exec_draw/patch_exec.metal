#include <metal_stdlib>
using namespace metal;

// A post-tessellation vertex function with attributes of the whole patch, drawn by run_patch_exec_test.py: one member of
// [[stage_in]] by itself, the others in a struct (as Feral's Direct3D shaders have them). The patch covers the target.

struct Point {
    float4 p [[attribute(0)]];
};
struct PatchInput {
    float4 a [[attribute(1)]];
    uint2 b [[attribute(2)]];
    float c [[attribute(3)]];
};
struct Input {
    PatchInput patch;
    patch_control_point<Point> points;
    int3 d [[attribute(5)]];
};
struct Varyings {
    float4 p [[position]];
    float4 a [[user(locn0), flat]];
    uint4 b [[user(locn1), flat]];
    float2 c [[user(locn2), flat]];
    int4 d [[user(locn3), flat]];
};

static float first_of(PatchInput patch) { return patch.c; }

[[patch(triangle, 3)]] vertex Varyings patch_v(Input in [[stage_in]], float3 at [[position_in_patch]], uint id [[patch_id]]) {
    Varyings o;
    o.p = in.points[0].p * at.x + in.points[1].p * at.y + in.points[2].p * at.z;
    o.a = in.patch.a;
    o.b = uint4(in.patch.b, id, 0u);
    o.c = float2(first_of(in.patch), 1.0);
    o.d = int4(in.d, 0);
    return o;
}

static float2 halves(uint v) { return float2(v & 0xFFFFu, v >> 16u); }

fragment float4 a_f(Varyings in [[stage_in]]) { return in.a; }
fragment float4 b_f(Varyings in [[stage_in]]) { return float4(halves(in.b.x), halves(in.b.y)); }
fragment float4 c_f(Varyings in [[stage_in]]) { return float4(in.c.x, float(in.b.z), halves(uint(in.d.z))); }
fragment float4 d_f(Varyings in [[stage_in]]) { return float4(halves(uint(in.d.x)), halves(uint(in.d.y))); }