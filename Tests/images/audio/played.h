// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What the test's programs play, and the test's cards look for: the left channel counts frames, and
// the right one says which program it is. Both are exact in 32-bit floating point.

#ifndef PLAYED_H
#define PLAYED_H

#include <stdbool.h>
#include <stdint.h>

#define PLAYED_TURN 65536u // frames, then it begins again

static inline float played_left(uint64_t frame)
{
    return (float)(frame % PLAYED_TURN + 1) / (2 * PLAYED_TURN);
}

static inline float played_right(uint32_t program)
{
    return (float)program / 256;
}

// False when those two are of no program, or changed on the way.
static inline bool played_read(float left, float right, uint32_t *program, uint32_t *frame)
{
    const float number = left * (2 * PLAYED_TURN), who = right * 256;
    if (!(number >= 1 && number <= PLAYED_TURN && who >= 1 && who < 256)) {
        return false;
    }
    *frame = (uint32_t)number - 1;
    *program = (uint32_t)who;
    return (float)(*frame + 1) == number && (float)*program == who;
}

#endif
