// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The threads of the cards. Each does nothing but engine_turn.

#ifndef THREADS_H
#define THREADS_H

#include <stdbool.h>
#include <stdint.h>

#include "engine.h"

// For struct control_calls.
bool threads_begin(void *context, uint32_t card, struct engine *engine);
void threads_wake(void *context, uint32_t card);

#endif
