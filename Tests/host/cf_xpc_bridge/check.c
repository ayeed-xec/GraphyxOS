// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Messages with a known answer. With a directory as its argument it writes them there, for the
// fuzzer to begin with.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "MessageShape.h"
#include "internal.h"
#include "model.h"
#include "power_keys.h"
#include "read.h"

static int checks, failures, written;
static const char *directory;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            fprintf(stderr, "check.c:%d: %s\n", __LINE__, #condition);                             \
        }                                                                                          \
    } while (0)

// The object after a trip through the bytes of a message. Takes the object.
static CFTypeRef trip(xpc_object_t object)
{
    struct xpc_serialized bytes = {0};
    CFTypeRef result = NULL;

    CHECK(xpc_serialize(object, 1, 0, &bytes));
    // The header that says whose message it is is checked before the body is read.
    if (bytes.length > sizeof(struct xpc_wire_header)) {
        const uint8_t *body = bytes.data + sizeof(struct xpc_wire_header);
        const size_t size = bytes.length - sizeof(struct xpc_wire_header);
        char path[4096];
        FILE *file;

        result = read_message(body, size);
        snprintf(path, sizeof(path), "%s/%d", directory != NULL ? directory : "", written++);
        file = directory != NULL ? fopen(path, "wb") : NULL;
        if (file != NULL) {
            fwrite(body, 1, size, file);
            fclose(file);
        }
    }
    xpc_serialized_dispose(&bytes);
    xpc_release(object);
    return result;
}

static xpc_object_t with(const char *key, xpc_object_t value)
{
    xpc_object_t dictionary = xpc_dictionary_create(NULL, NULL, 0);

    xpc_dictionary_set_value(dictionary, key, value);
    xpc_release(value);
    return dictionary;
}

static xpc_object_t list_of(xpc_object_t value)
{
    xpc_object_t list = xpc_array_create(NULL, 0);

    xpc_array_append_value(list, value);
    xpc_release(value);
    return list;
}

// Whether that one is a message of an assertion, a list of them, a power source, an event.
static void shape(xpc_object_t object, bool assertion, bool list, bool source, bool event)
{
    CFTypeRef is = trip(object);

    CHECK(is != NULL);
    if (is == NULL)
        return;
    CHECK(is_assertion(is) == assertion);
    CHECK(is_list_of_assertions(is) == list);
    CHECK(is_power_source(is) == source);
    CHECK(is_power_event(is) == event);
    CFRelease(is);
}

static void shapes(void)
{
    shape(with("unknown", xpc_int64_create(1)), true, false, true, true);
    shape(with("AssertName", xpc_string_create("a name")), true, false, true, true);
    shape(with("AssertName", xpc_int64_create(1)), false, false, true, true);
    shape(with("AssertLevel", xpc_string_create("on")), false, false, true, true);
    shape(with("AssertStartWhen", xpc_date_create(1)), true, false, true, true);
    shape(with("AssertStartWhen", xpc_null_create()), false, false, true, true);
    shape(list_of(with("Action", xpc_string_create("Created"))), false, true, false, false);
    shape(list_of(with("Action", xpc_bool_create(true))), false, false, false, false);
    shape(list_of(xpc_int64_create(7)), false, false, false, false);
    shape(with("Current Capacity", xpc_string_create("full")), true, false, false, true);
    shape(with("Is Charging", xpc_int64_create(1)), true, false, false, true);
    shape(with("time", xpc_date_create(1)), true, false, true, true);
    shape(with("time", xpc_string_create("soon")), true, false, true, false);
    shape(xpc_string_create("no dictionary"), false, false, false, false);
}

static void values(void)
{
    const uint8_t bytes[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    const char broken[] = {'a', (char)0xff, 0};
    CFSInt128Struct wide = {0, 0};
    double real = 0;
    CFTypeRef is;
    xpc_object_t deep = xpc_array_create(NULL, 0);

    is = trip(xpc_uint64_create(UINT64_MAX));
    CHECK(is != NULL && CFNumberGetValue(is, kCFNumberSInt128Type, &wide));
    CHECK(wide.high == 0 && wide.low == UINT64_MAX);
    CFRelease(is);
    is = trip(xpc_int64_create(INT64_MIN));
    CHECK(is != NULL && CFNumberGetValue(is, kCFNumberSInt128Type, &wide));
    CHECK(wide.high == -1 && wide.low == (uint64_t)INT64_MIN);
    CFRelease(is);
    is = trip(xpc_double_create(0.5));
    CHECK(is != NULL && CFNumberGetValue(is, kCFNumberDoubleType, &real) && real == 0.5);
    CFRelease(is);
    is = trip(xpc_data_create(bytes, sizeof(bytes)));
    CHECK(is != NULL && CFDataGetLength(is) == sizeof(bytes));
    CFRelease(is);
    is = trip(xpc_uuid_create(bytes));
    CHECK(is != NULL && CFUUIDGetUUIDBytes(is).byte[15] == 16);
    CFRelease(is);
    is = trip(xpc_null_create());
    CHECK(is == kCFNull);
    // A string that is not UTF-8, as a value and as a key, and lists without end.
    CHECK(trip(list_of(xpc_string_create(broken))) == NULL);
    CHECK(trip(with(broken, xpc_bool_create(true))) == NULL);
    for (int i = 0; i < 60; i++)
        deep = list_of(deep);
    is = trip(deep);
    CHECK(is != NULL);
    if (is != NULL)
        CFRelease(is);
}

int main(int argc, char **argv)
{
    directory = argc > 1 ? argv[1] : NULL;
    task_enter(task_create(100, 501, 20));
    shapes();
    values();
    CHECK(cf_alive == 0);
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
