// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <stdio.h>
#include <time.h>

#include "internal.h"
#include "transaction.h"

XPC_EXPORT const struct _xpc_type_s _xpc_type_null = {"null"};
XPC_EXPORT const struct _xpc_type_s _xpc_type_bool = {"boolean"};
XPC_EXPORT const struct _xpc_type_s _xpc_type_int64 = {"int64"};
XPC_EXPORT const struct _xpc_type_s _xpc_type_uint64 = {"uint64"};
XPC_EXPORT const struct _xpc_type_s _xpc_type_double = {"double"};
XPC_EXPORT const struct _xpc_type_s _xpc_type_date = {"date"};
XPC_EXPORT const struct _xpc_type_s _xpc_type_data = {"data"};
XPC_EXPORT const struct _xpc_type_s _xpc_type_string = {"string"};
XPC_EXPORT const struct _xpc_type_s _xpc_type_uuid = {"uuid"};
XPC_EXPORT const struct _xpc_type_s _xpc_type_array = {"array"};
XPC_EXPORT const struct _xpc_type_s _xpc_type_dictionary = {"dictionary"};
XPC_EXPORT const struct _xpc_type_s _xpc_type_endpoint = {"endpoint"};
XPC_EXPORT const struct _xpc_type_s _xpc_type_connection = {"connection"};
XPC_EXPORT const struct _xpc_type_s _xpc_type_error = {"error"};
XPC_EXPORT const struct _xpc_type_s _xpc_type_fd = {"file port"};
XPC_EXPORT const struct _xpc_type_s _xpc_type_shmem = {"shared memory"};
const struct _xpc_type_s xpc_type_pipe = {"pipe"};

struct _xpc_object_s *xpc_object_alloc(xpc_type_t type)
{
    struct _xpc_object_s *object = calloc(1, sizeof(*object));

    if (object == NULL) {
        return NULL;
    }
    object->type = type;
    object->refcount = 1;
    object->fork_generation = xpc_fork_generation();
    return object;
}

void *xpc_alloc(size_t size)
{
    return malloc(size);
}

void *xpc_calloc(size_t count, size_t size)
{
    return calloc(count, size);
}

char *xpc_strndup(const char *string, size_t length)
{
    char *copy;

    if (string == NULL) {
        return NULL;
    }
    copy = malloc(length + 1);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, string, length);
    copy[length] = '\0';
    return copy;
}

char *xpc_strdup(const char *string)
{
    if (string == NULL) {
        return NULL;
    }
    return xpc_strndup(string, strlen(string));
}

xpc_object_t xpc_retain(xpc_object_t object)
{
    struct _xpc_object_s *o = object;

    if (o == NULL) {
        return NULL;
    }
    if (__atomic_load_n(&o->refcount, __ATOMIC_RELAXED) >= XPC_IMMORTAL_REFCOUNT) {
        return object;
    }
    __atomic_add_fetch(&o->refcount, 1, __ATOMIC_RELAXED);
    return object;
}

void (*xpc_message_begin)(void);
void (*xpc_message_end)(void);

void xpc_message_let_go(struct _xpc_object_s *message)
{
    uint32_t flags =
        __atomic_fetch_and(&message->message_flags, ~XPC_MESSAGE_HELD, __ATOMIC_RELAXED);

    /* The parent of a fork still has its message, and ends the transaction itself. */
    if ((flags & XPC_MESSAGE_HELD) != 0 && !xpc_object_is_foreign(message)) {
        __atomic_load_n(&xpc_message_end, __ATOMIC_ACQUIRE)();
    }
}

void xpc_release(xpc_object_t object)
{
    struct _xpc_object_s *o = object;

    if (o == NULL) {
        return;
    }
    if (__atomic_load_n(&o->refcount, __ATOMIC_RELAXED) >= XPC_IMMORTAL_REFCOUNT) {
        return;
    }
    if (__atomic_sub_fetch(&o->refcount, 1, __ATOMIC_ACQ_REL) != 0) {
        return;
    }
    if (o->reply_connection != NULL) {
        xpc_release(o->reply_connection);
    }
    if (o->type == XPC_TYPE_CONNECTION) {
        xpc_connection_dispose(object);
    }
    else if (o->type == XPC_TYPE_STRING) {
        if (o->u.string.owned) {
            free(o->u.string.ptr);
        }
    }
    else if (o->type == XPC_TYPE_DATA) {
        free(o->u.data.bytes);
    }
    else if (o->type == XPC_TYPE_ARRAY) {
        for (size_t i = 0; i < o->u.array.count; i++) {
            xpc_release(o->u.array.items[i]);
        }
        free(o->u.array.items);
    }
    else if (o->type == XPC_TYPE_DICTIONARY) {
        for (size_t i = 0; i < o->u.dict.count; i++) {
            free(o->u.dict.entries[i].key);
            xpc_release(o->u.dict.entries[i].value);
        }
        free(o->u.dict.entries);
    }
    else if (o->type == XPC_TYPE_ENDPOINT) {
        if (MACH_PORT_VALID(o->u.endpoint.port) && !xpc_object_is_foreign(o)) {
            mach_port_deallocate(mach_task_self(), o->u.endpoint.port);
        }
    }
    else if (o->type == &xpc_type_pipe) {
        xpc_pipe_dispose(object);
    }
    else if (o->type == XPC_TYPE_ERROR) {
        /* Decoded from a message; the library's own errors are immortal. */
        free((void *)(uintptr_t)o->u.error_desc);
    }
    /* Last: the process may end with it. */
    xpc_message_let_go(o);
    free(o);
}

xpc_type_t xpc_get_type(xpc_object_t object)
{
    struct _xpc_object_s *o = object;

    if (o == NULL) {
        return NULL;
    }
    return o->type;
}

const char *xpc_type_get_name(xpc_type_t type)
{
    if (type == NULL) {
        return "unknown";
    }
    return type->name;
}

static uint64_t hash_mix(uint64_t hash, const void *data, size_t length)
{
    const unsigned char *bytes = data;

    for (size_t i = 0; i < length; i++) {
        hash ^= bytes[i];
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

size_t xpc_hash(xpc_object_t object)
{
    struct _xpc_object_s *o = object;
    uint64_t hash = 0xcbf29ce484222325ULL;

    if (o == NULL) {
        return (size_t)hash;
    }
    hash = hash_mix(hash, &o->type, sizeof(o->type));
    if (o->type == XPC_TYPE_BOOL) {
        unsigned char value = o->u.boolean ? 1 : 0;
        hash = hash_mix(hash, &value, sizeof(value));
    }
    else if (o->type == XPC_TYPE_INT64) {
        hash = hash_mix(hash, &o->u.i64, sizeof(o->u.i64));
    }
    else if (o->type == XPC_TYPE_UINT64) {
        hash = hash_mix(hash, &o->u.u64, sizeof(o->u.u64));
    }
    else if (o->type == XPC_TYPE_DOUBLE) {
        hash = hash_mix(hash, &o->u.dbl, sizeof(o->u.dbl));
    }
    else if (o->type == XPC_TYPE_DATE) {
        hash = hash_mix(hash, &o->u.date, sizeof(o->u.date));
    }
    else if (o->type == XPC_TYPE_STRING) {
        hash = hash_mix(hash, o->u.string.ptr, o->u.string.len);
    }
    else if (o->type == XPC_TYPE_DATA) {
        hash = hash_mix(hash, o->u.data.bytes, o->u.data.len);
    }
    else if (o->type == XPC_TYPE_UUID) {
        hash = hash_mix(hash, o->u.uuid, sizeof(o->u.uuid));
    }
    else if (o->type == XPC_TYPE_ARRAY) {
        for (size_t i = 0; i < o->u.array.count; i++) {
            uint64_t item = (uint64_t)xpc_hash(o->u.array.items[i]);
            hash = hash_mix(hash, &item, sizeof(item));
        }
    }
    else if (o->type == XPC_TYPE_DICTIONARY) {
        uint64_t combined = 0;
        for (size_t i = 0; i < o->u.dict.count; i++) {
            uint64_t entry = 0xcbf29ce484222325ULL;
            entry = hash_mix(entry, o->u.dict.entries[i].key, strlen(o->u.dict.entries[i].key));
            uint64_t value = (uint64_t)xpc_hash(o->u.dict.entries[i].value);
            entry = hash_mix(entry, &value, sizeof(value));
            combined ^= entry;
        }
        hash = hash_mix(hash, &combined, sizeof(combined));
    }
    else if (o->type == XPC_TYPE_ERROR) {
        hash = hash_mix(hash, o->u.error_desc ? o->u.error_desc : "",
                        o->u.error_desc ? strlen(o->u.error_desc) : 0);
    }
    else if (o->type == XPC_TYPE_ENDPOINT) {
        hash = hash_mix(hash, &o->u.endpoint.port, sizeof(o->u.endpoint.port));
    }
    return (size_t)hash;
}

bool xpc_equal(xpc_object_t object1, xpc_object_t object2)
{
    struct _xpc_object_s *a = object1;
    struct _xpc_object_s *b = object2;

    if (a == b) {
        return true;
    }
    if (a == NULL || b == NULL || a->type != b->type) {
        return false;
    }
    if (a->type == XPC_TYPE_NULL) {
        return true;
    }
    if (a->type == XPC_TYPE_BOOL) {
        return a->u.boolean == b->u.boolean;
    }
    if (a->type == XPC_TYPE_INT64) {
        return a->u.i64 == b->u.i64;
    }
    if (a->type == XPC_TYPE_UINT64) {
        return a->u.u64 == b->u.u64;
    }
    if (a->type == XPC_TYPE_DOUBLE) {
        return memcmp(&a->u.dbl, &b->u.dbl, sizeof(double)) == 0 || (a->u.dbl == b->u.dbl);
    }
    if (a->type == XPC_TYPE_DATE) {
        return a->u.date == b->u.date;
    }
    if (a->type == XPC_TYPE_ERROR) {
        return strcmp(a->u.error_desc, b->u.error_desc) == 0;
    }
    if (a->type == XPC_TYPE_ENDPOINT) {
        return a->u.endpoint.port == b->u.endpoint.port;
    }
    if (a->type == XPC_TYPE_UUID) {
        return memcmp(a->u.uuid, b->u.uuid, sizeof(a->u.uuid)) == 0;
    }
    if (a->type == XPC_TYPE_STRING) {
        return a->u.string.len == b->u.string.len &&
               memcmp(a->u.string.ptr, b->u.string.ptr, a->u.string.len) == 0;
    }
    if (a->type == XPC_TYPE_DATA) {
        return a->u.data.len == b->u.data.len &&
               memcmp(a->u.data.bytes, b->u.data.bytes, a->u.data.len) == 0;
    }
    if (a->type == XPC_TYPE_ARRAY) {
        if (a->u.array.count != b->u.array.count) {
            return false;
        }
        for (size_t i = 0; i < a->u.array.count; i++) {
            if (!xpc_equal(a->u.array.items[i], b->u.array.items[i])) {
                return false;
            }
        }
        return true;
    }
    if (a->type == XPC_TYPE_DICTIONARY) {
        if (a->u.dict.count != b->u.dict.count) {
            return false;
        }
        for (size_t i = 0; i < a->u.dict.count; i++) {
            xpc_object_t other = xpc_dictionary_get_value(object2, a->u.dict.entries[i].key);
            if (other == NULL || !xpc_equal(a->u.dict.entries[i].value, other)) {
                return false;
            }
        }
        return true;
    }
    return false;
}

static xpc_object_t copy_object(xpc_object_t object)
{
    struct _xpc_object_s *o = object;
    xpc_object_t copy;

    if (o == NULL) {
        return NULL;
    }
    if (o->type == XPC_TYPE_ARRAY) {
        copy = xpc_array_create_empty();
        if (copy == NULL) {
            return NULL;
        }
        for (size_t i = 0; i < o->u.array.count; i++) {
            xpc_object_t item = copy_object(o->u.array.items[i]);
            xpc_array_append_value(copy, item);
            xpc_release(item);
        }
        return copy;
    }
    if (o->type == XPC_TYPE_DICTIONARY) {
        copy = xpc_dictionary_create(NULL, NULL, 0);
        if (copy == NULL) {
            return NULL;
        }
        for (size_t i = 0; i < o->u.dict.count; i++) {
            xpc_object_t value = copy_object(o->u.dict.entries[i].value);
            xpc_dictionary_set_value(copy, o->u.dict.entries[i].key, value);
            xpc_release(value);
        }
        return copy;
    }
    return xpc_retain(object);
}

xpc_object_t xpc_copy(xpc_object_t object)
{
    return copy_object(object);
}

struct xpc_buffer {
    char *data;
    size_t length;
    size_t capacity;
};

static void buffer_reserve(struct xpc_buffer *buffer, size_t extra)
{
    size_t capacity;
    char *data;

    if (buffer->length + extra + 1 <= buffer->capacity) {
        return;
    }
    capacity = buffer->capacity ? buffer->capacity : 64;
    while (capacity < buffer->length + extra + 1) {
        capacity *= 2;
    }
    data = realloc(buffer->data, capacity);
    if (data == NULL) {
        return;
    }
    buffer->data = data;
    buffer->capacity = capacity;
}

static void buffer_appendf(struct xpc_buffer *buffer, const char *fmt, ...)
{
    va_list args, copy;
    int needed;

    va_start(args, fmt);
    va_copy(copy, args);
    needed = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (needed < 0) {
        va_end(args);
        return;
    }
    buffer_reserve(buffer, (size_t)needed);
    if (buffer->data != NULL) {
        vsnprintf(buffer->data + buffer->length, buffer->capacity - buffer->length, fmt, args);
        buffer->length += (size_t)needed;
    }
    va_end(args);
}

static void describe_object(struct xpc_buffer *buffer, xpc_object_t object)
{
    struct _xpc_object_s *o = object;

    if (o == NULL || o->type == XPC_TYPE_NULL) {
        buffer_appendf(buffer, "<xpc: null>");
        return;
    }
    if (o->type == XPC_TYPE_BOOL) {
        buffer_appendf(buffer, "<xpc: bool: %s>", o->u.boolean ? "true" : "false");
    }
    else if (o->type == XPC_TYPE_INT64) {
        buffer_appendf(buffer, "<xpc: int64: %lld>", (long long)o->u.i64);
    }
    else if (o->type == XPC_TYPE_UINT64) {
        buffer_appendf(buffer, "<xpc: uint64: %llu>", (unsigned long long)o->u.u64);
    }
    else if (o->type == XPC_TYPE_DOUBLE) {
        buffer_appendf(buffer, "<xpc: double: %g>", o->u.dbl);
    }
    else if (o->type == XPC_TYPE_DATE) {
        int64_t seconds = 978307200 + o->u.date / 1000000000;
        struct tm tm;
        char text[64];

        if (gmtime_r((const time_t *)&seconds, &tm) != NULL &&
            strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S +0000", &tm) > 0) {
            buffer_appendf(buffer, "<xpc: date: %s>", text);
        }
        else {
            buffer_appendf(buffer, "<xpc: date: %lld>", (long long)o->u.date);
        }
    }
    else if (o->type == XPC_TYPE_STRING) {
        buffer_appendf(buffer, "<xpc: string: '%.*s'>", (int)o->u.string.len, o->u.string.ptr);
    }
    else if (o->type == XPC_TYPE_DATA) {
        size_t shown = o->u.data.len < 64 ? o->u.data.len : 64;
        buffer_appendf(buffer, "<xpc: data: { length = %zu, bytes = 0x", o->u.data.len);
        for (size_t i = 0; i < shown; i++) {
            buffer_appendf(buffer, "%02x", o->u.data.bytes[i]);
        }
        buffer_appendf(buffer, " }>");
    }
    else if (o->type == XPC_TYPE_UUID) {
        const uint8_t *u = o->u.uuid;
        buffer_appendf(buffer,
                       "<xpc: uuid: %02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-"
                       "%02x%02x%02x%02x%02x%02x>",
                       u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11],
                       u[12], u[13], u[14], u[15]);
    }
    else if (o->type == XPC_TYPE_ENDPOINT) {
        buffer_appendf(buffer, "<xpc: endpoint: 0x%x>", o->u.endpoint.port);
    }
    else if (o->type == XPC_TYPE_CONNECTION) {
        buffer_appendf(buffer, "<xpc: connection: 0x%llx>", (unsigned long long)(uintptr_t)object);
    }
    else if (o->type == XPC_TYPE_ERROR) {
        buffer_appendf(buffer, "<xpc: error: %s>", o->u.error_desc ? o->u.error_desc : "");
    }
    else if (o->type == XPC_TYPE_ARRAY) {
        buffer_appendf(buffer, "<xpc: array: [");
        for (size_t i = 0; i < o->u.array.count; i++) {
            if (i > 0) {
                buffer_appendf(buffer, ", ");
            }
            describe_object(buffer, o->u.array.items[i]);
        }
        buffer_appendf(buffer, "]>");
    }
    else if (o->type == XPC_TYPE_DICTIONARY) {
        buffer_appendf(buffer, "<xpc: dictionary: {");
        for (size_t i = 0; i < o->u.dict.count; i++) {
            buffer_appendf(buffer, "%s%s = ", i > 0 ? ", " : " ", o->u.dict.entries[i].key);
            describe_object(buffer, o->u.dict.entries[i].value);
        }
        buffer_appendf(buffer, "%s}>", o->u.dict.count > 0 ? " " : "");
    }
    else {
        buffer_appendf(buffer, "<xpc: %s>", xpc_type_get_name(o->type));
    }
}

static char *copy_description(xpc_object_t object)
{
    struct xpc_buffer buffer = {0};

    describe_object(&buffer, object);
    if (buffer.data == NULL) {
        return xpc_strdup("");
    }
    return buffer.data;
}

char *xpc_copy_description(xpc_object_t object)
{
    return copy_description(object);
}
