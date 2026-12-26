/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * check print: reads property lists from standard input, each after its length
 * in decimal and a newline, and prints each as one line that cases.py compares.
 * check fuzz <seconds> <seed>: the same input, mutated until the time is up;
 * the sanitizers judge.
 */

#include "internal.h"

#include <stdio.h>
#include <time.h>
#include <xpc/private.h>

static void print_bytes(const void *data, size_t length)
{
    const unsigned char *bytes = data;

    for (size_t i = 0; i < length; i++) {
        printf("%02x", bytes[i]);
    }
}

static void print(xpc_object_t object)
{
    xpc_type_t type;

    if (object == NULL) {
        printf("none");
        return;
    }
    type = xpc_get_type(object);
    if (type == XPC_TYPE_BOOL) {
        printf(xpc_bool_get_value(object) ? "true" : "false");
    }
    else if (type == XPC_TYPE_INT64) {
        printf("i%lld", (long long)xpc_int64_get_value(object));
    }
    else if (type == XPC_TYPE_UINT64) {
        printf("i%llu", (unsigned long long)xpc_uint64_get_value(object));
    }
    else if (type == XPC_TYPE_DOUBLE) {
        double value = xpc_double_get_value(object);

        printf("r");
        if (value != value) {
            printf("nan");
        }
        else {
            uint64_t bits;

            memcpy(&bits, &value, sizeof(bits));
            printf("%016llx", (unsigned long long)bits);
        }
    }
    else if (type == XPC_TYPE_DATE) {
        printf("t%lld", (long long)xpc_date_get_value(object));
    }
    else if (type == XPC_TYPE_STRING) {
        printf("s");
        print_bytes(xpc_string_get_string_ptr(object), xpc_string_get_length(object));
    }
    else if (type == XPC_TYPE_DATA) {
        printf("d");
        print_bytes(xpc_data_get_bytes_ptr(object), xpc_data_get_length(object));
    }
    else if (type == XPC_TYPE_ARRAY) {
        printf("[");
        for (size_t i = 0; i < xpc_array_get_count(object); i++) {
            print(xpc_array_get_value(object, i));
            printf(",");
        }
        printf("]");
    }
    else {
        struct _xpc_object_s *dictionary = object;

        printf("{");
        for (size_t i = 0; i < dictionary->u.dict.count; i++) {
            const char *key = dictionary->u.dict.entries[i].key;

            print_bytes(key, strlen(key));
            printf("=");
            print(dictionary->u.dict.entries[i].value);
            printf(",");
        }
        printf("}");
    }
}

struct input {
    unsigned char *bytes;
    size_t length;
};

/* In a block of its own exact size, so that a read past the end is seen. */
static xpc_object_t parse(const unsigned char *bytes, size_t length)
{
    unsigned char *copy = malloc(length != 0 ? length : 1);
    xpc_object_t object;

    if (length != 0) {
        memcpy(copy, bytes, length);
    }
    object = xpc_create_from_plist(copy, length);
    free(copy);
    return object;
}

static uint64_t next_random(uint64_t *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return *state;
}

static double seconds(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

static void fuzz(const struct input *inputs, size_t count, double limit, uint64_t seed)
{
    static const char *const words[] = {"<dict>",   "</dict>", "<key>", "<array>",
                                        "</array>", "<!--",    "-->",   "&#x",
                                        ";",        "<data>",  "]]>",   "<![CDATA["};
    double end = seconds() + limit;
    uint64_t state = seed * 0x9e3779b97f4a7c15ull | 1;
    unsigned long runs = 0;
    unsigned long accepted = 0;

    for (; seconds() < end; runs++) {
        const struct input *input = &inputs[next_random(&state) % count];
        size_t length = input->length;
        unsigned char *bytes = malloc(length + 64);
        xpc_object_t object;

        memcpy(bytes, input->bytes, length);
        for (uint64_t changes = 1 + next_random(&state) % 6; changes != 0 && length > 40;
             changes--) {
            size_t at = next_random(&state) % length;
            const char *word;

            /* A binary list's meaning is in its last 32 bytes. */
            if (next_random(&state) % 4 == 0) {
                at = length - 1 - next_random(&state) % 32;
            }
            switch (next_random(&state) % 5) {
            case 0:
                bytes[at] ^= (unsigned char)(1u << next_random(&state) % 8);
                break;
            case 1:
                bytes[at] = (unsigned char)next_random(&state);
                break;
            case 2:
                length = at + 1;
                break;
            case 3:
                memmove(bytes + at, bytes + at + 1, length - at - 1);
                length--;
                break;
            default:
                word = words[next_random(&state) % (sizeof(words) / sizeof(words[0]))];
                if (at + strlen(word) < length) {
                    memcpy(bytes + at, word, strlen(word));
                }
                break;
            }
        }
        object = parse(bytes, length);
        accepted += object != NULL;
        xpc_release(object);
        free(bytes);
    }
    fprintf(stderr, "libxpc_plist: fuzzed %lu lists, %lu of them still lists\n", runs, accepted);
    if (runs < 1000 || accepted == 0 || accepted == runs) {
        exit(1);
    }
}

int main(int argc, char **argv)
{
    struct input *inputs = calloc(200000, sizeof(*inputs));
    size_t count = 0;
    size_t length;

    while (count < 200000 && scanf("%zu", &length) == 1 && getchar() == '\n') {
        inputs[count].bytes = malloc(length != 0 ? length : 1);
        inputs[count].length = length;
        if (fread(inputs[count].bytes, 1, length, stdin) != length) {
            return 2;
        }
        count++;
    }
    if (argc == 4 && strcmp(argv[1], "fuzz") == 0 && count != 0) {
        fuzz(inputs, count, atof(argv[2]), strtoull(argv[3], NULL, 10));
    }
    for (size_t i = 0; i < count; i++) {
        if (argc == 2) {
            xpc_object_t object = parse(inputs[i].bytes, inputs[i].length);

            print(object);
            printf("\n");
            xpc_release(object);
        }
        free(inputs[i].bytes);
    }
    free(inputs);
    return 0;
}
