// Synthetic: the shapes ANGLE's program prelude uses for GLSL built-ins that take scalars (type traits,
// `ANGLE_foo_impl<T>::exec`), `metal::`-qualified parameter types, and `ANGLE_tensor` (metal::array)
// members. The inputs are constants so run_angle_test.py can check the folded results.
#include <metal_stdlib>
#define ANGLE_ALWAYS_INLINE __attribute__((always_inline))
#define ANGLE_tensor metal::array

template <bool B, typename T = void>
struct ANGLE_enable_if {};
template <typename T>
struct ANGLE_enable_if<true, T>
{
    using type = T;
};
template <bool B>
using ANGLE_enable_if_t = typename ANGLE_enable_if<B>::type;

template <typename T>
struct ANGLE_is_scalar {};
#define ANGLE_DEFINE_SCALAR(scalar) \
    template <> struct ANGLE_is_scalar<scalar> { enum { value = true }; }
ANGLE_DEFINE_SCALAR(int);
ANGLE_DEFINE_SCALAR(float);

template <typename T>
struct ANGLE_scalar_of
{
    using type = T;
};
template <typename T>
using ANGLE_scalar_of_t = typename ANGLE_scalar_of<T>::type;
#define ANGLE_DEFINE_VECTOR(scalar) \
    template <> struct ANGLE_scalar_of<metal::scalar ## 2> { using type = scalar; }; \
    template <> struct ANGLE_scalar_of<metal::scalar ## 4> { using type = scalar; }
ANGLE_DEFINE_VECTOR(float);

template <typename T, typename Enable = void>
struct ANGLE_sign_impl
{
    static ANGLE_ALWAYS_INLINE T exec(T x)
    {
        return metal::sign(x);
    }
};
template <>
struct ANGLE_sign_impl<int>
{
    static ANGLE_ALWAYS_INLINE int exec(int x)
    {
        return (0 < x) - (x < 0);
    }
};
template <int N>
struct ANGLE_sign_impl<metal::vec<int, N>>
{
    static ANGLE_ALWAYS_INLINE metal::vec<int, N> exec(metal::vec<int, N> x)
    {
        metal::vec<int, N> s;
        for (int i = 0; i < N; ++i)
        {
            s[i] = ANGLE_sign_impl<int>::exec(x[i]);
        }
        return s;
    }
};
template <typename T>
ANGLE_ALWAYS_INLINE T ANGLE_sign(T x)
{
    return ANGLE_sign_impl<T>::exec(x);
};

template <typename T, typename Enable = void>
struct ANGLE_length_impl
{
    static ANGLE_ALWAYS_INLINE ANGLE_scalar_of_t<T> exec(T x)
    {
        return metal::length(x);
    }
};
template <typename T>
struct ANGLE_length_impl<T, ANGLE_enable_if_t<ANGLE_is_scalar<T>::value>>
{
    static ANGLE_ALWAYS_INLINE T exec(T x)
    {
        return metal::abs(x);
    }
};
template <typename T>
ANGLE_ALWAYS_INLINE ANGLE_scalar_of_t<T> ANGLE_length(T x)
{
    return ANGLE_length_impl<T>::exec(x);
};

template <typename T, typename Enable = void>
struct ANGLE_dot_impl
{
    static ANGLE_ALWAYS_INLINE ANGLE_scalar_of_t<T> exec(T x, T y)
    {
        return metal::dot(x, y);
    }
};
template <typename T>
struct ANGLE_dot_impl<T, ANGLE_enable_if_t<ANGLE_is_scalar<T>::value>>
{
    static ANGLE_ALWAYS_INLINE T exec(T x, T y)
    {
        return x * y;
    }
};
template <typename T>
ANGLE_ALWAYS_INLINE ANGLE_scalar_of_t<T> ANGLE_dot(T x, T y)
{
    return ANGLE_dot_impl<T>::exec(x, y);
};

ANGLE_ALWAYS_INLINE int ANGLE_int_clamp(int value, int minValue, int maxValue)
{
    return ((value < minValue) ?  minValue : ((value > maxValue) ? maxValue : value));
};

metal::float4 ANGLE_s1(metal::float2 ANGLE_s2, float ANGLE_s3, float ANGLE_s4)
{
  metal::float4 ANGLE_1 = metal::float4(ANGLE_s2.x, ANGLE_s2.y, ANGLE_s3, ANGLE_s4);
  return ANGLE_1;;
}

struct ANGLE_Lights
{
  ANGLE_tensor<float, 3> _uw;
  ANGLE_tensor<metal::float2, 2> _up;
};

struct VOut
{
  metal::float4 pos [[position]];
  metal::float4 a;
  metal::float4 b;
  metal::float4 c;
};

vertex VOut vmain(uint vid [[vertex_id]])
{
  VOut o;
  o.pos = ANGLE_s1(metal::float2(0.25, 0.75), 0.0, 1.0);
  // Folded by spirv-opt: length of a scalar is its absolute value, dot of scalars their product.
  o.a = metal::float4(ANGLE_length(-2.5), ANGLE_dot(3.0, 0.5), ANGLE_length(metal::float2(3.0, 4.0)),
                      ANGLE_dot(metal::float2(1.0, 2.0), metal::float2(3.0, 4.0)));
  // spirv-opt folds neither FSign nor (correctly) a signed conversion of a uint-typed constant: compiled only.
  o.b = metal::float4(ANGLE_sign(-3.0), float(ANGLE_sign(-5)), ANGLE_sign(metal::float2(-0.5, 9.0)));
  ANGLE_Lights l;
  l._uw[0] = 6.0;
  l._uw[1] = 7.0;
  l._uw[2] = 8.0;
  l._up[1] = metal::float2(9.5, 10.5);
  o.c = metal::float4(l._uw[ANGLE_int_clamp(5, 0, 2)], l._uw[ANGLE_int_clamp(-1, 0, 2)], l._up[ANGLE_int_clamp(1, 0, 1)]);
  return o;
}
