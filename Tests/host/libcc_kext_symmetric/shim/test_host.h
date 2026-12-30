/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the published test programs take from macOS headers that a host has no
 * counterpart of. Compiled into them only, never into the library sources. */
#pragma once

#include <corecrypto/cc.h>
#include <stdarg.h>
#include <stdio.h>

#define __printflike(position, first) __attribute__((format(printf, position, first)))
#define fpurge(stream) ((void)(stream))

/* <string.h> has it on macOS. */
int timingsafe_bcmp(const void *b1, const void *b2, size_t n);
