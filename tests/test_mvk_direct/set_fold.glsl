#version 450
// One source for all shaders of set_fold_test.cpp. SETS: how many descriptor sets the shader uses (3, 8 or 10). The stage
// comes from the command line. Every value a shader can reach through its sets goes into the output buffer.
#extension GL_EXT_samplerless_texture_functions : require

#ifdef VERTEX
void main() { gl_Position = vec4(vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0, 0.0, 1.0); }
#else

layout(set = 0, binding = 0) uniform sampler S;
layout(set = 1, binding = 0) uniform texture2D T0;
layout(set = 1, binding = 3) uniform texture2D T1;
layout(set = 2, binding = 0) buffer Out { uint v[]; } o;
#if SETS > 3
layout(set = 4, binding = 1) readonly buffer I4 { uint v[]; } i4;
layout(set = 6, binding = 0) uniform U6 { uvec4 v[4]; } u6;
layout(set = 7, binding = 0) uniform U7 { uvec4 v[4]; } u7;
layout(set = 7, binding = 2) uniform texture2D T7[2];
#endif
#if SETS > 8
layout(set = 8, binding = 1) uniform U8a { uvec4 v[4]; } u8a;
layout(set = 8, binding = 4) uniform U8b { uvec4 v[4]; } u8b;
layout(set = 9, binding = 0) uniform U9 { uvec4 v[4]; } u9;
layout(set = 9, binding = 1) readonly buffer I9 { uint v[]; } i9;
#endif
layout(push_constant) uniform Push { uint slot; } p;

#ifdef COMPUTE
layout(local_size_x = 1) in;
#endif

uint pic(texture2D t) { return packUnorm4x8(textureLod(sampler2D(t, S), vec2(0.5), 0.0)); }

void main() {
    uint at = p.slot * 16u;
    o.v[at + 0u] = 0xC0DE0000u + uint(SETS);
    o.v[at + 1u] = pic(T0);
    o.v[at + 2u] = pic(T1);
#if SETS > 3
    o.v[at + 3u] = i4.v[1];
    o.v[at + 4u] = u6.v[1].y;
    o.v[at + 5u] = u7.v[2].z;
    o.v[at + 6u] = pic(T7[0]);
    o.v[at + 7u] = pic(T7[1]);
#endif
#if SETS > 8
    o.v[at + 8u] = u8a.v[0].x;
    o.v[at + 9u] = u8b.v[3].w;
    o.v[at + 10u] = u9.v[1].x;
    o.v[at + 11u] = i9.v[2];
#endif
}
#endif