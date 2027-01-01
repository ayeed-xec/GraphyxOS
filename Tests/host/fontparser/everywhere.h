/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * One number for everything the parser says about the sample fonts, bit for bit. It is the
 * same on every architecture and compiler, and in the system as on the host; it changes only
 * when a sample or an answer does.
 */

#ifndef EVERYWHERE_H
#define EVERYWHERE_H

#include "exercise.h"
#include "fonts.h"

#define SAMPLES_ANSWER 0xA3755342DE64DACDU

/* The first `size` bytes of a file, in a block of exactly that size. */
static inline uint64_t exercise_copy(const struct buffer *file, size_t size)
{
    void *const exact = malloc(size != 0 ? size : 1);
    if (exact == NULL)
        abort();
    memcpy(exact, file->at, size);
    const uint64_t hash = exercise(exact, size, 2, 6);
    free(exact);
    return hash;
}

static inline uint64_t samples_answer(void)
{
    uint64_t all = 0;

    for (int which = 0; which < SAMPLES; which++) {
        struct buffer file = sample(which);
        all = all * 31 + exercise_copy(&file, file.size);
        free(file.at);
    }
    return all;
}

#endif
