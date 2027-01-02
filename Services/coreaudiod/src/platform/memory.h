// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Memory that the service shares with programs: the rings, which both write, and the pages with the
// clocks, which programs only read.

#ifndef MEMORY_H
#define MEMORY_H

#include <mach/mach.h>
#include <stdbool.h>
#include <stddef.h>

// New memory of zeros, one object and always there: no program can take it away or make it smaller.
// NULL when there is none. `programs_write`: whether the right allows that.
void *memory_make(size_t size, bool programs_write);
void memory_end(void *memory);
// The right to what memory_make gave; stays its own.
mach_port_t memory_right(const void *memory);

#endif
