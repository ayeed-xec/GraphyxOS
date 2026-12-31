// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// <math.h> gives the XSI constants and functions of POSIX.1 by default, and keeps
// their names free for a program that asks for strict ANSI C (-D_ANSI_SOURCE).

#include <math.h>

#ifdef _ANSI_SOURCE
#if defined(M_PI) || defined(M_E)
#error "<math.h> defines XSI constants for strict ANSI C"
#endif
static const double M_PI = 3, j0 = 0;
double strict(void);
double strict(void)
{
    return M_PI + j0 + sin(1.0);
}
#else
#define SAME(a, b) ((a) - (b) < 1e-15 && (b) - (a) < 1e-15)

_Static_assert(M_PI == 0x1.921fb54442d18p+1 && M_E == 0x1.5bf0a8b145769p+1, "the nearest doubles");
_Static_assert(M_PI_2 == M_PI / 2 && M_PI_4 == M_PI / 4, "fractions of pi");
_Static_assert(SAME(M_1_PI *M_PI, 1) && M_2_PI == 2 * M_1_PI, "reciprocals of pi");
_Static_assert(SAME(M_2_SQRTPI *M_2_SQRTPI *M_PI, 4), "2 / sqrt(pi)");
_Static_assert(SAME(M_SQRT2 *M_SQRT2, 2) && M_SQRT1_2 == M_SQRT2 / 2, "square roots");
_Static_assert(SAME(M_LOG2E *M_LN2, 1) && SAME(M_LOG10E * M_LN10, 1), "logarithms");
_Static_assert(M_LN2 == 0x1.62e42fefa39efp-1 && M_LN10 == 0x1.26bb1bbb55516p+1, "ln 2, ln 10");

double bessel(double x);
double bessel(double x)
{
    return j0(x) + j1(x) + jn(2, x) + y0(x) + y1(x) + yn(2, x) + scalb(x, 2.0);
}
#endif
