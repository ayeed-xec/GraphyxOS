// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Property lists: the object model shared by the XML reader and writer and
 * the binary (bplist00) reader and writer of plutil.
 */

#ifndef XNU_SETUP_PLIST_H
#define XNU_SETUP_PLIST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum plist_kind {
    PLIST_DICT,
    PLIST_ARRAY,
    PLIST_STRING, /* UTF-8, no NUL inside */
    PLIST_INTEGER,
    PLIST_REAL,
    PLIST_BOOL,
    PLIST_DATE, /* seconds since 2001-01-01T00:00:00Z */
    PLIST_DATA,
};

struct plist {
    enum plist_kind kind;
    int64_t integer; /* PLIST_INTEGER, PLIST_BOOL (0 or 1) */
    double real;     /* PLIST_REAL, PLIST_DATE */
    uint8_t *bytes;  /* PLIST_STRING (also NUL-terminated), PLIST_DATA */
    size_t size;
    /* PLIST_ARRAY: the elements. PLIST_DICT: key, value, key, value ... in
     * the order of the document; every key is a PLIST_STRING. */
    struct plist **items;
    size_t count;
    size_t capacity;
    uint64_t ref; /* object number, set by the binary writer */
};

struct buffer {
    uint8_t *data;
    size_t size;
    size_t capacity;
};

/* Every function below reports a malformed input or an exhausted resource by
 * calling plist_fail, which does not return: plutil prints the message for
 * the file at hand and goes on to the next one. */
__attribute__((noreturn, format(printf, 1, 2))) void plist_fail(const char *format, ...);

void *plist_alloc(size_t size);
void *plist_realloc(void *old, size_t size);
struct plist *plist_new(enum plist_kind kind);
void plist_append(struct plist *container, struct plist *item);
/* The value of a key in a dictionary, or NULL. */
struct plist *plist_lookup(const struct plist *dict, const char *key, size_t key_size);
/* Fails unless the bytes are well-formed UTF-8 without NUL. */
void plist_check_utf8(const uint8_t *bytes, size_t size, const char *what);

void buffer_put(struct buffer *buffer, const void *data, size_t size);
void buffer_put_byte(struct buffer *buffer, uint8_t byte);
void buffer_put_text(struct buffer *buffer, const char *text);

bool plist_is_binary(const uint8_t *data, size_t size);
struct plist *plist_read_xml(const uint8_t *data, size_t size);
struct plist *plist_read_binary(const uint8_t *data, size_t size);
void plist_write_xml(const struct plist *root, struct buffer *out);
void plist_write_binary(struct plist *root, struct buffer *out);

/* The text forms the XML writer and "plutil -extract ... raw" share. */
void plist_format_real(double value, struct buffer *out);
void plist_format_date(double value, struct buffer *out);
void plist_format_base64(const uint8_t *bytes, size_t size, struct buffer *out);

#endif
