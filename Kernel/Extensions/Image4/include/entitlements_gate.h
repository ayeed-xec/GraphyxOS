/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
//
// Which entitlements a program may carry whose signature no trust cache
// names (Docs/DECISIONS.md, ADR-800): the keys Apple documents for anyone to
// sign with. Any other key, a blob that is not well formed, or two forms of
// the entitlements that do not say the same, and the signature is refused.

#ifndef ENTITLEMENTS_GATE_H
#define ENTITLEMENTS_GATE_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ENTITLEMENTS_GATE_PASSED = 0,
    ENTITLEMENTS_GATE_KEY,       /* a key that is not free to sign with */
    ENTITLEMENTS_GATE_MALFORMED, /* not a dictionary of values a key may have */
    ENTITLEMENTS_GATE_DISAGREE,  /* the XML and the DER form differ */
} entitlements_gate_t;

/* Whether anyone may sign with this key; name has length bytes and no end mark. */
bool entitlements_key_free(const char *name, size_t length);

/*
 * xml and der are the whole blobs of the signature (CSMAGIC_EMBEDDED_ENTITLEMENTS
 * and CSMAGIC_EMBEDDED_DER_ENTITLEMENTS), each NULL when the signature has none.
 */
entitlements_gate_t entitlements_gate(const void *xml, size_t xml_length, const void *der,
                                      size_t der_length);

const char *entitlements_gate_message(entitlements_gate_t answer);

#ifdef __cplusplus
}
#endif

#endif /* ENTITLEMENTS_GATE_H */
