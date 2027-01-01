/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "xpc_values.h"

#include <errno.h>
#include <string.h>
#include <xpc/private.h>

/* Requests have two levels, and are our own. */
xpc_object_t xpc_from_value(const struct value *value)
{
    switch (value->type) {
    case VALUE_BOOL:
        return xpc_bool_create(value->u.boolean);
    case VALUE_INT64:
        return xpc_int64_create(value->u.int64);
    case VALUE_UINT64:
        return xpc_uint64_create(value->u.uint64);
    case VALUE_STRING:
        return xpc_string_create(value->u.data.bytes);
    case VALUE_DATA:
        return xpc_data_create(value->u.data.bytes, value->u.data.length);
    case VALUE_DICTIONARY: {
        xpc_object_t dictionary = xpc_dictionary_create(NULL, NULL, 0);

        if (dictionary == NULL) {
            return NULL;
        }
        for (const struct value *v = value->u.list.first; v != NULL; v = v->next) {
            xpc_object_t item = xpc_from_value(v);

            if (item == NULL) {
                xpc_release(dictionary);
                return NULL;
            }
            xpc_dictionary_set_value(dictionary, v->key, item);
            xpc_release(item);
        }
        return dictionary;
    }
    default:
        return NULL;
    }
}

static struct value *convert(xpc_object_t object, unsigned depth)
{
    xpc_type_t type = object != NULL ? xpc_get_type(object) : NULL;
    struct value *value;

    if (type == XPC_TYPE_STRING) {
        const char *string = xpc_string_get_string_ptr(object);

        return value_bytes(VALUE_STRING, string, strlen(string));
    }
    if (type == XPC_TYPE_DATA) {
        return value_bytes(VALUE_DATA, xpc_data_get_bytes_ptr(object), xpc_data_get_length(object));
    }
    value = value_new(VALUE_OTHER);
    if (value == NULL) {
        return NULL;
    }
    if (type == XPC_TYPE_BOOL) {
        value->type = VALUE_BOOL;
        value->u.boolean = xpc_bool_get_value(object);
    }
    else if (type == XPC_TYPE_INT64) {
        value->type = VALUE_INT64;
        value->u.int64 = xpc_int64_get_value(object);
    }
    else if (type == XPC_TYPE_UINT64) {
        value->type = VALUE_UINT64;
        value->u.uint64 = xpc_uint64_get_value(object);
    }
    else if (type == XPC_TYPE_ARRAY && depth < VALUE_DEPTH_MAX) {
        size_t count = xpc_array_get_count(object);

        value->type = VALUE_ARRAY;
        for (size_t i = 0; i < count && !value->failed; i++) {
            value_add(value, NULL, convert(xpc_array_get_value(object, i), depth + 1));
        }
    }
    else if (type == XPC_TYPE_DICTIONARY && depth < VALUE_DEPTH_MAX) {
        value->type = VALUE_DICTIONARY;
        xpc_dictionary_apply(object, ^bool(const char *key, xpc_object_t item) {
          value_add(value, key, convert(item, depth + 1));
          return !value->failed;
        });
    }
    return value;
}

struct value *value_from_xpc(xpc_object_t object)
{
    struct value *value = convert(object, 0);

    if (value != NULL && value->failed) {
        value_free(value);
        return NULL;
    }
    return value;
}

int xpc_plist_label(const void *bytes, size_t length, char label[LABEL_MAX])
{
    xpc_object_t plist = xpc_create_from_plist(bytes, length);
    const char *found = NULL;
    int error = EINVAL;

    if (plist != NULL && xpc_get_type(plist) == XPC_TYPE_DICTIONARY) {
        found = xpc_dictionary_get_string(plist, "Label");
    }
    if (found != NULL && strlen(found) < LABEL_MAX) {
        memcpy(label, found, strlen(found) + 1);
        error = 0;
    }
    if (plist != NULL) {
        xpc_release(plist);
    }
    return error;
}
