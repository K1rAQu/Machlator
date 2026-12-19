// Synthetic test source in the shape of ANGLE's Metal back end output (libGLESv2.dylib, the GL of SDL / cocos2d-x
// games): texture environments of pointers, variadic texture macros, `auto` helper templates overloaded on the
// coordinate type, always_inline attributes, thread references, function constants, get_num_samples().
#include <metal_stdlib>
#define ANGLE_ALWAYS_INLINE __attribute__((always_inline))
using namespace metal;

constant bool ANGLEUseSampleCoverageMask [[function_constant(0)]];
constant bool ANGLEMultisampled = ANGLEUseSampleCoverageMask;

template <typename T>
struct ANGLE_TextureEnv
{
    thread T *texture;
    thread metal::sampler *sampler;
};

#define ANGLE_texture2D(env, ...) ANGLE_texture2D_impl(*env.texture, *env.sampler, __VA_ARGS__)
#define ANGLE_textureCube(env, ...) ANGLE_textureCube_impl(*env.texture, *env.sampler, __VA_ARGS__)

template <typename Texture>
ANGLE_ALWAYS_INLINE auto ANGLE_texture2D_impl(thread Texture &texture, thread metal::sampler const &sampler,
                                              metal::float2 const coord)
{
    return texture.sample(sampler, coord);
}

template <typename Texture>
ANGLE_ALWAYS_INLINE auto ANGLE_texture2D_impl(thread Texture &texture, thread metal::sampler const &sampler,
                                              metal::float3 const coord)
{
    return texture.sample(sampler, coord.xy / coord.z);
}

template <typename Texture>
ANGLE_ALWAYS_INLINE auto ANGLE_texture2D_impl(thread Texture &texture, thread metal::sampler const &sampler,
                                              metal::float2 const coord, float bias)
{
    return texture.sample(sampler, coord, metal::bias(bias));
}

template <typename Texture>
ANGLE_ALWAYS_INLINE auto ANGLE_textureCube_impl(thread Texture &texture, thread metal::sampler const &sampler,
                                                metal::float3 const coord)
{
    return texture.sample(sampler, coord);
}

template <typename T>
ANGLE_ALWAYS_INLINE thread T * ANGLE_addressof(thread T &ref)
{
    return &ref;
}

struct ANGLE_TextureEnvs
{
  ANGLE_TextureEnv<metal::texture2d<float>> _uTex;
  ANGLE_TextureEnv<metal::texturecube<float>> _uSky;
};

struct ANGLE_FragmentOut
{
  metal::float4 gl_FragColor [[color(0)]];
  uint32_t ANGLE_mask [[sample_mask, function_constant(ANGLEMultisampled)]];
};

struct ANGLE_FragmentIn
{
  metal::float4 _uv_color;
  metal::float3 _uv_coord;
};

metal::float2 ANGLE_s1(float a, float b)
{
  metal::float2 ANGLE_1 = metal::float2(a, b);
  return ANGLE_1;;
}

void ANGLE_0_main(thread ANGLE_FragmentOut & ANGLE_fragmentOut, thread ANGLE_FragmentIn & ANGLE_fragmentIn, thread ANGLE_TextureEnvs & ANGLE_textureEnvs)
{
  metal::float4 ANGLE_2 = ANGLE_texture2D(ANGLE_textureEnvs._uTex, ANGLE_s1(ANGLE_fragmentIn._uv_coord.x, 0.5f));
  metal::float4 ANGLE_3 = ANGLE_texture2D(ANGLE_textureEnvs._uTex, ANGLE_fragmentIn._uv_coord);
  metal::float4 ANGLE_4 = ANGLE_texture2D(ANGLE_textureEnvs._uTex, ANGLE_fragmentIn._uv_coord.xy, -1.0f);
  metal::float4 ANGLE_5 = ANGLE_textureCube(ANGLE_textureEnvs._uSky, ANGLE_fragmentIn._uv_coord);
  ANGLE_fragmentOut.gl_FragColor = ANGLE_fragmentIn._uv_color * (ANGLE_2 + ANGLE_3 + ANGLE_4 + ANGLE_5);
}

fragment ANGLE_FragmentOut main0(ANGLE_FragmentIn ANGLE_fragmentIn [[stage_in]], metal::texture2d<float> ANGLE_t0 [[texture(0)]], metal::sampler ANGLE_s0 [[sampler(0)]], metal::texturecube<float> ANGLE_t1 [[texture(1)]], metal::sampler ANGLE_s1x [[sampler(1)]], metal::float4 gl_FragCoord [[position]])
{
  ANGLE_FragmentOut ANGLE_fragmentOut;
  {
    ANGLE_TextureEnvs ANGLE_textureEnvs;
    ANGLE_textureEnvs._uTex.texture = ANGLE_addressof(ANGLE_t0);
    ANGLE_textureEnvs._uTex.sampler = ANGLE_addressof(ANGLE_s0);
    ANGLE_textureEnvs._uSky.texture = ANGLE_addressof(ANGLE_t1);
    ANGLE_textureEnvs._uSky.sampler = ANGLE_addressof(ANGLE_s1x);
    ANGLE_0_main(ANGLE_fragmentOut, ANGLE_fragmentIn, ANGLE_textureEnvs);
    if (ANGLEMultisampled)
    {
      int x = gl_FragCoord.x;
      x <<= 1;
      uint32_t n = metal::get_num_samples();
      switch (n)
      {
        case 2:
          x >>= 1;
          break;
        default:
          x &= 3;
          break;
      }
      ANGLE_fragmentOut.ANGLE_mask = uint32_t(x);
    } else {}
  }
  return ANGLE_fragmentOut;;
}
