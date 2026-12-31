/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the library calls of libSystem and a Linux host does not have. */

#include <corecrypto/cc.h>
#include <dispatch/dispatch.h>

int timingsafe_bcmp(const void *b1, const void *b2, size_t n);

/* The programs have one thread. */
void dispatch_once_f(dispatch_once_t *once, void *context, dispatch_function_t function)
{
    if (*once == 0) {
        *once = 1;
        function(context);
    }
}

int timingsafe_bcmp(const void *b1, const void *b2, size_t n)
{
    return cc_cmp_safe(n, b1, b2);
}
