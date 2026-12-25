/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The same context built the way der_vm.h builds it when corecrypto/ccder.h is
 * absent: the fallback tag typedef and a local start/end pair. Compiled without
 * the corecrypto include root, so __has_include takes the fallback branch and
 * only the layout, never the shipped header, is under test here.
 */

typedef struct {
    const unsigned char *der;
    const unsigned char *der_end;
} ccder_read_blob;

#include <CoreEntitlements/der_vm.h>

#include <stddef.h>

unsigned long ccder_fallback_size(void);
unsigned long ccder_fallback_size(void)
{
    return sizeof(der_vm_context_t);
}
