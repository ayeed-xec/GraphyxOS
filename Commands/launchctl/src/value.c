/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "value.h"

#include <stdlib.h>
#include <string.h>

struct value *value_new(enum value_type type)
{
    struct value *value = calloc(1, sizeof(*value));

    if (value != NULL) {
        value->type = type;
    }
    return value;
}

struct value *value_bytes(enum value_type type, const void *bytes, size_t length)
{
    struct value *value = length < SIZE_MAX ? value_new(type) : NULL;

    if (value == NULL) {
        return NULL;
    }
    value->u.data.bytes = malloc(length + 1);
    if (value->u.data.bytes == NULL) {
        free(value);
        return NULL;
    }
    if (length > 0) {
        memcpy(value->u.data.bytes, bytes, length);
    }
    value->u.data.bytes[length] = '\0';
    value->u.data.length = length;
    return value;
}

static bool is_container(const struct value *value)
{
    return value->type == VALUE_ARRAY || value->type == VALUE_DICTIONARY;
}

void value_free(struct value *value)
{
    while (value != NULL) {
        struct value *next = value->next;

        if (is_container(value) && value->u.list.first != NULL) {
            /* Its values go before what is left to free. */
            value->u.list.last->next = next;
            next = value->u.list.first;
        }
        else if (value->type == VALUE_STRING || value->type == VALUE_DATA) {
            free(value->u.data.bytes);
        }
        free(value->key);
        free(value);
        value = next;
    }
}

void value_add(struct value *container, const char *key, struct value *value)
{
    if (container == NULL || value == NULL) {
        if (container != NULL) {
            container->failed = true;
        }
        value_free(value);
        return;
    }
    if (key != NULL) {
        value->key = strdup(key);
        if (value->key == NULL) {
            container->failed = true;
            value_free(value);
            return;
        }
    }
    if (container->u.list.last != NULL) {
        container->u.list.last->next = value;
    }
    else {
        container->u.list.first = value;
    }
    container->u.list.last = value;
    container->failed |= value->failed;
}

void value_add_bool(struct value *container, const char *key, bool boolean)
{
    struct value *value = value_new(VALUE_BOOL);

    if (value != NULL) {
        value->u.boolean = boolean;
    }
    value_add(container, key, value);
}

void value_add_int64(struct value *container, const char *key, int64_t number)
{
    struct value *value = value_new(VALUE_INT64);

    if (value != NULL) {
        value->u.int64 = number;
    }
    value_add(container, key, value);
}

void value_add_uint64(struct value *container, const char *key, uint64_t number)
{
    struct value *value = value_new(VALUE_UINT64);

    if (value != NULL) {
        value->u.uint64 = number;
    }
    value_add(container, key, value);
}

void value_add_string(struct value *container, const char *key, const char *string)
{
    value_add(container, key, value_bytes(VALUE_STRING, string, strlen(string)));
}

const struct value *value_get(const struct value *dictionary, const char *key)
{
    if (dictionary == NULL || dictionary->type != VALUE_DICTIONARY) {
        return NULL;
    }
    for (const struct value *v = dictionary->u.list.first; v != NULL; v = v->next) {
        if (v->key != NULL && strcmp(v->key, key) == 0) {
            return v;
        }
    }
    return NULL;
}

const struct value *value_get_typed(const struct value *dictionary, const char *key,
                                    enum value_type type)
{
    const struct value *value = value_get(dictionary, key);

    return value != NULL && value->type == type ? value : NULL;
}

const char *value_get_string(const struct value *dictionary, const char *key)
{
    const struct value *value = value_get_typed(dictionary, key, VALUE_STRING);

    return value != NULL ? value->u.data.bytes : NULL;
}

bool value_get_bool(const struct value *dictionary, const char *key, bool *boolean)
{
    const struct value *value = value_get_typed(dictionary, key, VALUE_BOOL);

    if (value == NULL) {
        return false;
    }
    *boolean = value->u.boolean;
    return true;
}

bool value_get_int64(const struct value *dictionary, const char *key, int64_t *number)
{
    const struct value *value = value_get(dictionary, key);

    if (value != NULL && value->type == VALUE_INT64) {
        *number = value->u.int64;
        return true;
    }
    if (value != NULL && value->type == VALUE_UINT64 && value->u.uint64 <= INT64_MAX) {
        *number = (int64_t)value->u.uint64;
        return true;
    }
    return false;
}

bool value_get_uint64(const struct value *dictionary, const char *key, uint64_t *number)
{
    const struct value *value = value_get(dictionary, key);

    if (value != NULL && value->type == VALUE_UINT64) {
        *number = value->u.uint64;
        return true;
    }
    if (value != NULL && value->type == VALUE_INT64 && value->u.int64 >= 0) {
        *number = (uint64_t)value->u.int64;
        return true;
    }
    return false;
}
