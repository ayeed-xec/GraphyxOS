/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * control_wire.c and the code of libxpc that programs use, each reading what the
 * other wrote.
 */

#include "internal.h"

#include "control_wire.h"

#include <errno.h>
#include <stdio.h>

#define KEYS 12
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failures++;                                                                            \
            printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #cond);                              \
        }                                                                                          \
    } while (0)

static int checks;
static int failures;
static uint32_t seed = 0x74b0dc51u;

static uint32_t next(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static uint64_t wide(void)
{
    return (uint64_t)next() << 32 | next();
}

static void random_text(char *text, size_t size)
{
    size_t length = next() % size;

    for (size_t i = 0; i < length; i++) {
        text[i] = (char)(1 + next() % 255);
    }
    text[length] = '\0';
}

static xpc_object_t random_object(int depth)
{
    char text[40];
    unsigned char bytes[40];
    xpc_object_t made;

    for (size_t i = 0; i < sizeof(bytes); i++) {
        bytes[i] = (unsigned char)next();
    }
    switch (next() % (depth < 10 ? 11 : 9)) {
    case 0:
        return xpc_retain(xpc_object_null());
    case 1:
        return xpc_bool_create(next() & 1);
    case 2:
        return xpc_int64_create((int64_t)wide());
    case 3:
        return xpc_uint64_create(wide());
    case 4:
        return xpc_double_create((double)next() / 7);
    case 5:
        return xpc_date_create((int64_t)wide());
    case 6:
        random_text(text, sizeof(text));
        return xpc_string_create(text);
    case 7:
        return xpc_data_create(bytes, next() % sizeof(bytes));
    case 8:
        return xpc_uuid_create(bytes);
    case 9:
        made = xpc_array_create(NULL, 0);
        for (uint32_t n = next() % 5; n > 0; n--) {
            xpc_object_t item = random_object(depth + 1);

            xpc_array_append_value(made, item);
            xpc_release(item);
        }
        return made;
    default:
        made = xpc_dictionary_create(NULL, NULL, 0);
        for (uint32_t n = next() % 5; n > 0; n--) {
            xpc_object_t item = random_object(depth + 1);

            random_text(text, sizeof(text));
            xpc_dictionary_set_value(made, text, item);
            xpc_release(item);
        }
        return made;
    }
}

/* The value of the key as control_wire.c reads it, against the object. */
static void compare(const struct control_view *view, const char *key, xpc_object_t object)
{
    xpc_type_t type = xpc_get_type(object);
    const unsigned char *bytes = NULL;
    size_t length = 0;
    char text[64];
    int64_t i = 0;
    uint64_t u = 0;
    bool b = false;

    CHECK(control_get_int64(view, key, &i) == (type == XPC_TYPE_INT64 ? 0 : EINVAL));
    CHECK(type != XPC_TYPE_INT64 || i == xpc_int64_get_value(object));
    CHECK(control_get_uint64(view, key, &u) == (type == XPC_TYPE_UINT64 ? 0 : EINVAL));
    CHECK(type != XPC_TYPE_UINT64 || u == xpc_uint64_get_value(object));
    CHECK(control_get_bool(view, key, &b) == (type == XPC_TYPE_BOOL ? 0 : EINVAL));
    CHECK(type != XPC_TYPE_BOOL || b == xpc_bool_get_value(object));
    CHECK(control_get_string(view, key, text, sizeof(text)) ==
          (type == XPC_TYPE_STRING ? 0 : EINVAL));
    CHECK(type != XPC_TYPE_STRING || strcmp(text, xpc_string_get_string_ptr(object)) == 0);
    CHECK(control_get_data(view, key, &bytes, &length) == (type == XPC_TYPE_DATA ? 0 : EINVAL));
    CHECK(type != XPC_TYPE_DATA ||
          (length == xpc_data_get_length(object) &&
           (length == 0 || memcmp(bytes, xpc_data_get_bytes_ptr(object), length) == 0)));
}

/* Requests: libxpc writes. */
static void test_requests(void)
{
    for (int round = 0; round < 5000; round++) {
        xpc_object_t values[KEYS];
        xpc_object_t request = xpc_dictionary_create(NULL, NULL, 0);
        struct xpc_serialized wire;
        struct control_view view;
        uint64_t id = wide();
        size_t count = next() % (KEYS + 1);
        char key[16];
        int64_t none;

        for (size_t i = 0; i < count; i++) {
            (void)snprintf(key, sizeof(key), "key%zu", i);
            values[i] = random_object(2);
            xpc_dictionary_set_value(request, key, values[i]);
        }
        CHECK(xpc_serialize(request, id, XPC_MSG_FLAG_REPLY_EXPECTED, &wire));
        CHECK(control_view_init(&view, wire.data, wire.length) == 0);
        CHECK(view.message_id == id);
        for (size_t i = 0; i < count; i++) {
            (void)snprintf(key, sizeof(key), "key%zu", i);
            compare(&view, key, values[i]);
            xpc_release(values[i]);
        }
        CHECK(control_get_int64(&view, "none", &none) == ENOENT);
        xpc_serialized_dispose(&wire);
        xpc_release(request);
    }
}

static void *memory_alloc(void *ctx, size_t size)
{
    (void)ctx;
    return malloc(size);
}

static void *memory_realloc(void *ctx, void *bytes, size_t size)
{
    (void)ctx;
    return realloc(bytes, size);
}

static void memory_free(void *ctx, void *bytes)
{
    (void)ctx;
    free(bytes);
}

/* The same values into the writer and into an object of libxpc. */
static void write_both(struct control_writer *w, xpc_object_t object, bool dictionary, int depth)
{
    for (uint32_t i = 0, count = next() % 6; i < count; i++) {
        char name[16];
        char text[40];
        const char *key = dictionary ? name : NULL;
        xpc_object_t item;
        uint64_t number = wide();

        (void)snprintf(name, sizeof(name), "key%u", i);
        switch (next() % (depth < CONTROL_DEPTH_MAX ? 6 : 4)) {
        case 0:
            random_text(text, sizeof(text));
            control_put_string(w, key, text);
            item = xpc_string_create(text);
            break;
        case 1:
            control_put_int64(w, key, (int64_t)number);
            item = xpc_int64_create((int64_t)number);
            break;
        case 2:
            control_put_uint64(w, key, number);
            item = xpc_uint64_create(number);
            break;
        case 3:
            control_put_bool(w, key, number & 1);
            item = xpc_bool_create(number & 1);
            break;
        case 4:
            control_open_array(w, key);
            item = xpc_array_create(NULL, 0);
            write_both(w, item, false, depth + 1);
            control_close(w);
            break;
        default:
            control_open_dictionary(w, key);
            item = xpc_dictionary_create(NULL, NULL, 0);
            write_both(w, item, true, depth + 1);
            control_close(w);
            break;
        }
        if (dictionary) {
            xpc_dictionary_set_value(object, name, item);
        }
        else {
            xpc_array_append_value(object, item);
        }
        xpc_release(item);
    }
}

/* Replies: libxpc reads, and would have written the very same bytes. */
static void test_replies(void)
{
    const struct alloc mem = {NULL, memory_alloc, memory_realloc, memory_free};

    for (int round = 0; round < 5000; round++) {
        xpc_object_t want = xpc_dictionary_create(NULL, NULL, 0);
        struct xpc_wire_header header;
        struct xpc_serialized wire;
        struct control_writer w;
        unsigned char *bytes = NULL;
        size_t length = 0;
        uint64_t id = wide();
        xpc_object_t got;

        control_writer_init(&w, &mem);
        write_both(&w, want, true, 1);
        CHECK(control_writer_finish(&w, id, &bytes, &length) == 0);
        CHECK(xpc_serialize(want, id, XPC_MSG_FLAG_REPLY, &wire));
        CHECK(length == wire.length && memcmp(bytes, wire.data, length) == 0);
        memcpy(&header, bytes, sizeof(header));
        CHECK(header.magic == XPC_WIRE_MAGIC && header.version == XPC_WIRE_VERSION &&
              header.flags == XPC_MSG_FLAG_REPLY && header.port_count == 0 &&
              header.message_id == id && header.body_length == length - sizeof(header));
        got = xpc_deserialize(bytes + sizeof(header), header.body_length, NULL, 0);
        CHECK(got != NULL && xpc_equal(got, want));
        xpc_release(got);
        xpc_release(want);
        xpc_serialized_dispose(&wire);
        free(bytes);
    }
}

int main(void)
{
    test_requests();
    test_replies();
    printf("launchd_control: libxpc: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
