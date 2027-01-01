// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_KEYS_H
#define LOADER_KEYS_H

#include "manifest.h"

// One slot for each key id; a slot without a key has a null public_key.
#define BOOT_KEY_SLOTS 2u
extern const struct manifest_key boot_keys[BOOT_KEY_SLOTS];

#endif
