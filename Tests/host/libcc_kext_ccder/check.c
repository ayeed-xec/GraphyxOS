/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * der_vm.h builds `der_vm_context_t` out of the two DER types it takes from
 * <corecrypto/ccder.h>, and reads the union positionally through the
 * compatibility struct. This checks that the shipped header gives both types
 * the size and placement that layout needs, against the same struct built with
 * the fallback typedef der_vm.h uses when the header is absent.
 */

#include <CoreEntitlements/der_vm.h>

#include <stddef.h>
#include <stdio.h>

unsigned long ccder_fallback_size(void);

int main(void)
{
    int bad = 0;

    _Static_assert(sizeof(ccder_tag) == sizeof(unsigned long),
                   "ccder_tag must stay the width of the fallback typedef");
    _Static_assert(sizeof(ccder_read_blob) == 2 * sizeof(void *),
                   "ccder_read_blob must stay a start/end pointer pair");

    if (sizeof(der_vm_context_t) != ccder_fallback_size()) {
        printf("libcc_kext_ccder: der_vm_context_t is %zu bytes with the header, %lu without\n",
               sizeof(der_vm_context_t), ccder_fallback_size());
        bad = 1;
    }
    if (offsetof(der_vm_context_t, ccstate) != offsetof(der_vm_context_t, state)) {
        printf("libcc_kext_ccder: the two union arms are not at the same offset\n");
        bad = 1;
    }
    if (offsetof(der_vm_context_t, dictionary_tag) !=
        offsetof(der_vm_context_t, lookup) + sizeof(struct CEAccelerationContext)) {
        printf("libcc_kext_ccder: dictionary_tag does not follow the acceleration context\n");
        bad = 1;
    }
    if (offsetof(der_vm_context_t, ccstate) <
            offsetof(der_vm_context_t, dictionary_tag) + sizeof(ccder_tag) ||
        offsetof(der_vm_context_t, ccstate) % _Alignof(ccder_read_blob) != 0) {
        printf("libcc_kext_ccder: the DER cursor does not follow dictionary_tag\n");
        bad = 1;
    }
    if (!bad) {
        printf("libcc_kext_ccder: 5 passed, 0 failed (%zu bytes, blob at %zu)\n",
               sizeof(der_vm_context_t), offsetof(der_vm_context_t, ccstate));
    }
    return bad;
}
