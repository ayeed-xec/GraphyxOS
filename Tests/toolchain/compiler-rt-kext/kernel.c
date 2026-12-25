// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Kernel-style code that needs the compiler's support library: no processor
 * here divides 128 bits by 128 bits, so the compiler calls ___udivti3.
 */

unsigned __int128 dividend = ((unsigned __int128)1 << 100) + 12345;
unsigned __int128 divisor = 1000003;

unsigned __int128 quotient(void)
{
    return dividend / divisor;
}

unsigned long start(void)
{
    return (unsigned long)quotient();
}
