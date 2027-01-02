/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * check <seconds> <seed> < cases.bin: each case is a length, the answer in the form print() has,
 * a newline and the list. Then the lists again, mutated until the time is up; the sanitizers
 * judge those.
 */

#include "internal.h"

#include <stdio.h>
#include <time.h>
#include <xpc/private.h>

static void print_bytes(FILE *out, const void *data, size_t length)
{
    const unsigned char *bytes = data;

    for (size_t i = 0; i < length; i++) {
        fprintf(out, "%02x", bytes[i]);
    }
}

static void print(FILE *out, xpc_object_t object)
{
    xpc_type_t type;

    if (object == NULL) {
        fprintf(out, "none");
        return;
    }
    type = xpc_get_type(object);
    if (type == XPC_TYPE_BOOL) {
        fprintf(out, xpc_bool_get_value(object) ? "true" : "false");
    }
    else if (type == XPC_TYPE_INT64) {
        fprintf(out, "i%lld", (long long)xpc_int64_get_value(object));
    }
    else if (type == XPC_TYPE_UINT64) {
        fprintf(out, "i%llu", (unsigned long long)xpc_uint64_get_value(object));
    }
    else if (type == XPC_TYPE_DOUBLE) {
        double value = xpc_double_get_value(object);

        fprintf(out, "r");
        if (value != value) {
            fprintf(out, "nan");
        }
        else {
            uint64_t bits;

            memcpy(&bits, &value, sizeof(bits));
            fprintf(out, "%016llx", (unsigned long long)bits);
        }
    }
    else if (type == XPC_TYPE_DATE) {
        fprintf(out, "t%lld", (long long)xpc_date_get_value(object));
    }
    else if (type == XPC_TYPE_STRING) {
        fprintf(out, "s");
        print_bytes(out, xpc_string_get_string_ptr(object), xpc_string_get_length(object));
    }
    else if (type == XPC_TYPE_DATA) {
        fprintf(out, "d");
        print_bytes(out, xpc_data_get_bytes_ptr(object), xpc_data_get_length(object));
    }
    else if (type == XPC_TYPE_ARRAY) {
        fprintf(out, "[");
        for (size_t i = 0; i < xpc_array_get_count(object); i++) {
            print(out, xpc_array_get_value(object, i));
            fprintf(out, ",");
        }
        fprintf(out, "]");
    }
    else {
        struct _xpc_object_s *dictionary = object;

        fprintf(out, "{");
        for (size_t i = 0; i < dictionary->u.dict.count; i++) {
            const char *key = dictionary->u.dict.entries[i].key;

            print_bytes(out, key, strlen(key));
            fprintf(out, "=");
            print(out, dictionary->u.dict.entries[i].value);
            fprintf(out, ",");
        }
        fprintf(out, "}");
    }
}

struct input {
    unsigned char *bytes;
    size_t length;
    char *answer;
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

static int matches(const struct input *input)
{
    xpc_object_t object = parse(input->bytes, input->length);
    char *got = NULL;
    size_t got_length = 0;
    FILE *out = open_memstream(&got, &got_length);
    int same;

    print(out, object);
    fclose(out);
    xpc_release(object);
    same = strcmp(got, input->answer) == 0;
    if (!same) {
        printf("FAIL: %.150s is not %.150s\n", got, input->answer);
    }
    free(got);
    return same;
}

/* ---- lists that name one object many times ---- */

struct shared {
    unsigned char *bytes;
    size_t used;
    uint32_t offsets[4];
    size_t objects;
};

static void shared_open(struct shared *list, size_t room)
{
    memset(list, 0, sizeof(*list));
    list->bytes = calloc(1, room);
    memcpy(list->bytes, "bplist00", 8);
    list->used = 8;
}

/* The marker of an object with a count in two bytes. */
static void shared_object(struct shared *list, unsigned char kind, size_t count)
{
    list->offsets[list->objects++] = (uint32_t)list->used;
    list->bytes[list->used++] = (unsigned char)(kind << 4 | 0x0f);
    list->bytes[list->used++] = 0x11;
    list->bytes[list->used++] = (unsigned char)(count >> 8);
    list->bytes[list->used++] = (unsigned char)count;
}

static void shared_reference(struct shared *list, unsigned reference)
{
    list->bytes[list->used++] = 0;
    list->bytes[list->used++] = (unsigned char)reference;
}

static void shared_fill(struct shared *list, size_t count)
{
    memset(list->bytes + list->used, 'k', count);
    list->used += count;
}

static xpc_object_t shared_close(struct shared *list)
{
    size_t table = list->used;
    xpc_object_t object;

    for (size_t i = 0; i < list->objects; i++) {
        for (int shift = 24; shift >= 0; shift -= 8) {
            list->bytes[list->used++] = (unsigned char)(list->offsets[i] >> shift);
        }
    }
    list->used += 6;
    list->bytes[list->used++] = 4; /* bytes of an offset */
    list->bytes[list->used++] = 2; /* bytes of a reference */
    list->used += 7;
    list->bytes[list->used++] = (unsigned char)list->objects;
    list->used += 8; /* the top object is the first */
    list->used += 4;
    for (int shift = 24; shift >= 0; shift -= 8) {
        list->bytes[list->used++] = (unsigned char)(table >> shift);
    }
    object = parse(list->bytes, list->used);
    free(list->bytes);
    return object;
}

/* An array of `count` references to one dictionary with one key of `key` bytes. */
static xpc_object_t shared_keys(size_t count, size_t key)
{
    struct shared list;

    shared_open(&list, 2 * count + key + 256);
    shared_object(&list, 0xa, count);
    for (size_t i = 0; i < count; i++) {
        shared_reference(&list, 1);
    }
    shared_object(&list, 0xd, 1);
    shared_reference(&list, 2);
    shared_reference(&list, 3);
    shared_object(&list, 0x5, key);
    shared_fill(&list, key);
    list.offsets[list.objects++] = (uint32_t)list.used;
    list.bytes[list.used++] = 0x09;
    return shared_close(&list);
}

/*
 * What a list names many times is made once, and the keys of all its dictionaries together
 * are held to a multiple of its size: a list does not grow to far more than it was.
 */
static size_t test_shared(void)
{
    struct shared list;
    xpc_object_t object;
    size_t failed = 0;

    for (unsigned char kind = 0x4; kind <= 0x5; kind++) {
        shared_open(&list, 16384);
        shared_object(&list, 0xa, 2000);
        for (size_t i = 0; i < 2000; i++) {
            shared_reference(&list, 1);
        }
        shared_object(&list, kind, 4000);
        shared_fill(&list, 4000);
        object = shared_close(&list);
        if (object == NULL || xpc_array_get_count(object) != 2000 ||
            xpc_array_get_value(object, 0) != xpc_array_get_value(object, 1999)) {
            printf("FAIL: an object of kind %u that is named 2000 times is made anew\n", kind);
            failed++;
        }
        xpc_release(object);
    }
    object = shared_keys(100, 10);
    if (object == NULL || xpc_array_get_count(object) != 100) {
        printf("FAIL: 100 dictionaries with one short key\n");
        failed++;
    }
    xpc_release(object);
    object = shared_keys(3000, 20000);
    if (object != NULL) {
        printf("FAIL: 3000 copies of a key of 20000 bytes from a list of 26 KB\n");
        failed++;
    }
    xpc_release(object);
    return failed;
}

int main(int argc, char **argv)
{
    static struct input inputs[4096];
    size_t count = 0;
    size_t failed = 0;
    size_t length;

    if (argc != 3) {
        return 2;
    }
    while (count < 4096 && scanf("%zu", &length) == 1 && getchar() == ' ') {
        struct input *input = &inputs[count];
        size_t room = 0;
        ssize_t answer = getline(&input->answer, &room, stdin);

        input->bytes = malloc(length != 0 ? length : 1);
        input->length = length;
        if (answer < 1 || fread(input->bytes, 1, length, stdin) != length) {
            return 2;
        }
        input->answer[answer - 1] = 0;
        count++;
    }
    if (count < 900 || !feof(stdin)) {
        printf("FAIL: cases.bin ends after %zu cases\n", count);
        return 1;
    }
    for (size_t i = 0; i < count; i++) {
        failed += !matches(&inputs[i]);
    }
    failed += test_shared();
    fuzz(inputs, count, atof(argv[1]), strtoull(argv[2], NULL, 10));
    for (size_t i = 0; i < count; i++) {
        free(inputs[i].bytes);
        free(inputs[i].answer);
    }
    printf("libxpc_plist: %zu passed, %zu failed\n", count - failed, failed);
    return failed != 0;
}
