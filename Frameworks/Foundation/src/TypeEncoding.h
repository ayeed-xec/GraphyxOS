/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The size and alignment of a type from its Objective-C encoding, as @encode writes it. Plain C
 * without Foundation, so that Tests/host/foundation_encoding can fuzz it.
 */

#ifndef TYPE_ENCODING_H
#define TYPE_ENCODING_H

#include <stddef.h>

struct type_layout {
    size_t size;
    size_t alignment;
};

/* Reads one type and gives the character after it, or NULL if the text is not an encoding, or
   does not tell the size. `error`, if any, is then what is wrong. */
const char *type_encoding_read(const char *encoding, struct type_layout *layout, const char **error)
    __attribute__((visibility("hidden")));

#endif /* TYPE_ENCODING_H */
