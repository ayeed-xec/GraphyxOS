/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The dictionaries that go to launchd and come back, free of XPC: xpc_values.c
 * translates. What a reply has under a key, and of which type, is never taken
 * for granted: each getter says whether it is there and what it should be.
 */

#ifndef LAUNCHCTL_VALUE_H
#define LAUNCHCTL_VALUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Deeper values are not translated and not printed. */
#define VALUE_DEPTH_MAX 32

enum value_type {
    VALUE_BOOL,
    VALUE_INT64,
    VALUE_UINT64,
    VALUE_STRING, /* length bytes and a NUL, with none among them */
    VALUE_DATA,
    VALUE_ARRAY,
    VALUE_DICTIONARY,
    VALUE_OTHER, /* of a type the protocol does not use */
};

struct value {
    enum value_type type;
    bool failed;        /* a container that lost a value for want of memory */
    char *key;          /* in a dictionary */
    struct value *next; /* in its container */
    union {
        bool boolean;
        int64_t int64;
        uint64_t uint64;
        struct {
            char *bytes;
            size_t length;
        } data; /* strings too */
        struct {
            struct value *first;
            struct value *last;
        } list; /* arrays and dictionaries */
    } u;
};

/* These return NULL when there is no memory. */
struct value *value_new(enum value_type type);
struct value *value_bytes(enum value_type type, const void *bytes, size_t length);
/* Works without recursion, and takes NULL. */
void value_free(struct value *value);

/*
 * Takes the value, which may be NULL. When something fails the container says so in
 * failed, and nobody has to check each step. key is NULL in an array.
 */
void value_add(struct value *container, const char *key, struct value *value);
void value_add_bool(struct value *container, const char *key, bool boolean);
void value_add_int64(struct value *container, const char *key, int64_t number);
void value_add_uint64(struct value *container, const char *key, uint64_t number);
void value_add_string(struct value *container, const char *key, const char *string);

/* These take any value, also NULL, as the dictionary, and look for the type they name. */
const struct value *value_get(const struct value *dictionary, const char *key);
const struct value *value_get_typed(const struct value *dictionary, const char *key,
                                    enum value_type type);
const char *value_get_string(const struct value *dictionary, const char *key);
bool value_get_bool(const struct value *dictionary, const char *key, bool *boolean);
/* Either type of integer, when the number fits. */
bool value_get_int64(const struct value *dictionary, const char *key, int64_t *number);
bool value_get_uint64(const struct value *dictionary, const char *key, uint64_t *number);

#endif
