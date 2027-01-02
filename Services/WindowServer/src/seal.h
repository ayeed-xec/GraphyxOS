// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef SEAL_H
#define SEAL_H

#include <stddef.h>
#include <stdint.h>

#include "epoch.h"

#define SEAL_SIZE 32

// HMAC-SHA-256 of `bytes` under the key of an epoch.
void seal(const uint8_t key[EPOCH_KEY_SIZE], const void *bytes, size_t length,
          uint8_t out[SEAL_SIZE]);

#endif
