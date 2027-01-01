// <fenv.h> as a Mac lays it out. RE2's native recompilation reads the control register out of its fenv_t.
#include "bench.h"
#if defined(__arm64__)
typedef struct { unsigned long long status, control; } fenv_t;
enum { kToNearest = 0, kUpward = 0x400000, kDivByZero = 2, kInexact = 16, kAll = 0x1f };
#else
typedef struct { unsigned short control, status; unsigned mxcsr; char reserved[8]; } fenv_t;
enum { kToNearest = 0, kUpward = 0x800, kDivByZero = 4, kInexact = 32, kAll = 0x3f };
#endif
extern const fenv_t _FE_DFL_ENV;
int fegetenv(fenv_t*);
int fesetenv(const fenv_t*);
int feholdexcept(fenv_t*);
int feupdateenv(const fenv_t*);
int fegetround(void);
int fesetround(int);
int feclearexcept(int);
int fetestexcept(int);
int backtrace(void**, int);

static volatile double g_one = 1, g_three = 3, g_zero = 0;

int main(void)
{
    fenv_t env[2];
    memset(env, 0xee, sizeof env);
    fesetenv(&_FE_DFL_ENV);
    check(fegetenv(&env[0]) == 0 && fegetround() == kToNearest, "the environment is read");
    unsigned char after[sizeof(fenv_t)];
    memset(after, 0xee, sizeof after);
    check(memcmp(&env[1], after, sizeof after) == 0, "nothing past it is written");
#if defined(__arm64__)
    check(env[0].control == 0 && (env[0].status & 0x9f) == 0, "a new program's control register is zero");
    fesetround(kUpward);
    fegetenv(&env[0]);
    check(env[0].control == kUpward, "the control register comes second");
    fesetenv(&_FE_DFL_ENV);
#endif

    feclearexcept(kAll);
    const volatile double third = g_one / g_three;
    fegetenv(&env[0]);
    check(third > 0.33 && fetestexcept(kInexact) != 0, "a rounded result leaves its flag");
#if defined(__arm64__)
    check(env[0].status & kInexact, "the status register comes first");
#endif

    fesetround(kUpward);
    check(feholdexcept(&env[1]) == 0 && fetestexcept(kAll) == 0, "feholdexcept forgets the flags");
    check(fegetround() == kUpward, "and leaves the rounding");
    fesetround(kToNearest);
    const volatile double endless = g_one / g_zero;
    check(endless > 1e300 && fetestexcept(kDivByZero) != 0, "a division by zero leaves its flag");
    check(feupdateenv(&env[1]) == 0 && fegetround() == kUpward, "feupdateenv brings the rounding back");
    check(fetestexcept(kInexact) != 0 && fetestexcept(kDivByZero) != 0, "with the flags of both");
    check(fesetenv(&_FE_DFL_ENV) == 0 && fegetround() == kToNearest && fetestexcept(kAll) == 0, "FE_DFL_ENV");

    void* frames[128];
    const int n = backtrace(frames, 128);
    check(n >= 1 && n < 128, "backtrace ends where the stack does");
    return finish();
}
