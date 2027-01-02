// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What a window server leaves to the next one (ADR-590): the number of its epoch and the key its
// tickets are sealed with. Nothing else of it survives.

#ifndef EPOCH_H
#define EPOCH_H

#include <stdbool.h>
#include <stdint.h>

#define EPOCH_KEY_SIZE 32

struct epoch {
    uint32_t number; // 1 to `last`
    uint8_t key[EPOCH_KEY_SIZE];
};

// Takes the epoch after the one in `directory`, and returns true when it is on disk there, so that
// no later server takes it again. The key is a new one when there was no file, or none that only we
// can have written, and when the numbers start again at 1.
//
// false: it could not be saved. `out` is then good for this run alone: its key is a new one, so
// what an earlier server gave out is worth nothing, and what this one gives is worth nothing later.
bool epoch_next(const char *directory, uint32_t last, struct epoch *out);

#endif
