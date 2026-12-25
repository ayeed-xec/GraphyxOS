/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The two DER types CoreEntitlements' der_vm.h names when it builds against
 * corecrypto. It calls no ccder functions today, so only the types are here;
 * `ccder_tag` and `ccder_read_blob` keep the layout Apple's header gives them
 * (a bare unsigned long, and a start/end pointer pair), because der_vm.h
 * embeds both in `der_vm_context_t` and its fields are read positionally by
 * the fallback branch when this header is absent.
 */

#ifndef _CORECRYPTO_CCDER_H_
#define _CORECRYPTO_CCDER_H_

#include <corecrypto/cc.h>

typedef unsigned long ccder_tag;

typedef struct ccder_read_blob {
    const unsigned char *der;
    const unsigned char *der_end;
} ccder_read_blob;

#endif /* _CORECRYPTO_CCDER_H_ */
