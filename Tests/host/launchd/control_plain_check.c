/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The plain values of control_wire.c: what launchd keeps and hands on without reading it.
 * What is accepted is held against a second reader, written the plain way with recursion, and
 * what is written against bytes made beside it.
 */

#include "check.h"
#include "control_wire.h"
#include "fake_platform.h"
#include "message.h"
#include "platform.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define ROOM 16384u
#define FUZZ_ROUNDS 24000

enum {
    T_NULL = 0,
    T_BOOL = 1,
    T_INT64 = 2,
    T_UINT64 = 3,
    T_DOUBLE = 4,
    T_DATE = 5,
    T_STRING = 6,
    T_DATA = 7,
    T_UUID = 8,
    T_ARRAY = 9,
    T_DICTIONARY = 10,
    T_ENDPOINT = 11,
    T_ERROR = 12,
};

/* ---- bytes made by hand ---- */

struct bytes {
    unsigned char at[ROOM];
    size_t length;
};

static void put(struct bytes *b, const void *bytes, size_t length)
{
    if (length > ROOM - b->length) {
        abort();
    }
    if (length != 0) {
        memcpy(b->at + b->length, bytes, length);
    }
    b->length += length;
}

static void put_byte(struct bytes *b, unsigned value)
{
    unsigned char byte = (unsigned char)value;

    put(b, &byte, 1);
}

static void put_number(struct bytes *b, uint64_t value, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        put_byte(b, (unsigned)(value >> (8 * i)) & 0xff);
    }
}

static void put_counted(struct bytes *b, const void *bytes, size_t length)
{
    put_number(b, length, 4);
    put(b, bytes, length);
}

static void put_key(struct bytes *b, const char *key)
{
    put_counted(b, key, strlen(key));
}

/* A dictionary or an array of count values, which follow. */
static void put_open(struct bytes *b, unsigned tag, size_t count)
{
    put_byte(b, tag);
    put_number(b, count, 4);
}

static void put_string(struct bytes *b, const char *text)
{
    put_byte(b, T_STRING);
    put_counted(b, text, strlen(text));
}

/* {"k": ...}: a dictionary with levels - 1 containers of the kind inside one another. */
static void put_nested(struct bytes *b, unsigned levels, unsigned tag)
{
    put_open(b, T_DICTIONARY, 1);
    put_key(b, "k");
    for (unsigned i = 1; i < levels; i++) {
        put_open(b, tag, 1);
        if (tag == T_DICTIONARY) {
            put_key(b, "k");
        }
    }
    put_byte(b, T_NULL);
}

/* ---- the second reader ---- */

struct second {
    const unsigned char *at;
    const unsigned char *end;
    size_t values;
};

static bool second_skip(struct second *s, size_t length)
{
    if ((size_t)(s->end - s->at) < length) {
        return false;
    }
    s->at += length;
    return true;
}

static bool second_counted(struct second *s, bool text)
{
    const unsigned char *start;
    size_t length;

    if (s->end - s->at < 4) {
        return false;
    }
    length = s->at[0] | (size_t)s->at[1] << 8 | (size_t)s->at[2] << 16 | (size_t)s->at[3] << 24;
    s->at += 4;
    start = s->at;
    if (!second_skip(s, length)) {
        return false;
    }
    return !text || length == 0 || memchr(start, 0, length) == NULL;
}

/* levels: how many containers this value may be deep. */
static bool second_value(struct second *s, unsigned levels)
{
    const unsigned char **keys;
    bool good = true;
    size_t count;
    unsigned tag;

    if (s->at == s->end) {
        return false;
    }
    tag = *s->at++;
    switch (tag) {
    case T_NULL:
        return true;
    case T_BOOL:
        return second_skip(s, 1) && s->at[-1] <= 1;
    case T_INT64:
    case T_UINT64:
    case T_DOUBLE:
    case T_DATE:
        return second_skip(s, 8);
    case T_UUID:
        return second_skip(s, 16);
    case T_STRING:
        return second_counted(s, true);
    case T_DATA:
        return second_counted(s, false);
    case T_ARRAY:
    case T_DICTIONARY:
        if (levels == 0 || s->end - s->at < 4) {
            return false;
        }
        count = s->at[0] | (size_t)s->at[1] << 8 | (size_t)s->at[2] << 16 | (size_t)s->at[3] << 24;
        s->at += 4;
        /* The same bound as the first reader has: no count that the bytes cannot hold. */
        if (count > (size_t)(s->end - s->at) / (tag == T_ARRAY ? 1 : 5)) {
            return false;
        }
        s->values += count;
        if (s->values > CONTROL_VALUES_MAX) {
            return false;
        }
        keys = calloc(count != 0 ? count : 1, sizeof(*keys));
        if (keys == NULL) {
            abort();
        }
        for (size_t i = 0; i < count && good; i++) {
            keys[i] = s->at;
            good = (tag != T_DICTIONARY || second_counted(s, true)) && second_value(s, levels - 1);
            /* No key twice in one dictionary: each is compared with all before it. */
            for (size_t k = 0; good && tag == T_DICTIONARY && k < i; k++) {
                size_t size = 4 + (keys[i][0] | (size_t)keys[i][1] << 8 | (size_t)keys[i][2] << 16 |
                                   (size_t)keys[i][3] << 24);

                good = memcmp(keys[k], keys[i], 4) != 0 || memcmp(keys[k], keys[i], size) != 0;
            }
        }
        free(keys);
        return good;
    default:
        return false;
    }
}

static int second_check(const unsigned char *bytes, size_t length, unsigned depth, size_t cap)
{
    struct second s = {bytes, bytes + length, 0};

    if (length == 0) {
        return EINVAL;
    }
    if (length > cap) {
        return E2BIG;
    }
    if (depth > CONTROL_DEPTH_MAX - 1) {
        depth = CONTROL_DEPTH_MAX - 1;
    }
    return bytes[0] == T_DICTIONARY && second_value(&s, depth) && s.at == s.end ? 0 : EINVAL;
}

/* The check on a copy of exactly this size, so that one byte too far is seen. */
static int check_copy(const unsigned char *bytes, size_t length, unsigned depth, size_t cap)
{
    unsigned char *copy = malloc(length != 0 ? length : 1);
    int error;

    if (copy == NULL) {
        abort();
    }
    if (length != 0) {
        memcpy(copy, bytes, length);
    }
    error = control_check_plain(copy, length, depth, cap);
    free(copy);
    return error;
}

static int check(const struct bytes *b, unsigned depth, size_t cap)
{
    int error = check_copy(b->at, b->length, depth, cap);

    CHECK_INT(error, second_check(b->at, b->length, depth, cap));
    return error;
}

/* ---- alone ---- */

static void put_every_type(struct bytes *b)
{
    static const unsigned char uuid[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

    put_open(b, T_DICTIONARY, 11);
    put_key(b, "null");
    put_byte(b, T_NULL);
    put_key(b, "bool");
    put_byte(b, T_BOOL);
    put_byte(b, 1);
    put_key(b, "int");
    put_byte(b, T_INT64);
    put_number(b, (uint64_t)-5, 8);
    put_key(b, "uint");
    put_byte(b, T_UINT64);
    put_number(b, UINT64_MAX, 8);
    put_key(b, "double");
    put_byte(b, T_DOUBLE);
    put_number(b, 0x400c000000000000ull, 8);
    put_key(b, "date");
    put_byte(b, T_DATE);
    put_number(b, 1, 8);
    put_key(b, "string");
    put_string(b, "text");
    put_key(b, "data");
    put_byte(b, T_DATA);
    put_counted(b, "\0\1\2", 3);
    put_key(b, "uuid");
    put_byte(b, T_UUID);
    put(b, uuid, sizeof(uuid));
    put_key(b, "array");
    put_open(b, T_ARRAY, 2);
    put_byte(b, T_NULL);
    put_string(b, "in");
    put_key(b, "");
    put_open(b, T_DICTIONARY, 0);
}

static void test_types(void)
{
    static struct bytes b;

    b.length = 0;
    put_every_type(&b);
    CHECK_INT(check(&b, 8, 4096), 0);
    CHECK_INT(check(&b, 2, 4096), 0);
    CHECK_INT(check(&b, 1, 4096), EINVAL);
    CHECK_INT(check(&b, 0, 4096), EINVAL);
    /* The length, at the limit and one over it. */
    CHECK_INT(check(&b, 8, b.length), 0);
    CHECK_INT(check(&b, 8, b.length - 1), E2BIG);
    CHECK_INT(check(&b, 8, 0), E2BIG);
    CHECK_INT(control_check_plain(NULL, 0, 8, 4096), EINVAL);
    CHECK_INT(control_check_plain(b.at, 0, 8, 4096), EINVAL);
    /* One byte more or less is no value. */
    b.length--;
    CHECK_INT(check(&b, 8, 4096), EINVAL);
    b.length += 2;
    CHECK_INT(check(&b, 8, 4096), EINVAL);

    b.length = 0;
    put_open(&b, T_DICTIONARY, 0);
    CHECK_INT(check(&b, 1, 5), 0);
    CHECK_INT(check(&b, 1, 4), E2BIG);
}

/* One value in a dictionary, with the bytes that follow its tag. */
static int check_one(unsigned tag, const void *rest, size_t length)
{
    static struct bytes b;

    b.length = 0;
    put_open(&b, T_DICTIONARY, 1);
    put_key(&b, "k");
    put_byte(&b, tag);
    put(&b, rest, length);
    return check(&b, 8, 4096);
}

static void test_refused(void)
{
    static struct bytes b;

    /* What is no dictionary. */
    b.length = 0;
    put_open(&b, T_ARRAY, 0);
    CHECK_INT(check(&b, 8, 4096), EINVAL);
    b.length = 0;
    put_string(&b, "text");
    CHECK_INT(check(&b, 8, 4096), EINVAL);
    b.length = 0;
    put_byte(&b, T_NULL);
    CHECK_INT(check(&b, 8, 4096), EINVAL);

    /* What launchd must not keep: a port, and all it does not know. */
    CHECK_INT(check_one(T_NULL, "", 0), 0);
    CHECK_INT(check_one(T_ENDPOINT, "\0\0\0\0", 4), EINVAL);
    CHECK_INT(check_one(T_ERROR, "\1\0\0\0e", 5), EINVAL);
    CHECK_INT(check_one(T_STRING, "\1\0\0\0e", 5), 0);
    for (unsigned tag = T_ERROR + 1; tag < 256; tag++) {
        CHECK_INT(check_one(tag, "\0\0\0\0\0\0\0\0", 8), EINVAL);
    }
    CHECK_INT(check_one(T_BOOL, "\2", 1), EINVAL);
    CHECK_INT(check_one(T_STRING, "\2\0\0\0a\0", 6), EINVAL);
    CHECK_INT(check_one(T_DATA, "\2\0\0\0a\0", 6), 0);
    CHECK_INT(check_one(T_STRING, "\3\0\0\0ab", 6), EINVAL);
    CHECK_INT(check_one(T_ARRAY, "\1\0\0\0", 4), EINVAL);
    CHECK_INT(check_one(T_ARRAY, "\377\377\377\377", 4), EINVAL);
    CHECK_INT(check_one(T_UUID, "0123456789abcde", 15), EINVAL);

    /* A key with a NUL. */
    b.length = 0;
    put_open(&b, T_DICTIONARY, 1);
    put_counted(&b, "a\0b", 3);
    put_byte(&b, T_NULL);
    CHECK_INT(check(&b, 8, 4096), EINVAL);

    /* An error deep inside. */
    b.length = 0;
    put_open(&b, T_DICTIONARY, 1);
    put_key(&b, "a");
    put_open(&b, T_ARRAY, 2);
    put_byte(&b, T_NULL);
    put_open(&b, T_DICTIONARY, 1);
    put_key(&b, "b");
    put_byte(&b, T_ERROR);
    put_counted(&b, "e", 1);
    CHECK_INT(check(&b, 8, 4096), EINVAL);
    b.at[b.length - 6] = T_STRING;
    CHECK_INT(check(&b, 8, 4096), 0);
}

static void request_with(struct message *m, const char *key, const unsigned char *bytes,
                         size_t length);

/* No key twice in one dictionary, however deep it is; the same key in two is two keys. */
static void test_keys_twice(void)
{
    static struct bytes b;
    char key[16];

    b.length = 0;
    put_open(&b, T_DICTIONARY, 2);
    put_key(&b, "a");
    put_byte(&b, T_NULL);
    put_key(&b, "a");
    put_byte(&b, T_NULL);
    CHECK_INT(check(&b, 8, 4096), EINVAL);
    /* One is the start of the other, or as long as it. */
    b.length = 0;
    put_open(&b, T_DICTIONARY, 4);
    put_key(&b, "a");
    put_byte(&b, T_NULL);
    put_key(&b, "ab");
    put_byte(&b, T_NULL);
    put_key(&b, "ac");
    put_byte(&b, T_NULL);
    put_key(&b, "");
    put_byte(&b, T_NULL);
    CHECK_INT(check(&b, 8, 4096), 0);
    /* In a dictionary of an array of the dictionary. */
    for (int twice = 0; twice < 2; twice++) {
        b.length = 0;
        put_open(&b, T_DICTIONARY, 2);
        put_key(&b, "k");
        put_open(&b, T_ARRAY, 2);
        put_open(&b, T_DICTIONARY, 2);
        put_key(&b, "k");
        put_byte(&b, T_NULL);
        put_key(&b, twice ? "k" : "x");
        put_open(&b, T_DICTIONARY, 1);
        put_key(&b, "k");
        put_byte(&b, T_NULL);
        put_open(&b, T_DICTIONARY, 1);
        put_key(&b, "k");
        put_byte(&b, T_NULL);
        put_key(&b, "x");
        put_byte(&b, T_NULL);
        CHECK_INT(check(&b, 8, 4096), twice ? EINVAL : 0);
    }
    /* As many keys as 4096 bytes hold, and the last one is one of them or is not. */
    for (int twice = 0; twice < 2; twice++) {
        b.length = 0;
        put_open(&b, T_DICTIONARY, 511);
        for (int i = 0; i < 511; i++) {
            snprintf(key, sizeof(key), "%03d", i == 510 && twice ? 7 : i);
            put_key(&b, key);
            put_byte(&b, T_NULL);
        }
        CHECK(b.length <= 4096);
        CHECK_INT(check(&b, 8, 4096), twice ? EINVAL : 0);
    }
    /* In a request it is the same. */
    {
        struct control_view view;
        const unsigned char *bytes;
        struct message m;
        size_t length;

        message_init(&m);
        b.length = 0;
        put_open(&b, T_DICTIONARY, 1);
        put_key(&b, "in");
        put_open(&b, T_DICTIONARY, 2);
        put_key(&b, "same");
        put_byte(&b, T_NULL);
        put_key(&b, "same");
        put_byte(&b, T_NULL);
        request_with(&m, "descriptor", b.at, b.length);
        CHECK_INT(control_view_init(&view, m.bytes, m.length), 0);
        CHECK_INT(control_get_plain(&view, "descriptor", 8, 4096, &bytes, &length), EINVAL);
        message_free(&m);
    }
}

static void test_depth(void)
{
    static struct bytes b;

    for (unsigned tag = T_ARRAY; tag <= T_DICTIONARY; tag++) {
        for (unsigned levels = 1; levels <= CONTROL_DEPTH_MAX + 2; levels++) {
            b.length = 0;
            put_nested(&b, levels, tag);
            /* At the limit and one over it. */
            CHECK_INT(check(&b, levels, 4096), levels < CONTROL_DEPTH_MAX ? 0 : EINVAL);
            CHECK_INT(check(&b, levels - 1, 4096), EINVAL);
            CHECK_INT(check(&b, 8, 4096), levels <= 8 ? 0 : EINVAL);
            CHECK_INT(check(&b, 1000, 4096), levels < CONTROL_DEPTH_MAX ? 0 : EINVAL);
        }
    }
    /* More values than a message may have, in little room. */
    b.length = 0;
    put_open(&b, T_DICTIONARY, 1);
    put_key(&b, "k");
    put_open(&b, T_ARRAY, CONTROL_VALUES_MAX - 1);
    for (unsigned i = 0; i < CONTROL_VALUES_MAX - 1; i++) {
        put_byte(&b, T_NULL);
    }
    CHECK_INT(check(&b, 8, ROOM), 0);
    b.length = 0;
    put_open(&b, T_DICTIONARY, 1);
    put_key(&b, "k");
    put_open(&b, T_ARRAY, CONTROL_VALUES_MAX);
    for (unsigned i = 0; i < CONTROL_VALUES_MAX; i++) {
        put_byte(&b, T_NULL);
    }
    CHECK_INT(check(&b, 8, ROOM), EINVAL);
}

/* ---- in a request, and back into a reply ---- */

/* A request {"before": 1, key: the bytes, "after": "x"}. */
static void request_with(struct message *m, const char *key, const unsigned char *bytes,
                         size_t length)
{
    message_begin(m, 7);
    message_add(m, "before", "u", (uint64_t)1, NULL);
    message_u32(m, (uint32_t)strlen(key));
    message_raw(m, key, strlen(key));
    message_raw(m, bytes, length);
    message_set_u32(m, 25, 2);
    message_seal(m);
    message_add(m, "after", "s", "x", NULL);
}

/* A reply is a request again when its flags say so. */
static int view_reply(struct control_view *view, unsigned char *reply, size_t length)
{
    reply[6] = 1;
    return control_view_init(view, reply, length);
}

static void test_in_request(void)
{
    static struct bytes b;
    struct control_view view;
    const unsigned char *bytes = NULL;
    size_t length = 0;
    struct message m;

    message_init(&m);
    b.length = 0;
    put_every_type(&b);
    request_with(&m, "descriptor", b.at, b.length);
    CHECK_INT(control_view_init(&view, m.bytes, m.length), 0);
    CHECK_INT(control_get_plain(&view, "descriptor", 8, 4096, &bytes, &length), 0);
    CHECK_INT(length, b.length);
    /* Its own bytes inside the caller's. */
    CHECK(bytes > m.bytes && bytes + length < m.bytes + m.length);
    CHECK(length == b.length && memcmp(bytes, b.at, length) == 0);
    bytes = NULL;
    CHECK_INT(control_get_plain(&view, "descriptor", 8, b.length, &bytes, &length), 0);
    CHECK_INT(control_get_plain(&view, "descriptor", 8, b.length - 1, &bytes, &length), E2BIG);
    CHECK_INT(control_get_plain(&view, "descriptor", 1, 4096, &bytes, &length), EINVAL);
    CHECK_INT(control_get_plain(&view, "payload", 8, 4096, &bytes, &length), ENOENT);
    CHECK_INT(control_get_plain(&view, "before", 8, 4096, &bytes, &length), EINVAL);
    CHECK_INT(control_get_plain(&view, "after", 8, 4096, &bytes, &length), EINVAL);

    /* An error is a value of a request, and not of what launchd keeps. */
    b.length = 0;
    put_open(&b, T_DICTIONARY, 1);
    put_key(&b, "k");
    put_byte(&b, T_ERROR);
    put_counted(&b, "e", 1);
    request_with(&m, "descriptor", b.at, b.length);
    CHECK_INT(control_view_init(&view, m.bytes, m.length), 0);
    CHECK_INT(control_get_plain(&view, "descriptor", 8, 4096, &bytes, &length), EINVAL);

    /* The depth, at the limit and one over it. */
    for (unsigned levels = 7; levels <= 10; levels++) {
        b.length = 0;
        put_nested(&b, levels, T_ARRAY);
        request_with(&m, "d", b.at, b.length);
        CHECK_INT(control_view_init(&view, m.bytes, m.length), 0);
        CHECK_INT(control_get_plain(&view, "d", 8, 4096, &bytes, &length),
                  levels <= 8 ? 0 : EINVAL);
    }
    /* An array is no dictionary. */
    b.length = 0;
    put_open(&b, T_ARRAY, 0);
    request_with(&m, "d", b.at, b.length);
    CHECK_INT(control_view_init(&view, m.bytes, m.length), 0);
    CHECK_INT(control_get_plain(&view, "d", 8, 4096, &bytes, &length), EINVAL);
    message_free(&m);
}

/* Puts the bytes into a reply, twice, and reads them again. 0 when they are the same. */
static int round_trip(const struct alloc *mem, const unsigned char *bytes, size_t length,
                      unsigned depth)
{
    struct control_writer w;
    struct control_view view;
    unsigned char *reply = NULL;
    const unsigned char *again = NULL;
    size_t reply_length = 0;
    size_t again_length = 0;
    int error;

    control_writer_init(&w, mem);
    control_put_uint64(&w, "before", 1);
    control_put_plain(&w, "plain", bytes, length);
    control_open_array(&w, "list");
    control_open_dictionary(&w, NULL);
    control_put_plain(&w, "inner", bytes, length);
    control_close(&w);
    control_close(&w);
    control_put_string(&w, "after", "x");
    error = control_writer_finish(&w, 9, &reply, &reply_length);
    if (error != 0) {
        return error;
    }
    error = view_reply(&view, reply, reply_length);
    if (error == 0) {
        error = control_get_plain(&view, "plain", depth, length, &again, &again_length);
    }
    if (error == 0 && (again_length != length || memcmp(again, bytes, length) != 0)) {
        error = EILSEQ;
    }
    mem->free(mem->ctx, reply);
    return error;
}

static void test_in_reply(void)
{
    static struct bytes b;
    struct fake_platform f;
    struct control_writer w;
    unsigned char *reply = NULL;
    size_t length = 0;
    struct alloc mem;
    char *text;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    b.length = 0;
    put_every_type(&b);
    CHECK_INT(round_trip(&mem, b.at, b.length, 8), 0);
    CHECK_INT(f.live, 0);

    /* What the client reads. */
    b.length = 0;
    put_open(&b, T_DICTIONARY, 2);
    put_key(&b, "n");
    put_byte(&b, T_UINT64);
    put_number(&b, 5, 8);
    put_key(&b, "s");
    put_string(&b, "t");
    control_writer_init(&w, &mem);
    control_put_plain(&w, "payload", b.at, b.length);
    control_put_bool(&w, "last", true);
    CHECK_INT(control_writer_finish(&w, 3, &reply, &length), 0);
    text = reply_text(reply, length, 3);
    CHECK(text != NULL && strcmp(text, "{payload:{n:5u s:\"t\"} last:true}") == 0);
    free(text);
    mem.free(mem.ctx, reply);

    /* What is no dictionary is not written, and the writer says so. */
    control_writer_init(&w, &mem);
    control_put_plain(&w, "payload", b.at, 4);
    CHECK_INT(control_writer_finish(&w, 3, &reply, &length), EINVAL);
    control_writer_init(&w, &mem);
    control_put_plain(&w, "payload", NULL, 0);
    CHECK_INT(control_writer_finish(&w, 3, &reply, &length), EINVAL);
    b.at[0] = T_ARRAY;
    control_writer_init(&w, &mem);
    control_put_plain(&w, "payload", b.at, b.length);
    CHECK_INT(control_writer_finish(&w, 3, &reply, &length), EINVAL);
    b.at[0] = T_DICTIONARY;
    /* In an array it has no key, in a dictionary it has one. */
    control_writer_init(&w, &mem);
    control_put_plain(&w, NULL, b.at, b.length);
    CHECK_INT(control_writer_finish(&w, 3, &reply, &length), EINVAL);
    /* An error before it sticks. */
    control_writer_init(&w, &mem);
    control_put_plain(&w, NULL, b.at, b.length);
    control_put_plain(&w, "payload", b.at, b.length);
    CHECK_INT(control_writer_finish(&w, 3, &reply, &length), EINVAL);
    CHECK_INT(f.live, 0);

    /* Every allocation fails in turn. */
    for (long at = 1;; at++) {
        int error;

        f.fail_at = f.alloc_calls + at;
        error = round_trip(&mem, b.at, b.length, 8);
        f.fail_at = 0;
        CHECK_INT(f.live, 0);
        if (error == 0) {
            CHECK(at > 1);
            break;
        }
        CHECK_INT(error, ENOMEM);
    }
    fake_platform_free(&f);
}

/* ---- property lists ---- */

static const char plist_text[] =
    "<plist><dict>"
    "<key>s</key><string>text</string>"
    "<key>i</key><integer>-7</integer>"
    "<key>r</key><real>3.5</real>"
    "<key>t</key><true/>"
    "<key>f</key><false/>"
    "<key>b</key><data>aGVsbG8=</data>"
    "<key>d</key><date>2001-01-01T00:00:01Z</date>"
    "<key>a</key><array><string>x</string><dict><key>k</key><integer>1</integer></dict></array>"
    "<key>e</key><dict/>"
    "</dict></plist>";

static void put_plist_twin(struct bytes *b)
{
    put_open(b, T_DICTIONARY, 9);
    put_key(b, "s");
    put_string(b, "text");
    put_key(b, "i");
    put_byte(b, T_INT64);
    put_number(b, (uint64_t)-7, 8);
    put_key(b, "r");
    put_byte(b, T_DOUBLE);
    put_number(b, 0x400c000000000000ull, 8);
    put_key(b, "t");
    put_byte(b, T_BOOL);
    put_byte(b, 1);
    put_key(b, "f");
    put_byte(b, T_BOOL);
    put_byte(b, 0);
    put_key(b, "b");
    put_byte(b, T_DATA);
    put_counted(b, "hello", 5);
    put_key(b, "d");
    put_byte(b, T_DATE);
    /* One second after the start of 2001, in nanoseconds since 1970. */
    put_number(b, 978307201ull * 1000000000ull, 8);
    put_key(b, "a");
    put_open(b, T_ARRAY, 2);
    put_string(b, "x");
    put_open(b, T_DICTIONARY, 1);
    put_key(b, "k");
    put_byte(b, T_INT64);
    put_number(b, 1, 8);
    put_key(b, "e");
    put_open(b, T_DICTIONARY, 0);
}

static struct plist *parse(const struct alloc *mem, const char *text)
{
    struct plist *plist = plist_parse(mem, (const unsigned char *)text, strlen(text), NULL);

    if (plist == NULL) {
        abort();
    }
    return plist;
}

/* A dictionary with levels - 1 containers of one kind inside one another. */
static struct plist *parse_nested(const struct alloc *mem, unsigned levels, bool arrays)
{
    static char text[4096];
    size_t n = 0;

    n += (size_t)snprintf(text + n, sizeof(text) - n, "<plist><dict><key>k</key>");
    for (unsigned i = 1; i < levels; i++) {
        n +=
            (size_t)snprintf(text + n, sizeof(text) - n, arrays ? "<array>" : "<dict><key>k</key>");
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "<true/>");
    for (unsigned i = 1; i < levels; i++) {
        n += (size_t)snprintf(text + n, sizeof(text) - n, arrays ? "</array>" : "</dict>");
    }
    (void)snprintf(text + n, sizeof(text) - n, "</dict></plist>");
    return parse(mem, text);
}

static void test_plist(void)
{
    static struct bytes twin;
    struct fake_platform f;
    struct plist *plist;
    struct plist odd;
    unsigned char *bytes = NULL;
    size_t length = 0;
    struct alloc mem;
    char nul[] = "a\0b";
    long live;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    plist = parse(&mem, plist_text);
    live = f.live;
    twin.length = 0;
    put_plist_twin(&twin);
    CHECK_INT(control_encode_plist(&mem, plist, 8, 4096, &bytes, &length), 0);
    CHECK_INT(length, twin.length);
    CHECK(length == twin.length && memcmp(bytes, twin.at, length) == 0);
    CHECK_INT(check_copy(bytes, length, 8, 4096), 0);
    CHECK_INT(check_copy(bytes, length, 3, length), 0);
    CHECK_INT(f.live, live + 1);
    mem.free(mem.ctx, bytes);
    /* The length and the depth, at the limit and one over it. */
    CHECK_INT(control_encode_plist(&mem, plist, 3, twin.length, &bytes, &length), 0);
    mem.free(mem.ctx, bytes);
    CHECK_INT(control_encode_plist(&mem, plist, 3, twin.length - 1, &bytes, &length), E2BIG);
    CHECK(bytes == NULL && length == 0);
    CHECK_INT(control_encode_plist(&mem, plist, 2, 4096, &bytes, &length), EINVAL);
    CHECK_INT(control_encode_plist(&mem, plist, 0, 4096, &bytes, &length), EINVAL);
    for (size_t cap = 0; cap < twin.length; cap++) {
        CHECK_INT(control_encode_plist(&mem, plist, 8, cap, &bytes, &length), E2BIG);
    }
    /* What is no dictionary. */
    CHECK_INT(control_encode_plist(&mem, plist_dict_get(plist, "a"), 8, 4096, &bytes, &length),
              EINVAL);
    CHECK_INT(control_encode_plist(&mem, plist_dict_get(plist, "s"), 8, 4096, &bytes, &length),
              EINVAL);
    CHECK_INT(control_encode_plist(&mem, NULL, 8, 4096, &bytes, &length), EINVAL);
    CHECK_INT(f.live, live);
    /* No memory. */
    f.fail_at = f.alloc_calls + 1;
    CHECK_INT(control_encode_plist(&mem, plist, 8, 4096, &bytes, &length), ENOMEM);
    f.fail_at = 0;
    CHECK(bytes == NULL && length == 0);
    CHECK_INT(f.live, live);
    plist_free(&mem, plist);

    for (int arrays = 0; arrays < 2; arrays++) {
        for (unsigned levels = 1; levels <= CONTROL_DEPTH_MAX + 2; levels++) {
            int want = levels < CONTROL_DEPTH_MAX ? 0 : EINVAL;

            plist = parse_nested(&mem, levels, arrays != 0);
            CHECK_INT(control_encode_plist(&mem, plist, levels, 4096, &bytes, &length), want);
            if (want == 0) {
                CHECK_INT(check_copy(bytes, length, levels, 4096), 0);
                CHECK_INT(check_copy(bytes, length, levels - 1, 4096), EINVAL);
                mem.free(mem.ctx, bytes);
            }
            CHECK_INT(control_encode_plist(&mem, plist, levels - 1, 4096, &bytes, &length), EINVAL);
            plist_free(&mem, plist);
        }
    }

    /* A string with a NUL is none of the wire's; a date that is no number is none at all. */
    plist = parse(&mem, "<plist><dict><key>k</key><string>ab</string></dict></plist>");
    memset(&odd, 0, sizeof(odd));
    odd.type = PLIST_STRING;
    odd.u.string.bytes = nul;
    odd.u.string.len = 3;
    {
        struct plist *kept = plist->u.dict.values[0];

        plist->u.dict.values[0] = &odd;
        CHECK_INT(control_encode_plist(&mem, plist, 8, 4096, &bytes, &length), EINVAL);
        odd.u.string.len = 1;
        CHECK_INT(control_encode_plist(&mem, plist, 8, 4096, &bytes, &length), 0);
        CHECK(length == 16 && bytes[10] == T_STRING && bytes[11] == 1 && bytes[15] == 'a');
        mem.free(mem.ctx, bytes);
        odd.type = PLIST_DATE;
        odd.u.date = 0.0 / 0.0;
        CHECK_INT(control_encode_plist(&mem, plist, 8, 4096, &bytes, &length), EINVAL);
        /* A date that no int64 holds is the last one that it does. */
        odd.u.date = 1e300;
        CHECK_INT(control_encode_plist(&mem, plist, 8, 4096, &bytes, &length), 0);
        CHECK(length == 19 && bytes[10] == T_DATE && bytes[18] == 0x7f && bytes[11] == 0xff);
        mem.free(mem.ctx, bytes);
        odd.u.date = -1e300;
        CHECK_INT(control_encode_plist(&mem, plist, 8, 4096, &bytes, &length), 0);
        CHECK(length == 19 && bytes[18] == 0x80 && bytes[11] == 0);
        mem.free(mem.ctx, bytes);
        plist->u.dict.values[0] = NULL;
        CHECK_INT(control_encode_plist(&mem, plist, 8, 4096, &bytes, &length), EINVAL);
        plist->u.dict.values[0] = kept;
    }
    plist_free(&mem, plist);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

/* ---- fuzzing, the same each time ---- */

static uint32_t fuzz_seed;

static uint32_t any(uint32_t below)
{
    return next_random(&fuzz_seed) % below;
}

/* A value that is plain, mostly, of at most levels containers. */
static void random_value(struct bytes *b, unsigned levels, unsigned *budget)
{
    static const unsigned char tags[] = {T_NULL, T_BOOL, T_INT64,  T_UINT64, T_DOUBLE,
                                         T_DATE, T_UUID, T_STRING, T_DATA};
    unsigned tag =
        any(4) == 0 && levels > 0 && *budget > 0 ? T_ARRAY + any(2) : tags[any(sizeof(tags))];
    unsigned char filler[24];
    size_t count;

    if (b->length > ROOM / 2) {
        tag = T_NULL;
    }
    for (size_t i = 0; i < sizeof(filler); i++) {
        filler[i] = (unsigned char)(1 + any(255));
    }
    put_byte(b, tag);
    switch (tag) {
    case T_NULL:
        break;
    case T_BOOL:
        put_byte(b, any(2));
        break;
    case T_UUID:
        put(b, filler, 16);
        break;
    case T_STRING:
    case T_DATA:
        put_counted(b, filler, any(sizeof(filler)));
        break;
    case T_ARRAY:
    case T_DICTIONARY:
        count = any(5);
        count = count < *budget ? count : *budget;
        *budget -= (unsigned)count;
        put_number(b, count, 4);
        for (size_t i = 0; i < count; i++) {
            if (tag == T_DICTIONARY) {
                put_counted(b, filler, any(6));
            }
            random_value(b, levels - 1, budget);
        }
        break;
    default:
        put(b, filler, 8);
        break;
    }
}

static void random_plain(struct bytes *b, unsigned levels)
{
    unsigned budget = 40;
    size_t count = 1 + any(5);

    b->length = 0;
    put_open(b, T_DICTIONARY, count);
    for (size_t i = 0; i < count; i++) {
        unsigned char key[8];

        /* Each key once, for the request that holds it. */
        key[0] = (unsigned char)('a' + i);
        for (size_t k = 1; k < sizeof(key); k++) {
            key[k] = (unsigned char)(1 + any(255));
        }
        put_counted(b, key, 1 + any(sizeof(key) - 1));
        random_value(b, levels - 1, &budget);
    }
}

static void test_fuzz(void)
{
    static struct bytes b;
    struct fake_platform f;
    struct control_view view;
    struct message m;
    struct alloc mem;
    unsigned accepted = 0;
    unsigned refused = 0;
    unsigned in_request = 0;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    message_init(&m);
    fuzz_seed = 0x2f6e2b1u;
    for (int round = 0; round < FUZZ_ROUNDS; round++) {
        unsigned depth = any(12);
        const unsigned char *bytes = NULL;
        size_t length = 0;
        size_t cap;
        int error;
        int want;

        if (round % 8 == 7) {
            /* Bytes of no meaning. */
            b.length = any(64);
            for (size_t i = 0; i < b.length; i++) {
                b.at[i] = (unsigned char)(any(4) == 0 ? any(256) : any(14));
            }
        }
        else {
            random_plain(&b, 1 + any(10));
            if (round % 2 == 1) {
                b.length = mutate(b.at, b.length, ROOM, &fuzz_seed);
            }
        }
        cap = any(8) == 0 ? b.length - (b.length != 0) + any(3) : 4096;
        want = second_check(b.at, b.length, depth, cap);
        error = check_copy(b.at, b.length, depth, cap);
        CHECK_INT(error, want);
        if (error != want) {
            break;
        }
        accepted += error == 0;
        refused += error != 0;
        if (error == 0) {
            /* What is accepted can be handed on, and is accepted again. */
            CHECK_INT(round_trip(&mem, b.at, b.length, depth), 0);
        }
        /* The same through a request, where the request has its own limits as well. */
        request_with(&m, "v", b.at, b.length);
        if (control_view_init(&view, m.bytes, m.length) == 0) {
            in_request++;
            error = control_get_plain(&view, "v", depth, cap, &bytes, &length);
            if (b.length != 0 && b.at[0] != T_DICTIONARY) {
                CHECK_INT(error, EINVAL);
            }
            else {
                CHECK_INT(error, want);
            }
            CHECK(error != 0 || (length == b.length && memcmp(bytes, b.at, length) == 0));
        }
        else {
            /* What a request cannot hold is no plain value either, but for its length. */
            CHECK(want != 0);
        }
    }
    CHECK(accepted > FUZZ_ROUNDS / 5);
    CHECK(refused > FUZZ_ROUNDS / 5);
    CHECK(in_request > FUZZ_ROUNDS / 5);
    CHECK_INT(f.live, 0);
    message_free(&m);
    fake_platform_free(&f);
}

void run_control_plain_tests(void)
{
    test_types();
    test_refused();
    test_keys_twice();
    test_depth();
    test_in_request();
    test_in_reply();
    test_plist();
    test_fuzz();
}
