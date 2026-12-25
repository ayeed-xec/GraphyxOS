/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * FreeBSD's libc supplies ldexp(double); on Darwin it is part of libsystem_m
 * (ldexpf/ldexpl come from msun's s_scalbnf.c/s_scalbnl.c).
 */

#include "../../Manifests/Libc/include/math.h"

double ldexp(double x, int n)
{
    return (scalbn(x, n));
}
