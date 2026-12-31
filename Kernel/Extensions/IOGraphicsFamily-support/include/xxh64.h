// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef XXH64_H
#define XXH64_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// XXH64 of the public xxHash specification (Yann Collet, version 0.1.1).
uint64_t xxh64(const void *data, size_t length, uint64_t seed);

#ifdef __cplusplus
}
#endif

#endif
