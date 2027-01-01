/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Any bytes as a response or a request, read by the core and by the reference (ADR-1050). */

#include "../cfnetwork_http1_diff/compare.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 2)
        return 0;
    if (!compare(data + 2, size - 2, data[0] % 4, data[1]))
        abort();
    return 0;
}
