// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef BLEND_NEON_DIV255_H
#define BLEND_NEON_DIV255_H

#include <arm_neon.h>

// blend_div255, as a narrowing add of the high halves. The 1 is added last: gcc 14 makes a rounding
// add, of 128, out of (x + 1) + (x >> 8).
static inline uint8x8_t div255(uint16x8_t x)
{
    return vaddhn_u16(vsraq_n_u16(x, x, 8), vdupq_n_u16(1));
}

#endif
