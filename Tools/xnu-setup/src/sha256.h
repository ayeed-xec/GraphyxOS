// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/* SHA-256 (FIPS 180-4) of one buffer, for the tools that name their output
 * by its content. */

#ifndef XNU_SETUP_SHA256_H
#define XNU_SETUP_SHA256_H

#include <stddef.h>
#include <stdint.h>

#define SHA256_DIGEST_SIZE 32

void sha256(const uint8_t *data, size_t size, uint8_t digest[SHA256_DIGEST_SIZE]);

#endif
