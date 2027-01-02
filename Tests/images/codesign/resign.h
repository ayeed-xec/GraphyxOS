/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef RESIGN_H
#define RESIGN_H

#include <stddef.h>
#include <stdint.h>

/*
 * Signs a thin 64-bit program again, ad hoc, with the identifier, flags and
 * page size it has and with these entitlements: xml is the document, der the
 * bytes after the blob header, NULL for none. Every hash of the result is right,
 * whatever the two say. Returns the new file, which the caller frees, or NULL.
 */
unsigned char *resign(const unsigned char *file, size_t size, const char *xml,
                      const unsigned char *der, size_t der_length, size_t *new_size);

/* The DER form of { key: value }, a boolean; returns its length, 0 if it does not fit. */
size_t der_boolean(unsigned char *out, size_t size, const char *key, int value);

#endif
