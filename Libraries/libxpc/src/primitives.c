// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <stdio.h>
#include <time.h>

#include "internal.h"

static struct _xpc_object_s xpc_null_singleton = {
    .type = &_xpc_type_null,
    .refcount = XPC_IMMORTAL_REFCOUNT,
};

xpc_object_t xpc_object_null(void)
{
    return &xpc_null_singleton;
}

xpc_object_t xpc_null_create(void)
{
    return &xpc_null_singleton;
}

xpc_object_t xpc_bool_create(bool value)
{
    struct _xpc_object_s *object = xpc_object_alloc(&_xpc_type_bool);

    if (object != NULL) {
        object->u.boolean = value;
    }
    return object;
}

bool xpc_bool_get_value(xpc_object_t xboolean)
{
    struct _xpc_object_s *object = xboolean;

    if (object == NULL || object->type != &_xpc_type_bool) {
        return false;
    }
    return object->u.boolean;
}

xpc_object_t xpc_int64_create(int64_t value)
{
    struct _xpc_object_s *object = xpc_object_alloc(&_xpc_type_int64);

    if (object != NULL) {
        object->u.i64 = value;
    }
    return object;
}

int64_t xpc_int64_get_value(xpc_object_t xint)
{
    struct _xpc_object_s *object = xint;

    if (object == NULL || object->type != &_xpc_type_int64) {
        return 0;
    }
    return object->u.i64;
}

xpc_object_t xpc_uint64_create(uint64_t value)
{
    struct _xpc_object_s *object = xpc_object_alloc(&_xpc_type_uint64);

    if (object != NULL) {
        object->u.u64 = value;
    }
    return object;
}

uint64_t xpc_uint64_get_value(xpc_object_t xuint)
{
    struct _xpc_object_s *object = xuint;

    if (object == NULL || object->type != &_xpc_type_uint64) {
        return 0;
    }
    return object->u.u64;
}

xpc_object_t xpc_double_create(double value)
{
    struct _xpc_object_s *object = xpc_object_alloc(&_xpc_type_double);

    if (object != NULL) {
        object->u.dbl = value;
    }
    return object;
}

double xpc_double_get_value(xpc_object_t xdouble)
{
    struct _xpc_object_s *object = xdouble;

    if (object == NULL || object->type != &_xpc_type_double) {
        return 0.0;
    }
    return object->u.dbl;
}

xpc_object_t xpc_date_create(int64_t interval)
{
    struct _xpc_object_s *object = xpc_object_alloc(&_xpc_type_date);

    if (object != NULL) {
        object->u.date = interval;
    }
    return object;
}

xpc_object_t xpc_date_create_from_current(void)
{
    struct timespec now;

    if (clock_gettime(CLOCK_REALTIME, &now) != 0) {
        return xpc_date_create(0);
    }
    return xpc_date_create((int64_t)(now.tv_sec - 978307200) * 1000000000LL + now.tv_nsec);
}

int64_t xpc_date_get_value(xpc_object_t xdate)
{
    struct _xpc_object_s *object = xdate;

    if (object == NULL || object->type != &_xpc_type_date) {
        return 0;
    }
    return object->u.date;
}

xpc_object_t xpc_data_create(const void *bytes, size_t length)
{
    struct _xpc_object_s *object;

    if (bytes == NULL && length != 0) {
        return NULL;
    }
    object = xpc_object_alloc(&_xpc_type_data);
    if (object == NULL) {
        return NULL;
    }
    if (length != 0) {
        object->u.data.bytes = malloc(length);
        if (object->u.data.bytes == NULL) {
            free(object);
            return NULL;
        }
        memcpy(object->u.data.bytes, bytes, length);
    }
    object->u.data.len = length;
    return object;
}

const void *xpc_data_get_bytes_ptr(xpc_object_t xdata)
{
    struct _xpc_object_s *object = xdata;

    if (object == NULL || object->type != &_xpc_type_data) {
        return NULL;
    }
    return object->u.data.bytes;
}

size_t xpc_data_get_bytes(xpc_object_t xdata, void *buffer, size_t length)
{
    struct _xpc_object_s *object = xdata;
    size_t count;

    if (object == NULL || object->type != &_xpc_type_data) {
        return 0;
    }
    count = object->u.data.len < length ? object->u.data.len : length;
    if (buffer != NULL && count != 0) {
        memcpy(buffer, object->u.data.bytes, count);
    }
    return count;
}

size_t xpc_data_get_length(xpc_object_t xdata)
{
    struct _xpc_object_s *object = xdata;

    if (object == NULL || object->type != &_xpc_type_data) {
        return 0;
    }
    return object->u.data.len;
}

xpc_object_t xpc_string_create(const char *string)
{
    struct _xpc_object_s *object;
    size_t length;

    if (string == NULL) {
        return NULL;
    }
    length = strlen(string);
    object = xpc_object_alloc(&_xpc_type_string);
    if (object == NULL) {
        return NULL;
    }
    object->u.string.ptr = xpc_strndup(string, length);
    if (object->u.string.ptr == NULL) {
        free(object);
        return NULL;
    }
    object->u.string.len = length;
    object->u.string.owned = 1;
    return object;
}

xpc_object_t xpc_string_create_owned(char *string)
{
    struct _xpc_object_s *object;

    if (string == NULL) {
        return NULL;
    }
    object = xpc_object_alloc(&_xpc_type_string);
    if (object == NULL) {
        return NULL;
    }
    object->u.string.ptr = string;
    object->u.string.len = strlen(string);
    object->u.string.owned = 1;
    return object;
}

xpc_object_t xpc_string_create_with_format_and_arguments(const char *fmt, va_list args)
{
    va_list copy;
    int length;
    char *buffer;
    xpc_object_t object;

    if (fmt == NULL) {
        return NULL;
    }
    va_copy(copy, args);
    length = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (length < 0) {
        return NULL;
    }
    buffer = malloc((size_t)length + 1);
    if (buffer == NULL) {
        return NULL;
    }
    vsnprintf(buffer, (size_t)length + 1, fmt, args);
    object = xpc_string_create_owned(buffer);
    if (object == NULL) {
        free(buffer);
    }
    return object;
}

xpc_object_t xpc_string_create_with_format(const char *fmt, ...)
{
    va_list args;
    xpc_object_t object;

    va_start(args, fmt);
    object = xpc_string_create_with_format_and_arguments(fmt, args);
    va_end(args);
    return object;
}

size_t xpc_string_get_length(xpc_object_t xstring)
{
    struct _xpc_object_s *object = xstring;

    if (object == NULL || object->type != &_xpc_type_string) {
        return 0;
    }
    return object->u.string.len;
}

const char *xpc_string_get_string_ptr(xpc_object_t xstring)
{
    struct _xpc_object_s *object = xstring;

    if (object == NULL || object->type != &_xpc_type_string) {
        return NULL;
    }
    return object->u.string.ptr;
}

xpc_object_t xpc_uuid_create(const uint8_t uuid[16])
{
    struct _xpc_object_s *object;

    if (uuid == NULL) {
        return NULL;
    }
    object = xpc_object_alloc(&_xpc_type_uuid);
    if (object != NULL) {
        memcpy(object->u.uuid, uuid, sizeof(object->u.uuid));
    }
    return object;
}

const uint8_t *xpc_uuid_get_bytes(xpc_object_t xuuid)
{
    struct _xpc_object_s *object = xuuid;

    if (object == NULL || object->type != &_xpc_type_uuid) {
        return NULL;
    }
    return object->u.uuid;
}
