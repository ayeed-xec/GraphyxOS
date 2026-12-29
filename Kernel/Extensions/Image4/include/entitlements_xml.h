/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
//
// Bounds-checked reader for the signed XML entitlements blob a Mach-O carries
// in CSSLOT_ENTITLEMENTS (CSMAGIC_EMBEDDED_ENTITLEMENTS). The blob is
// untrusted input: every length, count and nesting level is bounded here and
// anything unexpected is refused. The caller passes only a blob whose hash
// the signed code directory covers (xnu's csblob_get_entitlements checks
// special slot -5); this module does not verify that hash itself.

#ifndef GRAP_ENTITLEMENTS_XML_H
#define GRAP_ENTITLEMENTS_XML_H

#include <stddef.h>
#include <stdint.h>

#define GRAP_ENTITLEMENT_MAX_BLOB 16384u
#define GRAP_ENTITLEMENT_MAX_DEPTH 16u
#define GRAP_ENTITLEMENT_MAX_KEYS 256u
#define GRAP_ENTITLEMENT_MAX_NODES 1024u
#define GRAP_ENTITLEMENT_MAX_TEXT 1024u

#define GRAP_ENTITLEMENTS_OK 0
#define GRAP_ENTITLEMENTS_ABSENT 1
#define GRAP_ENTITLEMENTS_INVALID (-1)

enum grap_entitlement_kind {
    GRAP_ENTITLEMENT_TRUE = 1,
    GRAP_ENTITLEMENT_FALSE = 2,
    GRAP_ENTITLEMENT_STRING = 3,
    GRAP_ENTITLEMENT_OTHER = 4
};

struct grap_entitlement_value {
    enum grap_entitlement_kind kind;
    const char *string;
    size_t length;
};

/* GRAP_ENTITLEMENTS_OK when the blob is a well-formed entitlements dictionary,
 * GRAP_ENTITLEMENTS_INVALID otherwise. */
int grap_entitlements_blob_parse(const void *blob, size_t blob_length);

/* GRAP_ENTITLEMENTS_OK and *out filled when name is a top-level key,
 * GRAP_ENTITLEMENTS_ABSENT when the blob is valid and has no such key,
 * GRAP_ENTITLEMENTS_INVALID on any malformed input. */
int grap_entitlements_lookup(const void *blob, size_t blob_length, const char *name,
                             struct grap_entitlement_value *out);

#endif
