/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "saved.h"

#include <string.h>

static const char mark[] = "fsevids1";

void saved_make(unsigned char bytes[SAVED_BYTES], uint64_t end)
{
    uint64_t sum;

    memcpy(bytes, mark, 8);
    memcpy(bytes + 8, &end, 8);
    sum = ~end;
    memcpy(bytes + 16, &sum, 8);
}

uint64_t saved_parse(const unsigned char *bytes, size_t length)
{
    uint64_t end, sum;

    if (length != SAVED_BYTES || memcmp(bytes, mark, 8) != 0) {
        return 0;
    }
    memcpy(&end, bytes + 8, 8);
    memcpy(&sum, bytes + 16, 8);
    return sum == ~end ? end : 0;
}
