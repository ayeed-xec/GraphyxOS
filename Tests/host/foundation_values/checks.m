/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "../../images/userland/foundation.h"

int main(void)
{
    struct tally (*const parts[])(void) = {uuid_checks, decimal_checks, transform_checks};

    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
        printf("checks %d\n", parts[i]().checks);
    return 0;
}
