// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Which table of kernels this machine runs.

#include "kernels.h"

#if defined(__x86_64__)

#include <cpuid.h>
#include <stdatomic.h>

// Asked of the processor itself: __builtin_cpu_supports needs a part of the compiler's runtime
// library that not every target has.
bool blend_has_avx2(void)
{
    unsigned a, b, c, d, low, high;

    // The system must save the upper halves of the registers (OSXSAVE, then XCR0 bits 1 and 2).
    if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & bit_OSXSAVE) || !(c & bit_AVX))
        return false;
    __asm__("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
    (void)high;
    if ((low & 6) != 6)
        return false;
    return __get_cpuid_count(7, 0, &a, &b, &c, &d) && (b & bit_AVX2);
}

const struct blend_kernels *blend_kernels_best(void)
{
    // Threads that come here together all find the same answer, and the tables are constant, so
    // no order between them is needed.
    static _Atomic(const struct blend_kernels *) chosen;
    const struct blend_kernels *kernels = atomic_load_explicit(&chosen, memory_order_relaxed);

    if (!kernels) {
        kernels = blend_has_avx2() ? &blend_kernels_avx2 : &blend_kernels_sse2;
        atomic_store_explicit(&chosen, kernels, memory_order_relaxed);
    }
    return kernels;
}

#elif defined(__aarch64__)

const struct blend_kernels *blend_kernels_best(void)
{
    return &blend_kernels_neon;
}

#else

const struct blend_kernels *blend_kernels_best(void)
{
    return NULL;
}

#endif
