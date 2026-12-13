/* Optional: square roots the console can afford. Added to a target with
 * wiiukit_fast_sqrt(target) in CMake.
 *
 * The Espresso CPU has no square-root instruction and the C library's sqrt()
 * works the answer out bit by bit in integers. It does have frsqrte, an
 * estimate of 1/sqrt(x); refined by Newton's method it gives the root in a
 * fraction of the time. Measured on a real Wii U, ns a call: library sqrt 439,
 * this one 70 (hypot 76, sqrtf 73). Cemu overstates the library's cost about
 * seven times, so measure on hardware.
 *
 * The result is within one unit in the last place of the exact root (worst
 * relative error seen 2.22e-16), not always correctly rounded. That is why it
 * is opt-in: a game that must step its simulation bit for bit like a desktop
 * peer (lockstep netcode, replays recorded elsewhere) should not use it.
 * hypot() does not guard the squares against overflow (lengths over 1e154).
 *
 * Defining sqrt, sqrtf, hypot and hypotf in the program replaces the
 * library's for the whole program: the linker takes the program's own first. */
#include <math.h>

static inline double root_of(double x) /* x > 0, finite, normal */
{
    double r;
    __asm__("frsqrte %0,%1" : "=f"(r) : "f"(x));
    const double h = 0.5 * x;
    /* the estimate is good to 5 bits at worst; each round doubles them */
    r = r * (1.5 - h * r * r);
    r = r * (1.5 - h * r * r);
    r = r * (1.5 - h * r * r);
    r = r * (1.5 - h * r * r);
    double s = x * r;
    return s + 0.5 * r * (x - s * s); /* one step on the root itself, for the last bit */
}

double sqrt(double x)
{
    if (!(x > 0)) return x == 0 ? x : NAN;                  /* 0 and -0 stay; negatives and NaN give NaN */
    if (x > 1.7e308) return x;                              /* infinity */
    if (x < 1e-290) return root_of(x * 0x1p200) * 0x1p-100; /* tiny and subnormal: scaled into range */
    return root_of(x);
}

float sqrtf(float x)
{
    if (!(x > 0)) return x == 0 ? x : NAN;
    if (x > 3.4e38f) return x;
    double d = x;
    if (d < 1e-37) return (float)(root_of(d * 0x1p100) * 0x1p-50);
    return (float)root_of(d);
}

double hypot(double x, double y) { return sqrt(x * x + y * y); }
float hypotf(float x, float y) { return sqrtf(x * x + y * y); }
