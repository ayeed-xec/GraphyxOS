/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
//
// Bounds-checked reader for the signed XML entitlements blob a Mach-O carries
// in CSSLOT_ENTITLEMENTS (CSMAGIC_EMBEDDED_ENTITLEMENTS). The blob is
// untrusted input: every length, count and nesting level is bounded here and
// anything unexpected is refused. The caller passes only a blob whose hash
// the signed code directory covers (xnu's csblob_get_entitlements checks
// special slot -5); this module does not verify that hash itself.
//
// The reader accepts the XML plist value kinds plutil writes (dict, array,
// string, integer, real, date, data, true, false) and the predefined and
// numeric XML character references. A value that is not a boolean or string
// is reported as ENTITLEMENT_KIND_OTHER; it does not make the blob invalid.

#ifndef ENTITLEMENTS_XML_H
#define ENTITLEMENTS_XML_H

#include <stddef.h>
#include <stdint.h>

#define ENTITLEMENTS_MAX_BLOB 16384u
#define ENTITLEMENTS_MAX_DEPTH 16u
#define ENTITLEMENTS_MAX_KEYS 256u
#define ENTITLEMENTS_MAX_NODES 1024u
#define ENTITLEMENTS_MAX_TEXT 1024u

#define ENTITLEMENTS_OK 0
#define ENTITLEMENTS_ABSENT 1
#define ENTITLEMENTS_INVALID (-1)

enum entitlement_kind {
    ENTITLEMENT_KIND_TRUE = 1,
    ENTITLEMENT_KIND_FALSE = 2,
    ENTITLEMENT_KIND_STRING = 3,
    ENTITLEMENT_KIND_OTHER = 4
};

struct entitlement_value {
    enum entitlement_kind kind;
    size_t length;
    char text[ENTITLEMENTS_MAX_TEXT + 1]; /* decoded string value, NUL-terminated */
};

#ifdef __cplusplus
extern "C" {
#endif

/* ENTITLEMENTS_OK when the blob is a well-formed entitlements dictionary,
 * ENTITLEMENTS_INVALID otherwise. */
int entitlements_blob_parse(const void *blob, size_t blob_length);

/* ENTITLEMENTS_OK and *out filled when name is a top-level key,
 * ENTITLEMENTS_ABSENT when the blob is valid and has no such key,
 * ENTITLEMENTS_INVALID on any malformed input. */
int entitlements_lookup(const void *blob, size_t blob_length, const char *name,
                        struct entitlement_value *out);

/* ENTITLEMENTS_OK when name is a top-level string equal to value,
 * ENTITLEMENTS_ABSENT when the blob is valid and it is not,
 * ENTITLEMENTS_INVALID on any malformed input. */
int entitlements_string_equals(const void *blob, size_t blob_length, const char *name,
                               const char *value);

/* What a walk over the blob meets, in the order of the document. */
enum entitlement_event {
    ENTITLEMENT_EVENT_KEY = 1,     /* a top-level key; its value follows */
    ENTITLEMENT_EVENT_TRUE,        /* the value, or an element of an array */
    ENTITLEMENT_EVENT_FALSE,       /* */
    ENTITLEMENT_EVENT_STRING,      /* text: the decoded string */
    ENTITLEMENT_EVENT_INTEGER,     /* text: the digits as written */
    ENTITLEMENT_EVENT_ARRAY_BEGIN, /* its elements follow */
    ENTITLEMENT_EVENT_ARRAY_END,   /* */
    ENTITLEMENT_EVENT_OTHER,       /* a dictionary, real, date or data; not entered */
};

/* text is valid during the call only. Anything but ENTITLEMENTS_OK ends the walk. */
typedef int (*entitlements_visit_t)(void *context, enum entitlement_event event, const char *text,
                                    size_t length);

/* ENTITLEMENTS_OK when the blob is well formed and every visit returned that. */
int entitlements_walk(const void *blob, size_t blob_length, entitlements_visit_t visit,
                      void *context);

#ifdef __cplusplus
}
#endif

#endif
