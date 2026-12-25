// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <os/alloc_once_private.h>

#include "globals.h"

void *keymgr_globals(size_t size, void (*init)(void *))
{
    return os_alloc_once(OS_ALLOC_ONCE_KEY_LIBKEYMGR, size, init);
}
