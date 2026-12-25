// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// The host row of the S01 flag table must compile against the host's own
// headers and C library: <stdio.h> resolves only without -nostdinc, and the
// Darwin rows' -ffreestanding would make __STDC_HOSTED__ 0.
#include <stdio.h>

#if !__STDC_HOSTED__
#error "built freestanding: the host target got another target's flags"
#endif

int main(void)
{
    puts("host-build: built and run on the build host");
    return 0;
}
