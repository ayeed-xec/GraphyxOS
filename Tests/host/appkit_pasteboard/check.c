// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Expected values come from the rules in pasteboard.h, written out by hand in the directed
// parts, and from a second model of them below (fixed arrays, linear search), never from
// what the store printed. Where the header leaves a case open the reading taken is marked
// "reading:" here.

#include "failing.h"
#include "pasteboard.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned long checks, failed;

static void check(int ok, const char *what, int line)
{
    checks++;
    if (!ok) {
        failed++;
        if (failed <= 50)
            printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(condition) check((condition), #condition, __LINE__)

// A literal as the two arguments (bytes, length); zero bytes inside it count.
#define T(literal) (literal), (sizeof(literal) - 1)

static uint64_t state = 0x9e3779b97f4a7c15u;
static unsigned random_below(unsigned bound) // xorshift64*, a fixed sequence
{
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    return (unsigned)(((state * 0x2545f4914f6cdd1du) >> 33) % bound);
}

// --- The types the model knows -------------------------------------------------------------

#define POOL 16
static char longest[PASTEBOARD_TYPE_LENGTH_MAX];  // differs from the next in its last byte
static char longest2[PASTEBOARD_TYPE_LENGTH_MAX]; // only
static struct {
    const char *bytes;
    size_t length;
} pool[POOL] = {
    {T("public.utf8-plain-text")},
    {T("public.utf8")}, // three that share a prefix
    {T("public")},
    {T("a")},
    {T("a\0")}, // and the same with zero bytes in them
    {T("a\0b")},
    {T("a\0c")},
    {T("\0")},
    {T("\0\0")},
    {T("b")},
    {T("B")},
    {T("public.png")},
    {T("public.html")},
    {T("com.graphyx.private")},
    {longest, sizeof longest},
    {longest2, sizeof longest2},
};

static void fill_pool(void)
{
    memset(longest, 'x', sizeof longest);
    memset(longest2, 'x', sizeof longest2);
    longest2[sizeof longest2 - 1] = 'y';
}

static bool same(const char *bytes, size_t length, const char *expected, size_t expected_length)
{
    return bytes != NULL && length == expected_length && memcmp(bytes, expected, length) == 0;
}

// --- The model -----------------------------------------------------------------------------

#define MODEL_ITEMS 12
#define DATA_MAX 24

struct model_type {
    int type; // in the pool
    bool promised;
    size_t length;
    unsigned char data[DATA_MAX];
};

struct model_item {
    int count;
    struct model_type types[POOL];
};

struct model {
    int64_t change_count;
    int count;
    struct model_item items[MODEL_ITEMS];
};

static struct model_type *model_find(struct model *model, int item, int type)
{
    for (int k = 0; k < model->items[item].count; k++) {
        if (model->items[item].types[k].type == type)
            return &model->items[item].types[k];
    }
    return NULL;
}

// The header's rules for the writers, in its order of words: STALE, then the item.
static enum pasteboard_status model_add(struct model *model, int64_t change_count)
{
    if (change_count != model->change_count)
        return PASTEBOARD_STALE;
    model->items[model->count].count = 0;
    model->count++;
    return PASTEBOARD_OK;
}

static enum pasteboard_status model_put(struct model *model, int64_t change_count, int item,
                                        int type, const unsigned char *data, size_t length,
                                        bool promised)
{
    if (change_count != model->change_count)
        return PASTEBOARD_STALE;
    if (item >= model->count)
        return PASTEBOARD_INVALID;
    struct model_type *slot = model_find(model, item, type);
    if (slot == NULL) {
        slot = &model->items[item].types[model->items[item].count++];
        slot->type = type;
    }
    slot->promised = promised;
    slot->length = length;
    if (length != 0)
        memcpy(slot->data, data, length);
    return PASTEBOARD_OK;
}

// Everything a reader can see, against the model.
static void compare(const struct pasteboard *pasteboard, struct model *model)
{
    CHECK(pasteboard_change_count(pasteboard) == model->change_count);
    CHECK(pasteboard_item_count(pasteboard) == (size_t)model->count);

    int united[POOL], united_count = 0, first_item[POOL];
    for (int t = 0; t < POOL; t++)
        first_item[t] = -1;

    for (int i = 0; i < model->count; i++) {
        struct model_item *item = &model->items[i];
        CHECK(pasteboard_item_type_count(pasteboard, (size_t)i) == (size_t)item->count);
        for (int k = 0; k < item->count; k++) {
            int t = item->types[k].type;
            size_t length = 99;
            const char *bytes = pasteboard_item_type(pasteboard, (size_t)i, (size_t)k, &length);
            CHECK(same(bytes, length, pool[t].bytes, pool[t].length));
            if (first_item[t] < 0) {
                first_item[t] = i;
                united[united_count++] = t;
            }
        }
        CHECK(pasteboard_item_type(pasteboard, (size_t)i, (size_t)item->count, NULL) == NULL);
        for (int t = 0; t < POOL; t++) {
            const void *bytes = &state;
            size_t length = 99;
            bool promised = true;
            enum pasteboard_status status = pasteboard_data(
                pasteboard, (size_t)i, pool[t].bytes, pool[t].length, &bytes, &length, &promised);
            const struct model_type *slot = model_find(model, i, t);
            if (slot == NULL)
                CHECK(status == PASTEBOARD_NOT_FOUND);
            else if (slot->promised)
                CHECK(status == PASTEBOARD_OK && promised && bytes == NULL && length == 0);
            else
                CHECK(status == PASTEBOARD_OK && !promised && length == slot->length &&
                      (length == 0 || (bytes != NULL && memcmp(bytes, slot->data, length) == 0)));
        }
    }
    CHECK(pasteboard_item_type_count(pasteboard, (size_t)model->count) == 0);
    CHECK(pasteboard_item_type(pasteboard, (size_t)model->count, 0, NULL) == NULL);
    CHECK(pasteboard_data(pasteboard, (size_t)model->count, T("a"), NULL, NULL, NULL) ==
          PASTEBOARD_INVALID);

    CHECK(pasteboard_type_count(pasteboard) == (size_t)united_count);
    for (int u = 0; u < united_count; u++) {
        size_t length = 99;
        const char *bytes = pasteboard_type(pasteboard, (size_t)u, &length);
        CHECK(same(bytes, length, pool[united[u]].bytes, pool[united[u]].length));
    }
    CHECK(pasteboard_type(pasteboard, (size_t)united_count, NULL) == NULL);
    for (int t = 0; t < POOL; t++) {
        size_t item = 77777;
        bool found =
            pasteboard_first_item_with_type(pasteboard, pool[t].bytes, pool[t].length, &item);
        CHECK(found == (first_item[t] >= 0));
        CHECK(item == (found ? (size_t)first_item[t] : 77777));
    }
}

// --- One operation on both, with the allocation that may fail in it ---------------------------

// An operation that ran out of memory must have been made to, must have changed nothing,
// and must work when tried again (only one allocation fails per countdown).
#define WITH_RETRY(status, call)                                                                   \
    do {                                                                                           \
        bool before = failing_happened;                                                            \
        failing_happened = false;                                                                  \
        (status) = (call);                                                                         \
        if ((status) == PASTEBOARD_NO_MEMORY) {                                                    \
            CHECK(failing_happened);                                                               \
            compare(pasteboard, model);                                                            \
            (status) = (call);                                                                     \
        }                                                                                          \
        failing_happened = failing_happened || before;                                             \
    } while (0)

static void both_clear(struct pasteboard *pasteboard, struct model *model)
{
    model->change_count++;
    model->count = 0;
    CHECK(pasteboard_clear(pasteboard) == model->change_count);
    compare(pasteboard, model);
}

static void both_add(struct pasteboard *pasteboard, struct model *model, int64_t change_count)
{
    size_t index = 77777;
    enum pasteboard_status status;
    int place = model->count;
    WITH_RETRY(status, pasteboard_add_item(pasteboard, change_count, &index));
    enum pasteboard_status expected = model_add(model, change_count);
    CHECK(status == expected);
    CHECK(index == (expected == PASTEBOARD_OK ? (size_t)place : 77777));
    compare(pasteboard, model);
}

// The store gets the type and the data in buffers that are overwritten afterwards, so a
// store that kept the caller's pointer instead of a copy is found out.
static void both_put(struct pasteboard *pasteboard, struct model *model, int64_t change_count,
                     int item, int type, const unsigned char *data, size_t length, bool promised)
{
    char type_buffer[PASTEBOARD_TYPE_LENGTH_MAX];
    unsigned char data_buffer[DATA_MAX];
    memcpy(type_buffer, pool[type].bytes, pool[type].length);
    if (length != 0)
        memcpy(data_buffer, data, length);
    enum pasteboard_status status;
    if (promised)
        WITH_RETRY(status, pasteboard_promise(pasteboard, change_count, (size_t)item, type_buffer,
                                              pool[type].length));
    else
        WITH_RETRY(status, pasteboard_set_data(pasteboard, change_count, (size_t)item, type_buffer,
                                               pool[type].length, data_buffer, length));
    memset(type_buffer, '#', sizeof type_buffer);
    memset(data_buffer, '#', sizeof data_buffer);
    CHECK(status == model_put(model, change_count, item, type, data, length, promised));
    compare(pasteboard, model);
}

static void both_set(struct pasteboard *pasteboard, struct model *model, int item, int type,
                     const char *text)
{
    both_put(pasteboard, model, model->change_count, item, type, (const unsigned char *)text,
             strlen(text), false);
}

static void both_promise(struct pasteboard *pasteboard, struct model *model, int item, int type)
{
    both_put(pasteboard, model, model->change_count, item, type, NULL, 0, true);
}

// --- Directed: the header's sentences one by one ----------------------------------------------

static bool data_is(const struct pasteboard *pasteboard, size_t item, const char *type,
                    size_t type_length, const char *expected, size_t expected_length)
{
    const void *bytes = &state;
    size_t length = 99;
    bool promised = true;
    if (pasteboard_data(pasteboard, item, type, type_length, &bytes, &length, &promised) !=
        PASTEBOARD_OK)
        return false;
    return !promised && length == expected_length &&
           (length == 0 || (bytes != NULL && memcmp(bytes, expected, length) == 0));
}

static bool is_promised(const struct pasteboard *pasteboard, size_t item, const char *type,
                        size_t type_length)
{
    const void *bytes = &state;
    size_t length = 99;
    bool promised = false;
    return pasteboard_data(pasteboard, item, type, type_length, &bytes, &length, &promised) ==
               PASTEBOARD_OK &&
           promised && bytes == NULL && length == 0;
}

static bool item_type_is(const struct pasteboard *pasteboard, size_t item, size_t index,
                         const char *expected, size_t expected_length)
{
    size_t length = 99;
    const char *bytes = pasteboard_item_type(pasteboard, item, index, &length);
    return same(bytes, length, expected, expected_length);
}

static bool type_is(const struct pasteboard *pasteboard, size_t index, const char *expected,
                    size_t expected_length)
{
    size_t length = 99;
    const char *bytes = pasteboard_type(pasteboard, index, &length);
    return same(bytes, length, expected, expected_length);
}

static void fresh_and_counts(void)
{
    pasteboard_destroy(NULL);

    struct pasteboard *p = pasteboard_create();
    CHECK(p != NULL);
    CHECK(pasteboard_change_count(p) == 0);
    CHECK(pasteboard_item_count(p) == 0);
    CHECK(pasteboard_type_count(p) == 0);
    size_t length = 99;
    CHECK(pasteboard_type(p, 0, &length) == NULL);
    CHECK(length == 0); // reading: no type, no length
    CHECK(pasteboard_item_type_count(p, 0) == 0);
    length = 99;
    CHECK(pasteboard_item_type(p, 0, 0, &length) == NULL);
    CHECK(length == 0);
    CHECK(pasteboard_data(p, 0, T("a"), NULL, NULL, NULL) == PASTEBOARD_INVALID);
    size_t item = 5;
    CHECK(!pasteboard_first_item_with_type(p, T("a"), &item));
    CHECK(item == 5);

    // A new pasteboard may be written with count 0, before any clear.
    size_t index = 9;
    CHECK(pasteboard_add_item(p, 0, &index) == PASTEBOARD_OK && index == 0);
    CHECK(pasteboard_set_data(p, 0, 0, T("a"), "1", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_promise(p, 0, 0, T("b")) == PASTEBOARD_OK);
    CHECK(pasteboard_change_count(p) == 0); // no writer but clear moves it

    CHECK(pasteboard_clear(p) == 1);
    CHECK(pasteboard_change_count(p) == 1);
    CHECK(pasteboard_item_count(p) == 0);
    CHECK(pasteboard_type_count(p) == 0);
    CHECK(pasteboard_type(p, 0, NULL) == NULL);
    CHECK(!pasteboard_first_item_with_type(p, T("a"), NULL));
    CHECK(pasteboard_data(p, 0, T("a"), NULL, NULL, NULL) == PASTEBOARD_INVALID);

    // STALE for the three writers, with the count before and with one not given yet, and
    // nothing is written.
    for (int64_t stale = 0; stale <= 2; stale += 2) {
        index = 9;
        CHECK(pasteboard_add_item(p, stale, &index) == PASTEBOARD_STALE);
        CHECK(index == 9); // reading: *index is written on OK only
        CHECK(pasteboard_item_count(p) == 0);
    }
    CHECK(pasteboard_add_item(p, 1, &index) == PASTEBOARD_OK && index == 0);
    CHECK(pasteboard_add_item(p, 1, NULL) == PASTEBOARD_OK); // reading: index may be NULL
    CHECK(pasteboard_item_count(p) == 2);
    for (int64_t stale = -1; stale <= 2; stale++) {
        if (stale == 1)
            continue;
        CHECK(pasteboard_set_data(p, stale, 0, T("a"), "1", 1) == PASTEBOARD_STALE);
        CHECK(pasteboard_promise(p, stale, 0, T("a")) == PASTEBOARD_STALE);
        // reading: STALE comes before INVALID, the writer has lost the pasteboard whatever
        // else is wrong.
        CHECK(pasteboard_set_data(p, stale, 7, NULL, 0, NULL, 1) == PASTEBOARD_STALE);
        CHECK(pasteboard_promise(p, stale, 7, NULL, 0) == PASTEBOARD_STALE);
    }
    CHECK(pasteboard_item_type_count(p, 0) == 0);
    CHECK(pasteboard_type_count(p) == 0);
    CHECK(pasteboard_change_count(p) == 1); // refused writers do not move it either

    // A clear of an empty pasteboard counts too, and the earlier writer is then stale.
    CHECK(pasteboard_clear(p) == 2);
    CHECK(pasteboard_clear(p) == 3);
    CHECK(pasteboard_change_count(p) == 3);
    CHECK(pasteboard_add_item(p, 1, NULL) == PASTEBOARD_STALE);
    CHECK(pasteboard_add_item(p, 2, NULL) == PASTEBOARD_STALE);
    CHECK(pasteboard_add_item(p, 3, &index) == PASTEBOARD_OK && index == 0);
    CHECK(pasteboard_change_count(p) == 3);
    pasteboard_destroy(p);
}

static void order_and_promises(void)
{
    struct pasteboard *p = pasteboard_create();
    CHECK(p != NULL);
    int64_t count = pasteboard_clear(p);
    CHECK(count == 1);
    CHECK(pasteboard_add_item(p, count, NULL) == PASTEBOARD_OK);

    CHECK(pasteboard_set_data(p, count, 0, T("A"), T("one")) == PASTEBOARD_OK);
    CHECK(pasteboard_set_data(p, count, 0, T("B"), T("two")) == PASTEBOARD_OK);
    CHECK(pasteboard_promise(p, count, 0, T("C")) == PASTEBOARD_OK);
    CHECK(pasteboard_item_type_count(p, 0) == 3);
    CHECK(data_is(p, 0, T("A"), T("one")));
    CHECK(data_is(p, 0, T("B"), T("two")));
    CHECK(is_promised(p, 0, T("C")));

    // New data, longer and shorter: the type keeps its place.
    CHECK(pasteboard_set_data(p, count, 0, T("A"), T("a longer one")) == PASTEBOARD_OK);
    CHECK(data_is(p, 0, T("A"), T("a longer one")));
    CHECK(pasteboard_set_data(p, count, 0, T("A"), T("1")) == PASTEBOARD_OK);
    CHECK(data_is(p, 0, T("A"), T("1")));
    // Data, then a promise: the data is lost. Then data again.
    CHECK(pasteboard_promise(p, count, 0, T("B")) == PASTEBOARD_OK);
    CHECK(is_promised(p, 0, T("B")));
    CHECK(pasteboard_promise(p, count, 0, T("B")) == PASTEBOARD_OK);
    CHECK(is_promised(p, 0, T("B")));
    CHECK(pasteboard_set_data(p, count, 0, T("B"), T("kept")) == PASTEBOARD_OK);
    CHECK(data_is(p, 0, T("B"), T("kept")));
    // A promise, then the data it promised.
    CHECK(pasteboard_set_data(p, count, 0, T("C"), T("brought")) == PASTEBOARD_OK);
    CHECK(data_is(p, 0, T("C"), T("brought")));
    CHECK(pasteboard_item_type_count(p, 0) == 3);
    CHECK(item_type_is(p, 0, 0, T("A")));
    CHECK(item_type_is(p, 0, 1, T("B")));
    CHECK(item_type_is(p, 0, 2, T("C")));
    CHECK(pasteboard_item_type(p, 0, 3, NULL) == NULL);
    CHECK(pasteboard_type_count(p) == 3);

    // Empty data is data, whatever `bytes` is, and is not a promise.
    const void *bytes = &state;
    size_t length = 99;
    bool promised = true;
    CHECK(pasteboard_set_data(p, count, 0, T("E"), NULL, 0) == PASTEBOARD_OK);
    CHECK(pasteboard_data(p, 0, T("E"), &bytes, &length, &promised) == PASTEBOARD_OK);
    CHECK(!promised && length == 0);
    CHECK(pasteboard_set_data(p, count, 0, T("A"), "ignored", 0) == PASTEBOARD_OK);
    promised = true;
    length = 99;
    CHECK(pasteboard_data(p, 0, T("A"), &bytes, &length, &promised) == PASTEBOARD_OK);
    CHECK(!promised && length == 0);
    CHECK(pasteboard_promise(p, count, 0, T("E")) == PASTEBOARD_OK);
    CHECK(is_promised(p, 0, T("E")));
    CHECK(pasteboard_set_data(p, count, 0, T("E"), "", 0) == PASTEBOARD_OK);
    CHECK(data_is(p, 0, T("E"), "", 0));
    CHECK(item_type_is(p, 0, 0, T("A")) && item_type_is(p, 0, 3, T("E")));

    // reading: data of some length with no bytes cannot be copied: INVALID, nothing changes.
    CHECK(pasteboard_set_data(p, count, 0, T("B"), NULL, 4) == PASTEBOARD_INVALID);
    CHECK(pasteboard_set_data(p, count, 0, T("N"), NULL, 4) == PASTEBOARD_INVALID);
    CHECK(data_is(p, 0, T("B"), T("kept")));
    CHECK(pasteboard_item_type_count(p, 0) == 4);

    // The answers of pasteboard_data. reading: what is not given is NULL, 0 and false, and
    // any of the three places for the answer may be left out.
    bytes = &state;
    length = 99;
    promised = true;
    CHECK(pasteboard_data(p, 0, T("Z"), &bytes, &length, &promised) == PASTEBOARD_NOT_FOUND);
    CHECK(bytes == NULL && length == 0 && !promised);
    bytes = &state;
    length = 99;
    promised = true;
    CHECK(pasteboard_data(p, 1, T("B"), &bytes, &length, &promised) == PASTEBOARD_INVALID);
    CHECK(bytes == NULL && length == 0 && !promised);
    CHECK(pasteboard_data(p, SIZE_MAX, T("B"), NULL, NULL, NULL) == PASTEBOARD_INVALID);
    CHECK(pasteboard_data(p, 0, T("B"), NULL, NULL, NULL) == PASTEBOARD_OK);
    CHECK(pasteboard_data(p, 0, T("Z"), NULL, NULL, NULL) == PASTEBOARD_NOT_FOUND);
    CHECK(pasteboard_item_type(p, 0, 1, NULL) != NULL);
    CHECK(pasteboard_item_type(p, 1, 0, NULL) == NULL);
    CHECK(pasteboard_item_type(p, SIZE_MAX, SIZE_MAX, NULL) == NULL);
    CHECK(pasteboard_item_type_count(p, SIZE_MAX) == 0);
    CHECK(pasteboard_type(p, SIZE_MAX, NULL) == NULL);
    CHECK(pasteboard_type(p, 0, NULL) != NULL);

    // An item past the end, for the writers.
    CHECK(pasteboard_set_data(p, count, 1, T("A"), "1", 1) == PASTEBOARD_INVALID);
    CHECK(pasteboard_promise(p, count, 1, T("A")) == PASTEBOARD_INVALID);
    CHECK(pasteboard_set_data(p, count, SIZE_MAX, T("A"), "1", 1) == PASTEBOARD_INVALID);
    CHECK(pasteboard_promise(p, count, SIZE_MAX, T("A")) == PASTEBOARD_INVALID);
    CHECK(pasteboard_item_count(p) == 1);
    pasteboard_destroy(p);
}

static void union_of_types(void)
{
    struct pasteboard *p = pasteboard_create();
    CHECK(p != NULL);
    int64_t count = pasteboard_clear(p);
    for (int i = 0; i < 3; i++)
        CHECK(pasteboard_add_item(p, count, NULL) == PASTEBOARD_OK);
    size_t item = 9;

    // Written from the last item to the first; the walk goes from the first to the last.
    CHECK(pasteboard_set_data(p, count, 2, T("W"), "2", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_set_data(p, count, 1, T("Y"), "1", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_promise(p, count, 1, T("Z")) == PASTEBOARD_OK);
    CHECK(pasteboard_type_count(p) == 3);
    CHECK(type_is(p, 0, T("Y")) && type_is(p, 1, T("Z")) && type_is(p, 2, T("W")));
    CHECK(pasteboard_first_item_with_type(p, T("Z"), &item) && item == 1);
    CHECK(pasteboard_first_item_with_type(p, T("W"), &item) && item == 2);

    CHECK(pasteboard_set_data(p, count, 0, T("X"), "0", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_type_count(p) == 4);
    CHECK(type_is(p, 0, T("X")) && type_is(p, 1, T("Y")) && type_is(p, 2, T("Z")) &&
          type_is(p, 3, T("W")));
    // A type an earlier item now has too is met there first.
    CHECK(pasteboard_promise(p, count, 0, T("Z")) == PASTEBOARD_OK);
    CHECK(pasteboard_type_count(p) == 4);
    CHECK(type_is(p, 0, T("X")) && type_is(p, 1, T("Z")) && type_is(p, 2, T("Y")) &&
          type_is(p, 3, T("W")));
    CHECK(pasteboard_first_item_with_type(p, T("Z"), &item) && item == 0);
    CHECK(pasteboard_set_data(p, count, 0, T("W"), "0", 1) == PASTEBOARD_OK);
    CHECK(type_is(p, 0, T("X")) && type_is(p, 1, T("Z")) && type_is(p, 2, T("W")) &&
          type_is(p, 3, T("Y")));
    CHECK(pasteboard_first_item_with_type(p, T("W"), &item) && item == 0);
    // A later item that gets a type changes nothing; nor does new data.
    CHECK(pasteboard_set_data(p, count, 2, T("X"), "2", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_set_data(p, count, 2, T("Y"), "2", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_set_data(p, count, 1, T("Y"), "again", 5) == PASTEBOARD_OK);
    CHECK(pasteboard_type_count(p) == 4);
    CHECK(type_is(p, 0, T("X")) && type_is(p, 1, T("Z")) && type_is(p, 2, T("W")) &&
          type_is(p, 3, T("Y")));
    CHECK(pasteboard_type(p, 4, NULL) == NULL);
    CHECK(pasteboard_first_item_with_type(p, T("Y"), &item) && item == 1);
    CHECK(pasteboard_first_item_with_type(p, T("X"), NULL)); // reading: item may be NULL
    item = 9;
    CHECK(!pasteboard_first_item_with_type(p, T("V"), &item) && item == 9);
    // Each item keeps its own order and its own data.
    CHECK(item_type_is(p, 2, 0, T("W")) && item_type_is(p, 2, 1, T("X")) &&
          item_type_is(p, 2, 2, T("Y")));
    CHECK(data_is(p, 0, T("W"), "0", 1) && data_is(p, 2, T("W"), "2", 1));
    CHECK(data_is(p, 1, T("Y"), "again", 5) && data_is(p, 2, T("Y"), "2", 1));
    CHECK(is_promised(p, 0, T("Z")) && is_promised(p, 1, T("Z")));

    // After a clear the union starts again.
    count = pasteboard_clear(p);
    CHECK(pasteboard_type_count(p) == 0);
    CHECK(!pasteboard_first_item_with_type(p, T("X"), NULL));
    CHECK(pasteboard_add_item(p, count, NULL) == PASTEBOARD_OK);
    CHECK(pasteboard_set_data(p, count, 0, T("Y"), "n", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_type_count(p) == 1 && type_is(p, 0, T("Y")));
    pasteboard_destroy(p);
}

static void type_names(void)
{
    struct pasteboard *p = pasteboard_create();
    CHECK(p != NULL);
    int64_t count = pasteboard_clear(p);
    CHECK(pasteboard_add_item(p, count, NULL) == PASTEBOARD_OK);
    size_t item = 9;
    static char over[PASTEBOARD_TYPE_LENGTH_MAX + 1];
    memset(over, 'x', sizeof over);

    // No type, and an empty one, with every combination of the two arguments.
    CHECK(pasteboard_set_data(p, count, 0, NULL, 0, "1", 1) == PASTEBOARD_INVALID);
    CHECK(pasteboard_set_data(p, count, 0, NULL, 3, "1", 1) == PASTEBOARD_INVALID);
    CHECK(pasteboard_set_data(p, count, 0, "abc", 0, "1", 1) == PASTEBOARD_INVALID);
    CHECK(pasteboard_promise(p, count, 0, NULL, 0) == PASTEBOARD_INVALID);
    CHECK(pasteboard_promise(p, count, 0, NULL, 3) == PASTEBOARD_INVALID);
    CHECK(pasteboard_promise(p, count, 0, "abc", 0) == PASTEBOARD_INVALID);
    CHECK(pasteboard_data(p, 0, NULL, 0, NULL, NULL, NULL) == PASTEBOARD_INVALID);
    CHECK(pasteboard_data(p, 0, NULL, 3, NULL, NULL, NULL) == PASTEBOARD_INVALID);
    CHECK(pasteboard_data(p, 0, "abc", 0, NULL, NULL, NULL) == PASTEBOARD_INVALID);
    CHECK(!pasteboard_first_item_with_type(p, NULL, 0, &item));
    CHECK(!pasteboard_first_item_with_type(p, NULL, 3, &item));
    CHECK(!pasteboard_first_item_with_type(p, "abc", 0, &item));
    CHECK(item == 9);
    CHECK(pasteboard_item_type_count(p, 0) == 0);

    // One byte more than the longest type. reading: for the readers too it is INVALID (a
    // limit passed) and not NOT_FOUND; for the search, which has one answer for "no", false.
    CHECK(pasteboard_set_data(p, count, 0, over, sizeof over, "1", 1) == PASTEBOARD_INVALID);
    CHECK(pasteboard_promise(p, count, 0, over, sizeof over) == PASTEBOARD_INVALID);
    CHECK(pasteboard_set_data(p, count, 0, over, SIZE_MAX, "1", 1) == PASTEBOARD_INVALID);
    CHECK(pasteboard_promise(p, count, 0, over, SIZE_MAX) == PASTEBOARD_INVALID);
    CHECK(pasteboard_data(p, 0, over, sizeof over, NULL, NULL, NULL) == PASTEBOARD_INVALID);
    CHECK(pasteboard_data(p, 0, over, SIZE_MAX, NULL, NULL, NULL) == PASTEBOARD_INVALID);
    CHECK(!pasteboard_first_item_with_type(p, over, sizeof over, &item));
    CHECK(pasteboard_item_type_count(p, 0) == 0 && pasteboard_type_count(p) == 0);

    // The longest: two that differ in the last byte, and the prefix one byte shorter.
    CHECK(pasteboard_set_data(p, count, 0, longest, sizeof longest, "L", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_data(p, 0, longest2, sizeof longest2, NULL, NULL, NULL) ==
          PASTEBOARD_NOT_FOUND);
    CHECK(pasteboard_data(p, 0, longest, sizeof longest - 1, NULL, NULL, NULL) ==
          PASTEBOARD_NOT_FOUND);
    CHECK(pasteboard_promise(p, count, 0, longest2, sizeof longest2) == PASTEBOARD_OK);
    CHECK(pasteboard_set_data(p, count, 0, longest, sizeof longest - 1, "S", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_item_type_count(p, 0) == 3);
    CHECK(item_type_is(p, 0, 0, longest, sizeof longest));
    CHECK(item_type_is(p, 0, 1, longest2, sizeof longest2));
    CHECK(item_type_is(p, 0, 2, longest, sizeof longest - 1));
    CHECK(data_is(p, 0, longest, sizeof longest, "L", 1));
    CHECK(is_promised(p, 0, longest2, sizeof longest2));
    CHECK(data_is(p, 0, longest, sizeof longest - 1, "S", 1));
    CHECK(pasteboard_first_item_with_type(p, longest2, sizeof longest2, &item) && item == 0);

    // Zero bytes are bytes, a prefix is another type, and so is another case.
    CHECK(pasteboard_add_item(p, count, NULL) == PASTEBOARD_OK);
    CHECK(pasteboard_set_data(p, count, 1, T("a"), "1", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_data(p, 1, T("a\0"), NULL, NULL, NULL) == PASTEBOARD_NOT_FOUND);
    CHECK(pasteboard_data(p, 1, T("A"), NULL, NULL, NULL) == PASTEBOARD_NOT_FOUND);
    CHECK(pasteboard_data(p, 1, "ab", 1, NULL, NULL, NULL) == PASTEBOARD_OK); // length rules
    CHECK(pasteboard_set_data(p, count, 1, T("a\0"), "2", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_set_data(p, count, 1, T("a\0b"), "3", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_set_data(p, count, 1, T("a\0c"), "4", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_set_data(p, count, 1, T("\0"), "5", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_set_data(p, count, 1, T("\0\0"), "6", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_set_data(p, count, 1, T("ab"), "7", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_set_data(p, count, 1, T("A"), "8", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_item_type_count(p, 1) == 8);
    CHECK(data_is(p, 1, T("a"), "1", 1) && data_is(p, 1, T("a\0"), "2", 1));
    CHECK(data_is(p, 1, T("a\0b"), "3", 1) && data_is(p, 1, T("a\0c"), "4", 1));
    CHECK(data_is(p, 1, T("\0"), "5", 1) && data_is(p, 1, T("\0\0"), "6", 1));
    CHECK(data_is(p, 1, T("ab"), "7", 1) && data_is(p, 1, T("A"), "8", 1));
    CHECK(item_type_is(p, 1, 1, T("a\0")) && item_type_is(p, 1, 4, T("\0")));
    CHECK(pasteboard_type_count(p) == 11);
    CHECK(type_is(p, 3, T("a")) && type_is(p, 6, T("a\0c")) && type_is(p, 8, T("\0\0")));
    CHECK(pasteboard_first_item_with_type(p, T("\0"), &item) && item == 1);
    CHECK(!pasteboard_first_item_with_type(p, T("\0\0\0"), &item));
    // Data holds zero bytes as well.
    CHECK(pasteboard_set_data(p, count, 1, T("a"), T("\0x\0")) == PASTEBOARD_OK);
    CHECK(data_is(p, 1, T("a"), T("\0x\0")));
    pasteboard_destroy(p);
}

// What a reader was given stays good while nothing changes the pasteboard. reading: a
// writer that is refused (STALE, INVALID) has not changed it.
static void pointers_stay(void)
{
    struct pasteboard *p = pasteboard_create();
    CHECK(p != NULL);
    int64_t count = pasteboard_clear(p);
    CHECK(pasteboard_add_item(p, count, NULL) == PASTEBOARD_OK);
    CHECK(pasteboard_add_item(p, count, NULL) == PASTEBOARD_OK);
    CHECK(pasteboard_set_data(p, count, 0, T("public.png"), T("picture")) == PASTEBOARD_OK);
    CHECK(pasteboard_set_data(p, count, 1, T("public.html"), T("<p>")) == PASTEBOARD_OK);
    CHECK(pasteboard_promise(p, count, 1, T("public.png")) == PASTEBOARD_OK);

    size_t item_length = 0, union_length = 0, data_length = 0;
    bool promised = true;
    const void *data = NULL;
    const char *item_type = pasteboard_item_type(p, 1, 0, &item_length);
    const char *union_type = pasteboard_type(p, 1, &union_length);
    CHECK(pasteboard_data(p, 0, T("public.png"), &data, &data_length, &promised) == PASTEBOARD_OK);

    for (int round = 0; round < 200; round++) {
        size_t length, item;
        const void *bytes;
        (void)pasteboard_change_count(p);
        (void)pasteboard_item_count(p);
        (void)pasteboard_type_count(p);
        (void)pasteboard_item_type_count(p, (size_t)round % 3);
        (void)pasteboard_item_type(p, (size_t)round % 3, (size_t)round % 2, &length);
        (void)pasteboard_type(p, (size_t)round % 3, &length);
        (void)pasteboard_data(p, (size_t)round % 3, T("public.html"), &bytes, &length, &promised);
        (void)pasteboard_data(p, 1, T("public.png"), &bytes, &length, &promised);
        (void)pasteboard_first_item_with_type(p, T("public.html"), &item);
        (void)pasteboard_first_item_with_type(p, T("none"), &item);
        (void)pasteboard_add_item(p, count + 1, NULL);
        (void)pasteboard_set_data(p, count - 1, 0, T("public.png"), T("other"));
        (void)pasteboard_promise(p, count + 1, 1, T("public.html"));
        (void)pasteboard_set_data(p, count, 2, T("public.png"), T("other"));
        (void)pasteboard_promise(p, count, 0, NULL, 0);
    }
    CHECK(same(item_type, item_length, T("public.html")));
    CHECK(same(union_type, union_length, T("public.html")));
    CHECK(data_length == 7 && memcmp(data, "picture", 7) == 0);
    CHECK(pasteboard_item_type(p, 1, 0, NULL) == item_type);
    CHECK(pasteboard_type(p, 1, NULL) == union_type);
    pasteboard_destroy(p);
}

// --- The limits -------------------------------------------------------------------------------

static void numbered(char name[4], size_t number) // four bytes, most of them zero
{
    name[0] = (char)(number & 0xff);
    name[1] = (char)((number >> 8) & 0xff);
    name[2] = (char)((number >> 16) & 0xff);
    name[3] = 't';
}

static void most_items(void)
{
    struct pasteboard *p = pasteboard_create();
    CHECK(p != NULL);
    int64_t count = pasteboard_clear(p);
    char name[4];
    for (size_t i = 0; i < PASTEBOARD_ITEMS_MAX; i++) {
        size_t index = SIZE_MAX;
        CHECK(pasteboard_add_item(p, count, &index) == PASTEBOARD_OK && index == i);
    }
    CHECK(pasteboard_item_count(p) == 65536);
    size_t index = 5;
    CHECK(pasteboard_add_item(p, count, &index) == PASTEBOARD_INVALID && index == 5);
    CHECK(pasteboard_add_item(p, count, NULL) == PASTEBOARD_INVALID);
    CHECK(pasteboard_add_item(p, count - 1, NULL) == PASTEBOARD_STALE);
    CHECK(pasteboard_item_count(p) == 65536);
    CHECK(pasteboard_set_data(p, count, 65536, T("a"), "1", 1) == PASTEBOARD_INVALID);

    // A type of its own for every item, given from the last item to the first, so each one
    // goes in front of all the others in the union.
    for (size_t i = PASTEBOARD_ITEMS_MAX; i-- > 0;) {
        numbered(name, i);
        CHECK(pasteboard_set_data(p, count, i, name, 4, name, 3) == PASTEBOARD_OK);
    }
    CHECK(pasteboard_type_count(p) == 65536);
    for (size_t i = 0; i < PASTEBOARD_ITEMS_MAX; i++) {
        numbered(name, i);
        CHECK(type_is(p, i, name, 4));
        CHECK(item_type_is(p, i, 0, name, 4));
        CHECK(data_is(p, i, name, 4, name, 3));
        size_t item = SIZE_MAX;
        CHECK(pasteboard_first_item_with_type(p, name, 4, &item) && item == i);
    }
    // One type for the last item, then for item 1 too: second in item 1, so third of all.
    CHECK(pasteboard_promise(p, count, 65535, T("shared")) == PASTEBOARD_OK);
    CHECK(pasteboard_type_count(p) == 65537);
    CHECK(type_is(p, 65536, T("shared")));
    CHECK(pasteboard_promise(p, count, 1, T("shared")) == PASTEBOARD_OK);
    CHECK(pasteboard_type_count(p) == 65537);
    CHECK(type_is(p, 2, T("shared")));
    numbered(name, 1);
    CHECK(type_is(p, 1, name, 4));
    numbered(name, 2);
    CHECK(type_is(p, 3, name, 4));
    numbered(name, 65535);
    CHECK(type_is(p, 65536, name, 4));
    size_t item = 0;
    CHECK(pasteboard_first_item_with_type(p, T("shared"), &item) && item == 1);

    // The limit is of one set of contents: after a clear there is room again.
    count = pasteboard_clear(p);
    CHECK(pasteboard_item_count(p) == 0 && pasteboard_type_count(p) == 0);
    CHECK(pasteboard_add_item(p, count, &index) == PASTEBOARD_OK && index == 0);
    pasteboard_destroy(p);
}

static void most_types(void)
{
    struct pasteboard *p = pasteboard_create();
    CHECK(p != NULL);
    int64_t count = pasteboard_clear(p);
    CHECK(pasteboard_add_item(p, count, NULL) == PASTEBOARD_OK);
    CHECK(pasteboard_add_item(p, count, NULL) == PASTEBOARD_OK);
    char name[4];
    for (size_t t = 0; t < PASTEBOARD_TYPES_MAX; t++) {
        numbered(name, t);
        if (t % 2 == 0)
            CHECK(pasteboard_set_data(p, count, 1, name, 4, name, 4) == PASTEBOARD_OK);
        else
            CHECK(pasteboard_promise(p, count, 1, name, 4) == PASTEBOARD_OK);
    }
    CHECK(pasteboard_item_type_count(p, 1) == 1024);
    CHECK(pasteboard_type_count(p) == 1024);

    // No 1025th type, by either writer; the types it has can still be written.
    CHECK(pasteboard_set_data(p, count, 1, T("more"), "1", 1) == PASTEBOARD_INVALID);
    CHECK(pasteboard_promise(p, count, 1, T("more")) == PASTEBOARD_INVALID);
    CHECK(pasteboard_item_type_count(p, 1) == 1024);
    CHECK(pasteboard_type_count(p) == 1024);
    CHECK(pasteboard_data(p, 1, T("more"), NULL, NULL, NULL) == PASTEBOARD_NOT_FOUND);
    CHECK(!pasteboard_first_item_with_type(p, T("more"), NULL));
    numbered(name, 1023);
    CHECK(pasteboard_set_data(p, count, 1, name, 4, T("last")) == PASTEBOARD_OK);
    numbered(name, 0);
    CHECK(pasteboard_promise(p, count, 1, name, 4) == PASTEBOARD_OK);
    CHECK(pasteboard_item_type_count(p, 1) == 1024);
    for (size_t t = 0; t < PASTEBOARD_TYPES_MAX; t++) {
        numbered(name, t);
        CHECK(item_type_is(p, 1, t, name, 4));
        CHECK(type_is(p, t, name, 4));
        if (t == 1023)
            CHECK(data_is(p, 1, name, 4, T("last")));
        else if (t % 2 == 0 && t != 0)
            CHECK(data_is(p, 1, name, 4, name, 4));
        else
            CHECK(is_promised(p, 1, name, 4));
    }
    CHECK(pasteboard_item_type(p, 1, 1024, NULL) == NULL);

    // The limit is the item's: the other item takes the type, and as many of its own.
    CHECK(pasteboard_set_data(p, count, 0, T("more"), "1", 1) == PASTEBOARD_OK);
    CHECK(pasteboard_type_count(p) == 1025 && type_is(p, 0, T("more")));
    for (size_t t = PASTEBOARD_TYPES_MAX - 1; t >= 1; t--) {
        numbered(name, t);
        CHECK(pasteboard_set_data(p, count, 0, name, 4, "0", 1) == PASTEBOARD_OK);
    }
    CHECK(pasteboard_item_type_count(p, 0) == 1024);
    numbered(name, 0);
    CHECK(pasteboard_set_data(p, count, 0, name, 4, "0", 1) == PASTEBOARD_INVALID);
    CHECK(pasteboard_type_count(p) == 1025);
    // Item 0 has "more", then 1023 down to 1; item 1 is met first only for type 0.
    CHECK(type_is(p, 0, T("more")));
    for (size_t t = 1; t < PASTEBOARD_TYPES_MAX; t++) {
        numbered(name, PASTEBOARD_TYPES_MAX - t);
        CHECK(type_is(p, t, name, 4));
        size_t item = 9;
        CHECK(pasteboard_first_item_with_type(p, name, 4, &item) && item == 0);
    }
    numbered(name, 0);
    CHECK(type_is(p, 1024, name, 4));
    size_t item = 9;
    CHECK(pasteboard_first_item_with_type(p, name, 4, &item) && item == 1);
    pasteboard_destroy(p);
}

// --- The random run ---------------------------------------------------------------------------

static void random_run(void)
{
    static struct model the_model;
    struct model *model = &the_model;
    memset(model, 0, sizeof *model);
    struct pasteboard *pasteboard = pasteboard_create();
    CHECK(pasteboard != NULL);
    compare(pasteboard, model);

    for (int step = 0; step < 25000; step++) {
        unsigned char data[DATA_MAX];
        size_t length = random_below(5) == 0 ? 0 : random_below(DATA_MAX + 1);
        for (size_t i = 0; i < length; i++)
            data[i] = (unsigned char)random_below(256);
        int type = (int)random_below(POOL);
        bool promised = random_below(10) < 3;
        unsigned what = random_below(100);

        if (what < 1) {
            both_clear(pasteboard, model);
        }
        else if (what < 6) { // a writer with another count than the current one
            int64_t stale = model->change_count + (random_below(2) == 0 ? -1 : 1);
            if (random_below(3) == 0)
                both_add(pasteboard, model, stale);
            else
                both_put(pasteboard, model, stale, (int)random_below(MODEL_ITEMS), type, data,
                         length, promised);
        }
        else if (what < 10) { // an item past the end
            both_put(pasteboard, model, model->change_count, model->count + (int)random_below(3),
                     type, data, length, promised);
        }
        else if (model->count == 0 || (what < 20 && model->count < MODEL_ITEMS)) {
            both_add(pasteboard, model, model->change_count);
        }
        else {
            both_put(pasteboard, model, model->change_count,
                     (int)random_below((unsigned)model->count), type, data, length, promised);
        }
    }
    pasteboard_destroy(pasteboard);
}

// --- Every allocation failing in turn ---------------------------------------------------------

// Enough of everything to make each array and each table grow at least once, with the
// union reordered, data replaced, and contents written again after a clear.
static void script(struct pasteboard *pasteboard, struct model *model)
{
    both_clear(pasteboard, model);
    for (int i = 0; i < 3; i++)
        both_add(pasteboard, model, model->change_count);
    both_set(pasteboard, model, 2, 0, "two-zero");
    both_set(pasteboard, model, 2, 1, "two-one");
    both_promise(pasteboard, model, 1, 2);
    both_set(pasteboard, model, 0, 1, "zero-one");
    both_set(pasteboard, model, 0, 14, "the longest");
    both_promise(pasteboard, model, 0, 15);
    both_set(pasteboard, model, 0, 1, "zero-one again, longer");
    both_promise(pasteboard, model, 2, 0);
    both_set(pasteboard, model, 1, 2, "promised, then brought");
    both_set(pasteboard, model, 1, 5, "");
    both_promise(pasteboard, model, 1, 5);
    both_set(pasteboard, model, 1, 5, "x");
    both_put(pasteboard, model, model->change_count - 1, 0, 3, NULL, 0, true); // stale
    both_put(pasteboard, model, model->change_count, 3, 3, NULL, 0, true);     // no such item
    both_add(pasteboard, model, model->change_count + 1);                      // stale
    for (int t = POOL; t-- > 0;)
        both_set(pasteboard, model, 1, t, "every type, backwards");
    for (int t = 0; t < POOL; t++)
        both_put(pasteboard, model, model->change_count, 0, t, NULL, 0, t % 2 == 0);
    while (model->count < MODEL_ITEMS)
        both_add(pasteboard, model, model->change_count);
    for (int i = MODEL_ITEMS; i-- > 3;) {
        both_set(pasteboard, model, i, i, "own");
        both_promise(pasteboard, model, i, (i + 5) % POOL);
        both_set(pasteboard, model, i, (i + 9) % POOL, "third");
    }

    both_clear(pasteboard, model);
    both_add(pasteboard, model, model->change_count - 1); // the writer from before
    both_add(pasteboard, model, model->change_count);
    both_add(pasteboard, model, model->change_count);
    for (int t = 0; t < 10; t++)
        both_set(pasteboard, model, 1, t, "after the clear");
    both_promise(pasteboard, model, 0, 9);
    both_set(pasteboard, model, 0, 9, "");
    both_clear(pasteboard, model);
    both_add(pasteboard, model, model->change_count);
    both_set(pasteboard, model, 0, 4, "last");
}

static void every_allocation_fails(void)
{
    static struct model the_model;
    struct model *model = &the_model;
    long allocations = 0;
    for (long nth = 1;; nth++) {
        memset(model, 0, sizeof *model);
        failing_happened = false;
        failing_countdown = nth;
        struct pasteboard *pasteboard = pasteboard_create();
        if (pasteboard == NULL) {
            CHECK(failing_happened);
            pasteboard = pasteboard_create();
        }
        CHECK(pasteboard != NULL);
        if (pasteboard == NULL)
            break;
        compare(pasteboard, model);
        script(pasteboard, model);
        bool one_failed = failing_happened;
        failing_countdown = 0;
        pasteboard_destroy(pasteboard);
        if (!one_failed) {
            allocations = nth - 1;
            break;
        }
        if (nth >= 100000) { // a store that never stops failing
            CHECK(nth < 100000);
            break;
        }
    }
    failing_happened = false;
    // The script copies more than this many pieces of data alone, and each is an allocation.
    CHECK(allocations > 60);
}

int main(void)
{
    fill_pool();
    fresh_and_counts();
    order_and_promises();
    union_of_types();
    type_names();
    pointers_stay();
    most_items();
    most_types();
    random_run();
    every_allocation_fails();
    printf("appkit_pasteboard: %lu checks, %lu failed\n", checks, failed);
    return failed != 0;
}
