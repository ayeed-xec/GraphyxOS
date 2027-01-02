// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "internal.h"
#include "transaction.h"

static int array_reserve(struct _xpc_object_s *array, size_t needed)
{
    size_t capacity;
    xpc_object_t *items;

    if (needed <= array->u.array.capacity) {
        return 0;
    }
    capacity = array->u.array.capacity ? array->u.array.capacity : 8;
    while (capacity < needed) {
        capacity *= 2;
    }
    items = realloc(array->u.array.items, capacity * sizeof(*items));
    if (items == NULL) {
        return -1;
    }
    array->u.array.items = items;
    array->u.array.capacity = capacity;
    return 0;
}

static int dict_reserve(struct _xpc_object_s *dict, size_t needed)
{
    size_t capacity;
    struct xpc_dict_entry *entries;

    if (needed <= dict->u.dict.capacity) {
        return 0;
    }
    capacity = dict->u.dict.capacity ? dict->u.dict.capacity : 8;
    while (capacity < needed) {
        capacity *= 2;
    }
    entries = realloc(dict->u.dict.entries, capacity * sizeof(*entries));
    if (entries == NULL) {
        return -1;
    }
    dict->u.dict.entries = entries;
    dict->u.dict.capacity = capacity;
    return 0;
}

static struct xpc_dict_entry *dict_find(struct _xpc_object_s *dict, const char *key)
{
    if (dict == NULL || dict->type != &_xpc_type_dictionary || key == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < dict->u.dict.count; i++) {
        if (strcmp(dict->u.dict.entries[i].key, key) == 0) {
            return &dict->u.dict.entries[i];
        }
    }
    return NULL;
}

xpc_object_t xpc_array_create(const xpc_object_t *objects, size_t count)
{
    xpc_object_t array = xpc_array_create_empty();

    if (array == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < count; i++) {
        xpc_array_append_value(array, objects != NULL ? objects[i] : NULL);
    }
    return array;
}

xpc_object_t xpc_array_create_empty(void)
{
    return xpc_object_alloc(&_xpc_type_array);
}

size_t xpc_array_get_count(xpc_object_t xarray)
{
    struct _xpc_object_s *array = xarray;

    if (array == NULL || array->type != &_xpc_type_array) {
        return 0;
    }
    return array->u.array.count;
}

xpc_object_t xpc_array_get_value(xpc_object_t xarray, size_t index)
{
    struct _xpc_object_s *array = xarray;

    if (array == NULL || array->type != &_xpc_type_array || index >= array->u.array.count) {
        return NULL;
    }
    return array->u.array.items[index];
}

void xpc_array_append_value(xpc_object_t xarray, xpc_object_t value)
{
    struct _xpc_object_s *array = xarray;

    if (array == NULL || array->type != &_xpc_type_array) {
        return;
    }
    if (array_reserve(array, array->u.array.count + 1) != 0) {
        return;
    }
    array->u.array.items[array->u.array.count++] =
        xpc_retain(value != NULL ? value : xpc_object_null());
}

void xpc_array_set_value(xpc_object_t xarray, size_t index, xpc_object_t value)
{
    struct _xpc_object_s *array = xarray;

    if (array == NULL || array->type != &_xpc_type_array) {
        return;
    }
    if (index >= array->u.array.count) {
        if (array_reserve(array, index + 1) != 0) {
            return;
        }
        while (array->u.array.count <= index) {
            array->u.array.items[array->u.array.count++] = xpc_retain(xpc_object_null());
        }
        xpc_object_t placeholder = array->u.array.items[index];
        array->u.array.items[index] = xpc_retain(value != NULL ? value : xpc_object_null());
        xpc_release(placeholder);
        return;
    }
    xpc_object_t old = array->u.array.items[index];
    array->u.array.items[index] = xpc_retain(value != NULL ? value : xpc_object_null());
    xpc_release(old);
}

bool xpc_array_apply(xpc_object_t xarray, xpc_array_applier_t applier)
{
    struct _xpc_object_s *array = xarray;

    if (array == NULL || array->type != &_xpc_type_array || applier == NULL) {
        return false;
    }
    for (size_t i = 0; i < array->u.array.count; i++) {
        if (!applier(i, array->u.array.items[i])) {
            return false;
        }
    }
    return true;
}

void xpc_array_set_bool(xpc_object_t xarray, size_t index, bool value)
{
    xpc_object_t object = xpc_bool_create(value);
    xpc_array_set_value(xarray, index, object);
    xpc_release(object);
}

bool xpc_array_get_bool(xpc_object_t xarray, size_t index)
{
    xpc_object_t object = xpc_array_get_value(xarray, index);

    return object != NULL && xpc_get_type(object) == XPC_TYPE_BOOL && xpc_bool_get_value(object);
}

void xpc_array_set_int64(xpc_object_t xarray, size_t index, int64_t value)
{
    xpc_object_t object = xpc_int64_create(value);
    xpc_array_set_value(xarray, index, object);
    xpc_release(object);
}

int64_t xpc_array_get_int64(xpc_object_t xarray, size_t index)
{
    xpc_object_t object = xpc_array_get_value(xarray, index);

    if (object == NULL || xpc_get_type(object) != XPC_TYPE_INT64) {
        return 0;
    }
    return xpc_int64_get_value(object);
}

void xpc_array_set_uint64(xpc_object_t xarray, size_t index, uint64_t value)
{
    xpc_object_t object = xpc_uint64_create(value);
    xpc_array_set_value(xarray, index, object);
    xpc_release(object);
}

uint64_t xpc_array_get_uint64(xpc_object_t xarray, size_t index)
{
    xpc_object_t object = xpc_array_get_value(xarray, index);

    if (object == NULL || xpc_get_type(object) != XPC_TYPE_UINT64) {
        return 0;
    }
    return xpc_uint64_get_value(object);
}

void xpc_array_set_double(xpc_object_t xarray, size_t index, double value)
{
    xpc_object_t object = xpc_double_create(value);
    xpc_array_set_value(xarray, index, object);
    xpc_release(object);
}

double xpc_array_get_double(xpc_object_t xarray, size_t index)
{
    xpc_object_t object = xpc_array_get_value(xarray, index);

    if (object == NULL || xpc_get_type(object) != XPC_TYPE_DOUBLE) {
        return 0.0;
    }
    return xpc_double_get_value(object);
}

void xpc_array_set_date(xpc_object_t xarray, size_t index, int64_t value)
{
    xpc_object_t object = xpc_date_create(value);
    xpc_array_set_value(xarray, index, object);
    xpc_release(object);
}

int64_t xpc_array_get_date(xpc_object_t xarray, size_t index)
{
    xpc_object_t object = xpc_array_get_value(xarray, index);

    if (object == NULL || xpc_get_type(object) != XPC_TYPE_DATE) {
        return 0;
    }
    return xpc_date_get_value(object);
}

void xpc_array_set_data(xpc_object_t xarray, size_t index, const void *bytes, size_t length)
{
    xpc_object_t object = xpc_data_create(bytes, length);
    xpc_array_set_value(xarray, index, object);
    xpc_release(object);
}

const void *xpc_array_get_data(xpc_object_t xarray, size_t index, size_t *length)
{
    xpc_object_t object = xpc_array_get_value(xarray, index);

    if (object == NULL || xpc_get_type(object) != XPC_TYPE_DATA) {
        if (length != NULL) {
            *length = 0;
        }
        return NULL;
    }
    if (length != NULL) {
        *length = xpc_data_get_length(object);
    }
    return xpc_data_get_bytes_ptr(object);
}

void xpc_array_set_string(xpc_object_t xarray, size_t index, const char *string)
{
    xpc_object_t object = xpc_string_create(string);
    xpc_array_set_value(xarray, index, object);
    xpc_release(object);
}

const char *xpc_array_get_string(xpc_object_t xarray, size_t index)
{
    xpc_object_t object = xpc_array_get_value(xarray, index);

    if (object == NULL || xpc_get_type(object) != XPC_TYPE_STRING) {
        return NULL;
    }
    return xpc_string_get_string_ptr(object);
}

void xpc_array_set_uuid(xpc_object_t xarray, size_t index, const uint8_t uuid[16])
{
    xpc_object_t object = xpc_uuid_create(uuid);
    xpc_array_set_value(xarray, index, object);
    xpc_release(object);
}

const uint8_t *xpc_array_get_uuid(xpc_object_t xarray, size_t index)
{
    xpc_object_t object = xpc_array_get_value(xarray, index);

    if (object == NULL || xpc_get_type(object) != XPC_TYPE_UUID) {
        return NULL;
    }
    return xpc_uuid_get_bytes(object);
}

xpc_object_t xpc_array_get_array(xpc_object_t xarray, size_t index)
{
    xpc_object_t object = xpc_array_get_value(xarray, index);

    return object != NULL && xpc_get_type(object) == XPC_TYPE_ARRAY ? object : NULL;
}

xpc_object_t xpc_array_get_dictionary(xpc_object_t xarray, size_t index)
{
    xpc_object_t object = xpc_array_get_value(xarray, index);

    return object != NULL && xpc_get_type(object) == XPC_TYPE_DICTIONARY ? object : NULL;
}

xpc_object_t xpc_dictionary_create(const char *const *keys, const xpc_object_t *values,
                                   size_t count)
{
    xpc_object_t dict = xpc_object_alloc(&_xpc_type_dictionary);

    if (dict == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < count; i++) {
        if (keys == NULL || keys[i] == NULL) {
            continue;
        }
        xpc_dictionary_set_value(dict, keys[i], values != NULL ? values[i] : NULL);
    }
    return dict;
}

xpc_object_t xpc_dictionary_get_value(xpc_object_t xdict, const char *key)
{
    struct _xpc_object_s *dict = xdict;
    struct xpc_dict_entry *entry = dict_find(dict, key);

    if (entry == NULL) {
        return NULL;
    }
    return entry->value;
}

void xpc_dictionary_set_value(xpc_object_t xdict, const char *key, xpc_object_t value)
{
    struct _xpc_object_s *dict = xdict;
    struct xpc_dict_entry *entry;

    if (dict == NULL || dict->type != &_xpc_type_dictionary || key == NULL) {
        return;
    }
    entry = dict_find(dict, key);
    if (value == NULL) {
        if (entry == NULL) {
            return;
        }
        size_t index = (size_t)(entry - dict->u.dict.entries);
        free(entry->key);
        xpc_release(entry->value);
        memmove(&dict->u.dict.entries[index], &dict->u.dict.entries[index + 1],
                (dict->u.dict.count - index - 1) * sizeof(*entry));
        dict->u.dict.count--;
        return;
    }
    if (entry != NULL) {
        xpc_object_t old = entry->value;
        entry->value = xpc_retain(value);
        xpc_release(old);
        return;
    }
    if (dict_reserve(dict, dict->u.dict.count + 1) != 0) {
        return;
    }
    entry = &dict->u.dict.entries[dict->u.dict.count];
    entry->key = xpc_strdup(key);
    if (entry->key == NULL) {
        return;
    }
    entry->value = xpc_retain(value);
    dict->u.dict.count++;
}

size_t xpc_dictionary_get_count(xpc_object_t xdict)
{
    struct _xpc_object_s *dict = xdict;

    if (dict == NULL || dict->type != &_xpc_type_dictionary) {
        return 0;
    }
    return dict->u.dict.count;
}

bool xpc_dictionary_apply(xpc_object_t xdict, xpc_dictionary_applier_t applier)
{
    struct _xpc_object_s *dict = xdict;

    if (dict == NULL || dict->type != &_xpc_type_dictionary || applier == NULL) {
        return false;
    }
    for (size_t i = 0; i < dict->u.dict.count; i++) {
        if (!applier(dict->u.dict.entries[i].key, dict->u.dict.entries[i].value)) {
            return false;
        }
    }
    return true;
}

xpc_object_t xpc_dictionary_create_reply(xpc_object_t original)
{
    struct _xpc_object_s *request = original;
    struct _xpc_object_s *reply;

    if (request == NULL || request->type != &_xpc_type_dictionary ||
        request->reply_connection == NULL || request->reply_message_id == 0 ||
        (request->message_flags & XPC_MSG_FLAG_REPLY) != 0) {
        return NULL;
    }
    reply = xpc_object_alloc(&_xpc_type_dictionary);
    if (reply == NULL) {
        return NULL;
    }
    reply->reply_connection = xpc_retain(request->reply_connection);
    reply->reply_message_id = request->reply_message_id;
    reply->message_flags = XPC_MSG_FLAG_REPLY;
    if (!xpc_object_is_foreign(request) &&
        (__atomic_load_n(&request->message_flags, __ATOMIC_RELAXED) & XPC_MESSAGE_HELD) != 0) {
        /* One of its own: the request may go first, or be answered with another reply. */
        __atomic_load_n(&xpc_message_begin, __ATOMIC_ACQUIRE)();
        reply->message_flags |= XPC_MESSAGE_HELD;
    }
    return reply;
}

xpc_connection_t xpc_dictionary_get_remote_connection(xpc_object_t xdict)
{
    struct _xpc_object_s *dict = xdict;

    if (dict == NULL || dict->type != &_xpc_type_dictionary) {
        return NULL;
    }
    return dict->reply_connection;
}

void xpc_dictionary_set_bool(xpc_object_t xdict, const char *key, bool value)
{
    xpc_object_t object = xpc_bool_create(value);
    xpc_dictionary_set_value(xdict, key, object);
    xpc_release(object);
}

bool xpc_dictionary_get_bool(xpc_object_t xdict, const char *key)
{
    xpc_object_t object = xpc_dictionary_get_value(xdict, key);

    return object != NULL && xpc_get_type(object) == XPC_TYPE_BOOL && xpc_bool_get_value(object);
}

void xpc_dictionary_set_int64(xpc_object_t xdict, const char *key, int64_t value)
{
    xpc_object_t object = xpc_int64_create(value);
    xpc_dictionary_set_value(xdict, key, object);
    xpc_release(object);
}

int64_t xpc_dictionary_get_int64(xpc_object_t xdict, const char *key)
{
    xpc_object_t object = xpc_dictionary_get_value(xdict, key);

    if (object == NULL || xpc_get_type(object) != XPC_TYPE_INT64) {
        return 0;
    }
    return xpc_int64_get_value(object);
}

void xpc_dictionary_set_uint64(xpc_object_t xdict, const char *key, uint64_t value)
{
    xpc_object_t object = xpc_uint64_create(value);
    xpc_dictionary_set_value(xdict, key, object);
    xpc_release(object);
}

uint64_t xpc_dictionary_get_uint64(xpc_object_t xdict, const char *key)
{
    xpc_object_t object = xpc_dictionary_get_value(xdict, key);

    if (object == NULL || xpc_get_type(object) != XPC_TYPE_UINT64) {
        return 0;
    }
    return xpc_uint64_get_value(object);
}

void xpc_dictionary_set_double(xpc_object_t xdict, const char *key, double value)
{
    xpc_object_t object = xpc_double_create(value);
    xpc_dictionary_set_value(xdict, key, object);
    xpc_release(object);
}

double xpc_dictionary_get_double(xpc_object_t xdict, const char *key)
{
    xpc_object_t object = xpc_dictionary_get_value(xdict, key);

    if (object == NULL || xpc_get_type(object) != XPC_TYPE_DOUBLE) {
        return 0.0;
    }
    return xpc_double_get_value(object);
}

void xpc_dictionary_set_date(xpc_object_t xdict, const char *key, int64_t value)
{
    xpc_object_t object = xpc_date_create(value);
    xpc_dictionary_set_value(xdict, key, object);
    xpc_release(object);
}

int64_t xpc_dictionary_get_date(xpc_object_t xdict, const char *key)
{
    xpc_object_t object = xpc_dictionary_get_value(xdict, key);

    if (object == NULL || xpc_get_type(object) != XPC_TYPE_DATE) {
        return 0;
    }
    return xpc_date_get_value(object);
}

void xpc_dictionary_set_data(xpc_object_t xdict, const char *key, const void *bytes, size_t length)
{
    xpc_object_t object = xpc_data_create(bytes, length);
    xpc_dictionary_set_value(xdict, key, object);
    xpc_release(object);
}

const void *xpc_dictionary_get_data(xpc_object_t xdict, const char *key, size_t *length)
{
    xpc_object_t object = xpc_dictionary_get_value(xdict, key);

    if (object == NULL || xpc_get_type(object) != XPC_TYPE_DATA) {
        if (length != NULL) {
            *length = 0;
        }
        return NULL;
    }
    if (length != NULL) {
        *length = xpc_data_get_length(object);
    }
    return xpc_data_get_bytes_ptr(object);
}

void xpc_dictionary_set_string(xpc_object_t xdict, const char *key, const char *string)
{
    xpc_object_t object = xpc_string_create(string);
    xpc_dictionary_set_value(xdict, key, object);
    xpc_release(object);
}

const char *xpc_dictionary_get_string(xpc_object_t xdict, const char *key)
{
    struct _xpc_object_s *dict = xdict;

    if (dict == NULL || key == NULL) {
        return NULL;
    }
    if (dict->type == &_xpc_type_error) {
        if (strcmp(key, XPC_ERROR_KEY_DESCRIPTION) == 0) {
            return dict->u.error_desc;
        }
        return NULL;
    }
    if (dict->type != &_xpc_type_dictionary) {
        return NULL;
    }
    xpc_object_t object = xpc_dictionary_get_value(xdict, key);
    if (object == NULL || xpc_get_type(object) != XPC_TYPE_STRING) {
        return NULL;
    }
    return xpc_string_get_string_ptr(object);
}

void xpc_dictionary_set_uuid(xpc_object_t xdict, const char *key, const uint8_t uuid[16])
{
    xpc_object_t object = xpc_uuid_create(uuid);
    xpc_dictionary_set_value(xdict, key, object);
    xpc_release(object);
}

const uint8_t *xpc_dictionary_get_uuid(xpc_object_t xdict, const char *key)
{
    xpc_object_t object = xpc_dictionary_get_value(xdict, key);

    if (object == NULL || xpc_get_type(object) != XPC_TYPE_UUID) {
        return NULL;
    }
    return xpc_uuid_get_bytes(object);
}

xpc_object_t xpc_dictionary_get_array(xpc_object_t xdict, const char *key)
{
    xpc_object_t object = xpc_dictionary_get_value(xdict, key);

    return object != NULL && xpc_get_type(object) == XPC_TYPE_ARRAY ? object : NULL;
}

xpc_object_t xpc_dictionary_get_dictionary(xpc_object_t xdict, const char *key)
{
    xpc_object_t object = xpc_dictionary_get_value(xdict, key);

    return object != NULL && xpc_get_type(object) == XPC_TYPE_DICTIONARY ? object : NULL;
}

void xpc_dictionary_set_connection(xpc_object_t xdict, const char *key, xpc_connection_t connection)
{
    xpc_dictionary_set_value(xdict, key, connection);
}
