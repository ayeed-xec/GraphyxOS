/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Any bytes a device can give as its report descriptor. */
#include "walk.h"

#include <stdlib.h>

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

void *parser_calloc(size_t count, size_t size)
{
    return calloc(count, size);
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size)
{
    (void)walk_descriptor(data, size);
    return 0;
}
