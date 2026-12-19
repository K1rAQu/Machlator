// Synthetic test source in the shape of ANGLE's Metal back end output: a float4x4 uniform times the position, thread
// reference parameters (one bound to the [[stage_in]] struct), a struct-member alias macro, metal:: locals,
// unpack_snorm4x8_to_float, and a conditional return type macro.
#include <metal_stdlib>
#define ANGLE_ALWAYS_INLINE __attribute__((always_inline))
using namespace metal;

struct ANGLE_Uniforms
{
  metal::float4x4 _uMVP;
  metal::float3x3 _uNormal;
  uint32_t ANGLE_flipXY;
};

struct ANGLE_VertexInMod
{
#define ANGLE_ALIASED_a_position ANGLE_modified.ANGLE_ATTRIBUTE_0
  float4 ANGLE_ATTRIBUTE_0[[attribute(0)]];
  float3 ANGLE_ATTRIBUTE_1[[attribute(1)]];
};

struct ANGLE_VertexOut
{
  metal::float3 _uv_normal;
  metal::float4 gl_Position [[position]];
};

struct ANGLE_VertexIn
{
  metal::float4 _ua_position;
  metal::float3 _ua_normal;
};

#if TRANSFORM_FEEDBACK_ENABLED
    #define __VERTEX_OUT(args) void
#else
    #define __VERTEX_OUT(args) args
#endif

void ANGLE_0_main(thread ANGLE_VertexOut & ANGLE_vertexOut, thread ANGLE_VertexIn & ANGLE_vertexIn, constant ANGLE_Uniforms & ANGLE_userUniforms)
{
  ANGLE_vertexOut.gl_Position = (ANGLE_userUniforms._uMVP * ANGLE_vertexIn._ua_position);
  metal::float3x3 ANGLE_n = ANGLE_userUniforms._uNormal * 2.0f;
  ANGLE_vertexOut._uv_normal = ANGLE_vertexIn._ua_normal * ANGLE_n + ANGLE_n[1];
}

void ANGLE_1_modifiedToOriginal(thread ANGLE_VertexInMod & ANGLE_modified, thread ANGLE_VertexIn & ANGLE_original)
{
  ANGLE_original._ua_position = ANGLE_ALIASED_a_position;
  ANGLE_original._ua_normal = ANGLE_modified.ANGLE_ATTRIBUTE_1;
}

vertex __VERTEX_OUT(ANGLE_VertexOut) main0(ANGLE_VertexInMod ANGLE_vertexInMod [[stage_in]], constant ANGLE_Uniforms & ANGLE_userUniforms [[buffer(19)]], uint32_t ANGLE_baseInstance [[base_instance]])
{
  ANGLE_VertexOut ANGLE_vertexOut;
  {
    ANGLE_VertexIn ANGLE_vertexIn;
    ANGLE_1_modifiedToOriginal(ANGLE_vertexInMod, ANGLE_vertexIn);
    ANGLE_0_main(ANGLE_vertexOut, ANGLE_vertexIn, ANGLE_userUniforms);
    metal::float4 ANGLE_flip = metal::unpack_snorm4x8_to_float(ANGLE_userUniforms.ANGLE_flipXY);
    ANGLE_vertexOut.gl_Position.y = (ANGLE_vertexOut.gl_Position.y * ANGLE_flip.w);
  }
  #if TRANSFORM_FEEDBACK_ENABLED
  return;
  #else
  return ANGLE_vertexOut;
  #endif
}
