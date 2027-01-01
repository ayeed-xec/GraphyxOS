/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * control_wire.c alone. What it accepts is held against a second reader that is
 * written the plain way, with recursion and a quadratic search for equal keys;
 * what it writes, against text made beside it.
 */

#include "control_check.h"
#include "control_wire.h"
#include "message.h"

#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define ID 0x1122334455667788ull

/* ---- the plain reader ---- */

struct plain {
    const unsigned char *at;
    const unsigned char *end;
    size_t values;
};

static size_t number_at(const unsigned char *p)
{
    return p[0] | (size_t)p[1] << 8 | (size_t)p[2] << 16 | (size_t)p[3] << 24;
}

static bool plain_skip(struct plain *p, size_t length)
{
    if ((size_t)(p->end - p->at) < length) {
        return false;
    }
    p->at += length;
    return true;
}

static bool plain_counted(struct plain *p, bool text)
{
    size_t length;

    if (p->end - p->at < 4) {
        return false;
    }
    length = number_at(p->at);
    p->at += 4;
    if (!plain_skip(p, length)) {
        return false;
    }
    for (size_t i = 0; text && i < length; i++) {
        if (p->at[-(ptrdiff_t)i - 1] == 0) {
            return false;
        }
    }
    return true;
}

static bool plain_value(struct plain *p, int depth)
{
    const unsigned char *body = p->at;
    size_t *keys = NULL;
    size_t count;
    bool good = true;
    unsigned tag;

    if (p->at == p->end) {
        return false;
    }
    tag = *p->at++;
    if (tag == 0) {
        return true;
    }
    if (tag == 1) {
        return plain_skip(p, 1) && p->at[-1] <= 1;
    }
    if (tag <= 5) {
        return plain_skip(p, 8);
    }
    if (tag == 6 || tag == 7 || tag == 12) {
        return plain_counted(p, tag != 7);
    }
    if (tag == 8) {
        return plain_skip(p, 16);
    }
    if ((tag != 9 && tag != 10) || depth > 16 || p->end - p->at < 4) {
        return false;
    }
    count = number_at(p->at);
    p->at += 4;
    p->values += count;
    if (p->values > 8192) {
        return false;
    }
    if (depth == 1 && count > 0) {
        keys = calloc(count, sizeof(*keys));
        if (keys == NULL) {
            abort();
        }
    }
    for (size_t i = 0; good && i < count; i++) {
        const unsigned char *key = p->at;

        if (tag == 10 && !plain_counted(p, true)) {
            good = false;
            break;
        }
        for (size_t j = 0; keys != NULL && j < i; j++) {
            size_t length = number_at(key);

            if (number_at(body + keys[j]) == length &&
                memcmp(body + keys[j], key, length + 4) == 0) {
                good = false;
            }
        }
        if (keys != NULL) {
            keys[i] = (size_t)(key - body);
        }
        good = good && plain_value(p, depth + 1);
    }
    free(keys);
    return good;
}

static bool plain_accepts(const unsigned char *bytes, size_t length)
{
    struct plain p = {.at = bytes + 24, .end = bytes + length};

    return length > 24 && length <= CONTROL_REQUEST_MAX && memcmp(bytes, "XPCW\2\0\1\0", 8) == 0 &&
           number_at(bytes + 8) == length - 24 && number_at(bytes + 12) == 0 && bytes[24] == 10 &&
           plain_value(&p, 1) && p.at == p.end;
}

/* From a block of just that size, so that AddressSanitizer sees one byte too many. */
static int init_copy(const unsigned char *bytes, size_t length)
{
    struct control_view view;
    unsigned char *copy = malloc(length > 0 ? length : 1);
    int error;

    if (copy == NULL) {
        abort();
    }
    memcpy(copy, bytes, length);
    error = control_view_init(&view, copy, length);
    CHECK(error == 0 || error == EPROTO || error == EMSGSIZE);
    if ((error == 0) != plain_accepts(copy, length)) {
        CHECK(!"the two readers agree");
    }
    if (error == 0) {
        char text[64];
        bool flag;
        uint64_t number;

        (void)control_get_string(&view, "op", text, sizeof(text));
        (void)control_get_bool(&view, "kill", &flag);
        (void)control_get_uint64(&view, "none", &number);
    }
    free(copy);
    return error;
}

static int init_of(const struct message *m)
{
    return init_copy(m->bytes, m->length);
}

/* ---- reading ---- */

static void add_everything(struct message *m)
{
    message_begin(m, ID);
    message_add(m, "version", "u", (uint64_t)1, "op", "s", "print", "kill", "b", 1, "signal", "i",
                INT64_MIN, "plist", "d", "a\0b", (size_t)3, "null", "0", "", "s", "", "off", "b", 0,
                "largest", "u", UINT64_MAX, NULL);
}

static void test_getters(struct message *m)
{
    struct control_view view;
    const unsigned char *bytes = NULL;
    size_t length = 0;
    char text[8];
    uint64_t u = 0;
    int64_t i = 0;
    bool b = false;

    add_everything(m);
    CHECK_INT(control_view_init(&view, m->bytes, m->length), 0);
    CHECK(view.message_id == ID);
    CHECK_INT(control_get_uint64(&view, "version", &u), 0);
    CHECK_INT(u, 1);
    CHECK_INT(control_get_uint64(&view, "largest", &u), 0);
    CHECK(u == UINT64_MAX);
    CHECK_INT(control_get_int64(&view, "signal", &i), 0);
    CHECK(i == INT64_MIN);
    CHECK_INT(control_get_bool(&view, "kill", &b), 0);
    CHECK(b);
    CHECK_INT(control_get_bool(&view, "off", &b), 0);
    CHECK(!b);
    CHECK_INT(control_get_data(&view, "plist", &bytes, &length), 0);
    CHECK(length == 3 && memcmp(bytes, "a\0b", 3) == 0);
    CHECK_INT(control_get_string(&view, "op", text, sizeof(text)), 0);
    CHECK(strcmp(text, "print") == 0);
    CHECK_INT(control_get_string(&view, "op", text, 6), 0);
    CHECK_INT(control_get_string(&view, "op", text, 5), E2BIG);
    CHECK_INT(control_get_string(&view, "", text, 1), 0);
    CHECK_INT(control_get_string(&view, "", text, 0), E2BIG);
    /* A key is found whole or not at all, and a value has its own type or none. */
    CHECK_INT(control_get_string(&view, "o", text, sizeof(text)), ENOENT);
    CHECK_INT(control_get_string(&view, "opp", text, sizeof(text)), ENOENT);
    CHECK_INT(control_get_string(&view, "version", text, sizeof(text)), EINVAL);
    CHECK_INT(control_get_int64(&view, "version", &i), EINVAL);
    CHECK_INT(control_get_uint64(&view, "signal", &u), EINVAL);
    CHECK_INT(control_get_bool(&view, "null", &b), EINVAL);
    CHECK_INT(control_get_data(&view, "op", &bytes, &length), EINVAL);
}

static void test_header(struct message *m)
{
    struct control_view view;

    message_begin(m, ID);
    CHECK_INT(init_of(m), 0);
    for (size_t at = 0; at < 24; at++) {
        for (unsigned bit = 0; bit < 8; bit++) {
            message_begin(m, ID);
            m->bytes[at] ^= (unsigned char)(1u << bit);
            CHECK_INT(control_view_init(&view, m->bytes, m->length), at < 16 ? EPROTO : 0);
            /* Only magic, version and flags decide whether there can be an answer. */
            CHECK((view.body != NULL) == (at >= 8));
            CHECK(at >= 16 || at < 8 || view.message_id == ID);
        }
    }
    CHECK_INT(control_view_init(&view, NULL, 0), EPROTO);
    /* Another value than a dictionary. */
    message_begin(m, ID);
    m->bytes[24] = 9;
    CHECK_INT(init_of(m), EPROTO);
}

static void add_bytes(struct message *m, const char *key, const void *bytes, size_t length)
{
    message_add(m, key, "0", NULL);
    m->length--;
    message_raw(m, bytes, length);
    message_seal(m);
}

static void test_values(struct message *m)
{
    static const struct {
        const char *bytes;
        size_t length;
        int error;
    } cases[] = {
        {"\1\0", 2, 0},
        {"\1\2", 2, EPROTO},
        {"\4\0\0\0\0\0\0\xf0\x3f", 9, 0},
        {"\5\0\0\0\0\0\0\0\0", 9, 0},
        {"\6\1\0\0\0a", 6, 0},
        {"\6\2\0\0\0a\0", 7, EPROTO},
        {"\6\377\377\377\377a", 6, EPROTO},
        {"\7\2\0\0\0a\0", 7, 0},
        {"\7\377\377\377\377a", 6, EPROTO},
        {"\10aaaaaaaaaaaaaaaa", 17, 0},
        {"\10aaaaaaaaaaaaaaa", 16, EPROTO},
        {"\11\0\0\0\0", 5, 0},
        {"\11\2\0\0\0\0\1\1", 8, 0},
        {"\11\377\377\377\377\0", 6, EPROTO},
        {"\12\1\0\0\0\1\0\0\0k\0", 11, 0},
        {"\12\1\0\0\0\1\0\0\0\0\0", 11, EPROTO},
        /* Only the top dictionary must not repeat a key. */
        {"\12\2\0\0\0\1\0\0\0k\0\1\0\0\0k\0", 17, 0},
        {"\13\0\0\0\0", 5, EPROTO},
        {"\14\1\0\0\0e", 6, 0},
        {"\15", 1, EPROTO},
        {"\377", 1, EPROTO},
        {"\0\0", 2, EPROTO},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        message_begin(m, ID);
        add_bytes(m, "key", cases[i].bytes, cases[i].length);
        CHECK_INT(init_of(m), cases[i].error);
    }
}

static void test_truncation(struct message *m)
{
    struct message part;

    message_init(&part);
    add_everything(m);
    add_bytes(m, "nested", "\12\1\0\0\0\1\0\0\0k\11\2\0\0\0\0\6\1\0\0\0a", 22);
    CHECK_INT(init_of(m), 0);
    for (size_t length = 0; length < m->length; length++) {
        CHECK_INT(init_copy(m->bytes, length), EPROTO);
        if (length >= 24) {
            /* With a header that says so, the values themselves end too soon. */
            part.length = 0;
            message_raw(&part, m->bytes, length);
            message_seal(&part);
            CHECK_INT(init_of(&part), EPROTO);
        }
    }
    message_free(&part);
}

/* depth containers in all, the top dictionary among them. */
static void nest(struct message *m, unsigned depth, bool dictionaries)
{
    message_begin(m, ID);
    message_add(m, "k", "0", NULL);
    m->length--;
    for (unsigned i = 1; i < depth; i++) {
        if (dictionaries) {
            message_raw(m, "\12\1\0\0\0\1\0\0\0k", 10);
        }
        else {
            message_raw(m, "\11\1\0\0\0", 5);
        }
    }
    message_raw(m, "\1\1", 2);
    message_seal(m);
}

static void many(struct message *m, unsigned top, unsigned inner)
{
    char key[16];

    message_begin(m, ID);
    for (unsigned i = 0; i < top; i++) {
        (void)snprintf(key, sizeof(key), "%u", i);
        message_add(m, key, "0", NULL);
    }
    if (inner > 0) {
        message_add(m, "array", "0", NULL);
        m->length--;
        message_raw(m, "\11", 1);
        message_u32(m, inner);
        for (unsigned i = 0; i < inner; i++) {
            message_raw(m, "", 1);
        }
        message_seal(m);
    }
}

static void test_limits(struct message *m)
{
    struct control_view view;
    unsigned char *big;

    for (int dictionaries = 0; dictionaries < 2; dictionaries++) {
        nest(m, CONTROL_DEPTH_MAX, dictionaries != 0);
        CHECK_INT(init_of(m), 0);
        nest(m, CONTROL_DEPTH_MAX + 1, dictionaries != 0);
        CHECK_INT(init_of(m), EMSGSIZE);
        nest(m, 100000, dictionaries != 0);
        CHECK_INT(init_of(m), EMSGSIZE);
    }
    many(m, CONTROL_VALUES_MAX, 0);
    CHECK_INT(init_of(m), 0);
    many(m, CONTROL_VALUES_MAX + 1, 0);
    CHECK_INT(init_of(m), EMSGSIZE);
    many(m, 10, CONTROL_VALUES_MAX - 11);
    CHECK_INT(init_of(m), 0);
    many(m, 10, CONTROL_VALUES_MAX - 10);
    CHECK_INT(init_of(m), EMSGSIZE);

    big = calloc(1, CONTROL_REQUEST_MAX);
    if (big == NULL) {
        abort();
    }
    message_begin(m, ID);
    message_add(m, "plist", "d", big, (size_t)(CONTROL_REQUEST_MAX - 29 - 14), NULL);
    CHECK_INT(m->length, CONTROL_REQUEST_MAX);
    CHECK_INT(init_of(m), 0);
    message_begin(m, ID);
    message_add(m, "plist", "d", big, (size_t)(CONTROL_REQUEST_MAX - 29 - 13), NULL);
    CHECK_INT(control_view_init(&view, m->bytes, m->length), EMSGSIZE);
    CHECK(view.body != NULL && view.message_id == ID);
    free(big);
}

static void test_equal_keys(struct message *m)
{
    static char key[160];
    uint32_t seed = 0x6b8b4567u;
    unsigned refused = 0;
    clock_t begin;

    /* Few letters and lengths, so that about half have a pair. */
    for (int round = 0; round < 4000; round++) {
        unsigned count = next_random(&seed) % 9;

        message_begin(m, ID);
        for (unsigned i = 0; i < count; i++) {
            size_t length = next_random(&seed) % 4;

            for (size_t j = 0; j < length; j++) {
                key[j] = (char)('a' + next_random(&seed) % 3);
            }
            key[length] = '\0';
            message_add(m, key, "0", NULL);
        }
        refused += init_of(m) != 0; /* which compares with the plain reader */
    }
    CHECK(refused > 1000 && refused < 3000);

    /* The most work a sender can make: as many long keys as fit, that differ at the end. */
    memset(key, 'k', sizeof(key));
    for (int twice = 0; twice < 2; twice++) {
        struct control_view view;

        message_begin(m, ID);
        for (unsigned i = 0; i < CONTROL_VALUES_MAX; i++) {
            (void)snprintf(key + 120, sizeof(key) - 120, "%04u",
                           twice && i == CONTROL_VALUES_MAX - 1 ? 17 : i);
            message_add(m, key, "0", NULL);
        }
        begin = clock();
        for (int i = 0; i < 10; i++) {
            CHECK_INT(control_view_init(&view, m->bytes, m->length), twice ? EPROTO : 0);
        }
        /* It takes some 3 ms each; comparing all pairs would take seconds. */
        CHECK((double)(clock() - begin) / CLOCKS_PER_SEC < 1.0);
    }
}

static void test_mutations(struct message *m)
{
    struct message base[4];
    uint32_t seed = 0x327b23c6u;
    unsigned accepted = 0;

    for (int i = 0; i < 4; i++) {
        message_init(&base[i]);
    }
    add_everything(&base[0]);
    nest(&base[1], 15, true);
    nest(&base[2], 16, false);
    many(&base[3], 12, 20);
    for (int round = 0; round < 200000; round++) {
        const struct message *b = &base[next_random(&seed) % 4];

        memcpy(m->bytes, b->bytes, b->length);
        m->length = mutate(m->bytes, b->length, MESSAGE_ROOM, &seed);
        accepted += init_of(m) == 0;
    }
    /* Neither all nor none, or the round proves little. */
    CHECK(accepted > 10000 && accepted < 190000);
    for (int i = 0; i < 4; i++) {
        message_free(&base[i]);
    }
}

/* ---- writing ---- */

struct memory {
    size_t live;
    long fail_at; /* counted down; 0 never fails */
};

static void *memory_realloc(void *ctx, void *bytes, size_t size)
{
    struct memory *memory = ctx;

    if (memory->fail_at > 0 && --memory->fail_at == 0) {
        return NULL;
    }
    memory->live += bytes == NULL;
    return realloc(bytes, size);
}

static void *memory_alloc(void *ctx, size_t size)
{
    return memory_realloc(ctx, NULL, size);
}

static void memory_free(void *ctx, void *bytes)
{
    struct memory *memory = ctx;

    memory->live -= bytes != NULL;
    free(bytes);
}

static struct alloc memory_of(struct memory *memory)
{
    struct alloc mem = {memory, memory_alloc, memory_realloc, memory_free};

    return mem;
}

struct text {
    char bytes[1u << 16];
    size_t length;
};

__attribute__((format(printf, 2, 3))) static void say(struct text *t, const char *format, ...)
{
    va_list args;

    va_start(args, format);
    t->length +=
        (size_t)vsnprintf(t->bytes + t->length, sizeof(t->bytes) - t->length, format, args);
    va_end(args);
    if (t->length >= sizeof(t->bytes)) {
        abort();
    }
}

/* Random values into the open container, and the same into the text. */
static void write_some(struct control_writer *w, struct text *t, bool dictionary, int depth,
                       uint32_t *seed)
{
    unsigned count = next_random(seed) % 6;
    bool any = false;

    for (unsigned i = 0; i < count; i++) {
        char name[16];
        const char *key = dictionary ? name : NULL;
        size_t before = t->length;
        struct control_mark mark = control_mark(w);
        uint64_t value = next_random(seed) * (uint64_t)next_random(seed);

        (void)snprintf(name, sizeof(name), "k%u", i);
        say(t, "%s", any ? " " : "");
        if (dictionary) {
            say(t, "%s:", name);
        }
        switch (next_random(seed) % (depth < 6 ? 6 : 4)) {
        case 0:
            control_put_string(w, key, name);
            say(t, "\"%s\"", name);
            break;
        case 1:
            control_put_int64(w, key, -(int64_t)(value >> 1));
            say(t, "%lld", -(long long)(value >> 1));
            break;
        case 2:
            control_put_uint64(w, key, value);
            say(t, "%lluu", (unsigned long long)value);
            break;
        case 3:
            control_put_bool(w, key, value & 1);
            say(t, "%s", value & 1 ? "true" : "false");
            break;
        case 4:
            control_open_array(w, key);
            say(t, "[");
            write_some(w, t, false, depth + 1, seed);
            control_close(w);
            say(t, "]");
            break;
        default:
            control_open_dictionary(w, key);
            say(t, "{");
            write_some(w, t, true, depth + 1, seed);
            /* One time in four it is taken back before it is closed. */
            if (next_random(seed) % 4 != 0) {
                control_close(w);
            }
            else {
                control_rewind(w, mark);
                t->length = before;
                continue;
            }
            say(t, "}");
            break;
        }
        if (next_random(seed) % 5 == 0) {
            control_rewind(w, mark);
            t->length = before;
            continue;
        }
        any = true;
    }
    t->bytes[t->length] = '\0';
}

static void test_writer(void)
{
    static struct text t;
    uint32_t seed = 0x643c9869u;

    for (int round = 0; round < 3000; round++) {
        struct memory memory = {0};
        struct alloc mem = memory_of(&memory);
        struct control_writer w;
        unsigned char *bytes;
        size_t length;
        char *got;

        t.length = 0;
        control_writer_init(&w, &mem);
        say(&t, "{");
        write_some(&w, &t, true, 1, &seed);
        say(&t, "}");
        CHECK_INT(control_writer_finish(&w, ID + (uint64_t)round, &bytes, &length), 0);
        got = reply_text(bytes, length, ID + (uint64_t)round);
        CHECK(got != NULL && strcmp(got, t.bytes) == 0);
        free(got);
        mem.free(mem.ctx, bytes);
        control_writer_dispose(&w);
        CHECK_INT(memory.live, 0);
    }
}

static void fill(struct control_writer *w)
{
    control_put_uint64(w, "version", 1);
    control_open_array(w, "list");
    for (int i = 0; i < 200; i++) {
        control_open_dictionary(w, NULL);
        control_put_string(w, "label", "org.example");
        control_close(w);
    }
    control_close(w);
}

static void test_writer_memory(void)
{
    int failed = 0;

    for (long n = 1;; n++) {
        struct memory memory = {.fail_at = n};
        struct alloc mem = memory_of(&memory);
        struct control_writer w;
        unsigned char *bytes;
        size_t length;
        int error;

        control_writer_init(&w, &mem);
        fill(&w);
        control_rewind(&w, control_mark(&w));
        error = control_writer_finish(&w, 1, &bytes, &length);
        CHECK_INT(error, memory.fail_at == 0 ? ENOMEM : 0);
        CHECK((bytes == NULL) == (error != 0));
        mem.free(mem.ctx, bytes);
        CHECK_INT(memory.live, 0);
        if (error == 0) {
            break;
        }
        failed++;
    }
    CHECK(failed >= 5);
}

static void test_writer_limit(void)
{
    /* Header, dictionary; then a key of one letter, a tag and a length. */
    const size_t room = CONTROL_REPLY_MAX - 29 - 10;
    char *value = malloc(room + 2);

    if (value == NULL) {
        abort();
    }
    memset(value, 'v', room + 2);
    for (int over = 0; over < 2; over++) {
        struct memory memory = {0};
        struct alloc mem = memory_of(&memory);
        struct control_writer w;
        struct control_mark mark;
        unsigned char *bytes;
        size_t length;

        value[room + (size_t)over] = '\0';
        control_writer_init(&w, &mem);
        mark = control_mark(&w);
        control_put_string(&w, "k", value);
        CHECK_INT(w.error, over ? E2BIG : 0);
        if (!over) {
            CHECK_INT(w.length, CONTROL_REPLY_MAX);
            control_put_bool(&w, "b", true);
            CHECK_INT(w.error, E2BIG);
        }
        /* The error stays, also for what would fit. */
        control_put_bool(&w, "b", true);
        control_open_array(&w, "a");
        CHECK_INT(w.error, E2BIG);
        CHECK_INT(w.length, over ? 29 : CONTROL_REPLY_MAX);
        control_rewind(&w, mark);
        CHECK_INT(w.error, 0);
        control_put_bool(&w, "b", true);
        CHECK_INT(control_writer_finish(&w, 1, &bytes, &length), 0);
        value[room + (size_t)over] = 'v';
        {
            char *text = reply_text(bytes, length, 1);

            CHECK(text != NULL && strcmp(text, "{b:true}") == 0);
            free(text);
        }
        mem.free(mem.ctx, bytes);

        control_writer_init(&w, &mem);
        for (unsigned i = 1; i < CONTROL_DEPTH_MAX; i++) {
            control_open_array(&w, i == 1 ? "k" : NULL);
        }
        CHECK_INT(w.error, 0);
        control_open_array(&w, NULL);
        CHECK_INT(control_writer_finish(&w, 1, &bytes, &length), E2BIG);
        CHECK(bytes == NULL);
        CHECK_INT(memory.live, 0);
    }
    free(value);
}

void run_wire_tests(void)
{
    struct message m;

    message_init(&m);
    test_getters(&m);
    test_header(&m);
    test_values(&m);
    test_truncation(&m);
    test_limits(&m);
    test_equal_keys(&m);
    test_mutations(&m);
    test_writer();
    test_writer_memory();
    test_writer_limit();
    message_free(&m);
}
