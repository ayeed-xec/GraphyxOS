// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_KEYS_H
#define LOADER_KEYS_H

#include "manifest.h"

// One slot for each key id; a slot without a key has a null public_key.
#define BOOT_KEY_SLOTS 2u
extern const struct manifest_key boot_keys[BOOT_KEY_SLOTS];

// 1 when the key with this id is a test key. No production key exists yet, so
// a key in the production slot is a test key until a build says otherwise
// with BOOT_PRODUCTION_KEY_IS_REAL; the per-build key is always one.
int boot_key_is_test(uint32_t key_id);

#endif
