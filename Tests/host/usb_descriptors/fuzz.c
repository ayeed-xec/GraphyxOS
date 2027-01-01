/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "walk.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    uint8_t whole[UINT16_MAX] = {9, 2, 0xff, 0xff, 1, 1, 0, 0xa0, 50};

    walk_configuration(data, size);
    walk_string(data, size > 255 ? 255 : size);
    /* The same with a header in front, so that the fuzzer need not find one first. */
    if (size > sizeof(whole) - 9)
        size = sizeof(whole) - 9;
    for (size_t i = 0; i < size; i++)
        whole[9 + i] = data[i];
    walk_configuration(whole, 9 + size);
    return 0;
}
