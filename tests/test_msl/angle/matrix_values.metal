#include <metal_stdlib>
using namespace metal;
struct VOut { float4 pos [[position]]; float4 a; float4 b; float4 c; float4 d; };
float4 helper(thread VOut & o, float4x4 m) { o.d = m[1]; return m * float4(1.0, 2.0, 3.0, 4.0); }
vertex VOut vmain(uint vid [[vertex_id]]) {
    float4x4 m = float4x4(float4(1, 2, 3, 4), float4(5, 6, 7, 8), float4(9, 10, 11, 12), float4(13, 14, 15, 16));
    float4 v = float4(1.0, 0.5, 0.25, 2.0);
    VOut o;
    o.pos = m * v;                       // columns: 1*c0 + 0.5*c1 + 0.25*c2 + 2*c3
    o.a = v * m;                         // dot(v, c_j)
    float2x2 n = float2x2(2.0);          // diagonal
    float2x2 k = float2x2(1, 2, 3, 4) * n;
    o.b = float4(k[0], k[1]);
    o.c = helper(o, m * 0.5);
    float4 u = unpack_snorm4x8_to_float(0x80FF7F00u);
    o.d = o.d + u;
    return o;
}
