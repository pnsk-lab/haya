#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <fenv.h>
#include <float.h>
#include <math.h>

#define CHECK(test) do { if (!(test)) return __LINE__; } while (0)

int main(void) {
    fenv_t initial, held;
    CHECK(fegetenv(&initial) == 0 && fesetenv(FE_DFL_ENV) == 0);
    CHECK(fegetround() == FE_TONEAREST && !fetestexcept(FE_ALL_EXCEPT));
    CHECK(!fegetexcept() && fesetround(1) != 0 && fegetround() == FE_TONEAREST);

    /* The single, double and extended operations must all see the same
       direction. Inputs are volatile to require actual runtime arithmetic. */
    int directions[] = { FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO };
    for (int i = 0; i < 4; i++) {
        int mode = directions[i], up = mode == FE_UPWARD, down = mode == FE_DOWNWARD;
        CHECK(fesetround(mode) == 0 && fegetround() == mode);
        volatile float f = 1.0f, fh = FLT_EPSILON / 2;
        volatile double d = 1.0, dh = DBL_EPSILON / 2;
        volatile long double l = 1.0L, lh = LDBL_EPSILON / 2;
        CHECK((f + fh > 1) == up && (-f - fh < -1) == down);
        CHECK((d + dh > 1) == up && (-d - dh < -1) == down);
        CHECK((l + lh > 1) == up && (-l - lh < -1) == down);
        CHECK(fetestexcept(FE_INEXACT));
        CHECK(feclearexcept(FE_ALL_EXCEPT) == 0);
        volatile double half = 2.5, q = -0.25;
        CHECK(nearbyint(half) == (up ? 3 : 2));
        CHECK(nearbyintf(-half) == (down ? -3 : -2));
        CHECK(nearbyintl(q) == (down ? -1 : 0) && signbit(nearbyintl(q)));
        CHECK(!fetestexcept(FE_INEXACT));
        CHECK(rint(half) == (up ? 3 : 2) && lrintl(-half) == (down ? -3 : -2));
        CHECK(fetestexcept(FE_INEXACT));
        CHECK(nearbyint(half) == (up ? 3 : 2) && fetestexcept(FE_INEXACT));
    }

    /* A flag set by SSE and a different one set on x87 coexist. */
    CHECK(fesetenv(FE_DFL_ENV) == 0);
    volatile double zero = 0.0;
    volatile long double ext = 0.0L;
    volatile double invalid = zero / zero;
    volatile long double pole = 1.0L / ext;
    CHECK(isnan(invalid) && isinf(pole));
    int both = FE_INVALID | FE_DIVBYZERO;
    CHECK(fetestexcept(FE_ALL_EXCEPT) == both);
    fexcept_t flags;
    CHECK(fegetexceptflag(&flags, both) == 0);
    CHECK(feclearexcept(FE_INVALID) == 0 && fetestexcept(both) == FE_DIVBYZERO);
    CHECK(feclearexcept(FE_DIVBYZERO) == 0 && !fetestexcept(both));
    CHECK(fesetexceptflag(&flags, FE_INVALID) == 0 && fetestexcept(both) == FE_INVALID);

    CHECK(fesetround(FE_DOWNWARD) == 0 && feholdexcept(&held) == 0);
    CHECK(!fetestexcept(FE_ALL_EXCEPT) && fegetround() == FE_DOWNWARD);
    CHECK(fesetround(FE_UPWARD) == 0 && feraiseexcept(FE_DIVBYZERO) == 0);
    CHECK(feupdateenv(&held) == 0 && fegetround() == FE_DOWNWARD);
    CHECK(fetestexcept(FE_ALL_EXCEPT) == both);
    CHECK(fesetenv(&held) == 0 && fetestexcept(FE_ALL_EXCEPT) == FE_INVALID);
    CHECK(feraiseexcept(FE_ALL_EXCEPT) == 0);
    CHECK(fetestexcept(FE_ALL_EXCEPT) == FE_ALL_EXCEPT);
    CHECK(feclearexcept(FE_ALL_EXCEPT) == 0 && !fetestexcept(FE_ALL_EXCEPT));

    CHECK(feenableexcept(both) == 0 && fegetexcept() == both);
    CHECK(fedisableexcept(FE_INVALID) == both && fegetexcept() == FE_DIVBYZERO);
    CHECK(feholdexcept(&held) == 0 && !fegetexcept());
    CHECK(fesetenv(&held) == 0 && fegetexcept() == FE_DIVBYZERO);
    CHECK(fedisableexcept(FE_ALL_EXCEPT) == FE_DIVBYZERO && !fegetexcept());
    CHECK(fesetenv(&initial) == 0);
    return 0;
}
