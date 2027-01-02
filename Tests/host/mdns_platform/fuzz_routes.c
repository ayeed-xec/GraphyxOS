/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Any bytes as what the routing socket said. */

#include <stdlib.h>
#include <string.h>

#include "platform.h"

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    uint8_t *copy = malloc(size > 0 ? size : 1); /* of just its size */

    if (copy == NULL)
        abort();
    if (size > 0)
        memcpy(copy, bytes, size);
    routes_changed(copy, size);
    free(copy);
    return 0;
}
