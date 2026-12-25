// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef KEYMGR_GLOBALS_H
#define KEYMGR_GLOBALS_H

#include <stddef.h>

__attribute__((visibility("hidden"))) void *keymgr_globals(size_t size, void (*init)(void *));

#endif
