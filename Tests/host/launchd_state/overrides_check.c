/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * overrides.c: what it takes from a file, its limits, who hears of which write, and
 * random changes against a plain table. Every allocation fails in turn.
 */

#include "check.h"
#include "overrides.h"
#include "platform.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define HEAD "<?xml version=\"1.0\"?><plist version=\"1.0\">"
#define TAIL "</plist>"

/* ---- memory and log ---- */

struct memory {
    long live;
    long calls;
    long fail_at; /* from 1 */
};

static void *memory_alloc(void *ctx, size_t size)
{
    struct memory *memory = ctx;
    void *p;

    if (++memory->calls == memory->fail_at) {
        return NULL;
    }
    p = malloc(size);
    memory->live += p != NULL;
    return p;
}

static void *memory_realloc(void *ctx, void *old, size_t size)
{
    struct memory *memory = ctx;
    void *p;

    if (++memory->calls == memory->fail_at) {
        return NULL;
    }
    p = realloc(old, size);
    memory->live += p != NULL && old == NULL;
    return p;
}

static void memory_free(void *ctx, void *p)
{
    ((struct memory *)ctx)->live -= p != NULL;
    free(p);
}

static struct alloc memory_hooks(struct memory *memory)
{
    return (struct alloc){memory, memory_alloc, memory_realloc, memory_free};
}

struct lines {
    struct platform platform;
    struct log log;
    int count;
    int errors; /* of them at the level of errors */
    char last[LOG_LINE_MAX + 1];
    bool unprintable;
    uint64_t now;
};

static void line_write(void *ctx, enum log_level level, const char *line, size_t length)
{
    struct lines *lines = ctx;

    lines->count++;
    lines->errors += level == LOG_ERROR;
    memcpy(lines->last, line, length);
    lines->last[length] = '\0';
    for (size_t i = 0; i < length; i++) {
        lines->unprintable |= line[i] < ' ' || line[i] > '~';
    }
}

static uint64_t line_clock(void *ctx)
{
    return ((struct lines *)ctx)->now += 2000;
}

static void lines_init(struct lines *lines)
{
    memset(lines, 0, sizeof(*lines));
    lines->platform.ctx = lines;
    lines->platform.log_write = line_write;
    lines->platform.clock_monotonic_ms = line_clock;
    log_init(&lines->log, &lines->platform);
}

/* ---- help ---- */

static int load(struct overrides *set, const char *text)
{
    struct lines lines;

    lines_init(&lines);
    overrides_loaded(set, &lines.log, (const unsigned char *)text, strlen(text), 0);
    CHECK(!lines.unprintable);
    return lines.count;
}

static void load_error(struct overrides *set, int error)
{
    struct lines lines;

    lines_init(&lines);
    overrides_loaded(set, &lines.log, NULL, 0, error);
    CHECK_INT(lines.count, error != ENOENT);
    CHECK_INT(lines.errors, lines.count);
}

/* What is wrong with the file, and an error that is not 0 when it could not be read. */
static void check_problem(const struct overrides *set, const char *part, int want)
{
    int error = -1;
    const char *problem = overrides_problem(set, &error);

    CHECK((problem == NULL) == (part == NULL));
    CHECK(problem == NULL || part == NULL || strstr(problem, part) != NULL);
    CHECK_INT(error, want);
}

struct listing {
    size_t count;
    size_t stop_at;
    bool sorted;
    char last[LABEL_MAX];
};

static bool list_one(void *ctx, const char *label, bool enabled)
{
    struct listing *list = ctx;

    (void)enabled;
    if (list->count != 0 && strcmp(list->last, label) >= 0) {
        list->sorted = false;
    }
    strcpy(list->last, label);
    return ++list->count != list->stop_at;
}

static size_t count_labels(const struct overrides *set)
{
    struct listing list = {.sorted = true};

    overrides_each(set, list_one, &list);
    CHECK(list.sorted);
    return list.count;
}

struct ear {
    struct override_waiter waiter;
    int called;
    int error;
};

static void hear(struct override_waiter *waiter, int error)
{
    struct ear *ear = (struct ear *)(void *)waiter;

    ear->called++;
    ear->error = error;
}

static struct override_waiter *listen(struct ear *ear)
{
    *ear = (struct ear){.waiter.done = hear};
    return &ear->waiter;
}

/* Makes the next write, which has to be there, and gives its text. */
static char *write_start(struct overrides *set, const struct alloc *mem, bool want_aside)
{
    unsigned char *bytes = NULL;
    size_t length = 0;
    bool set_aside = !want_aside;
    char *text;

    CHECK_INT(overrides_next_write(set, &bytes, &length, &set_aside), 1);
    CHECK_INT(set_aside, want_aside);
    if (bytes == NULL) {
        abort();
    }
    text = malloc(length + 1);
    if (text == NULL) {
        abort();
    }
    memcpy(text, bytes, length);
    text[length] = '\0';
    CHECK_INT(strlen(text), length);
    mem->free(mem->ctx, bytes);
    return text;
}

static void no_write(struct overrides *set)
{
    unsigned char *bytes = NULL;
    size_t length = 0;
    bool set_aside = false;

    CHECK_INT(overrides_next_write(set, &bytes, &length, &set_aside), 0);
    CHECK(bytes == NULL && length == 0 && !set_aside);
}

static void write_once(struct overrides *set, const struct alloc *mem, bool want_aside, int error)
{
    free(write_start(set, mem, want_aside));
    overrides_written(set, error);
}

/* ---- the file ---- */

/* The log and overrides_problem say the same, and the log says which file. */
static void test_problems(void)
{
    static const struct {
        int error;
        const char *text;
        const char *part;
        bool stays; /* the file is there, but nothing brings its labels back */
    } cases[] = {
        {ENOENT, NULL, NULL, false},
        {0, HEAD "<dict><key>a</key><true/></dict>" TAIL, NULL, false},
        {EPERM, NULL, "it is no regular file", true},
        {EFBIG, NULL, "it is too large", true},
        {0, "", "empty input", true},
        {0, HEAD "<array/>" TAIL, "it is no dictionary", true},
        {0, HEAD "<dict><key>a</key><integer>1</integer></dict>" TAIL, "entries", true},
        {EIO, NULL, "could not be read", false},
        {ELOOP, NULL, "could not be read", false},
        {ETIMEDOUT, NULL, "could not be read", false},
    };
    struct memory memory = {0};
    struct alloc mem = memory_hooks(&memory);

    for (size_t i = 0; i < 2 * sizeof(cases) / sizeof(cases[0]); i++) {
        struct overrides *set = overrides_create(&mem, i % 2 == 0, 501);
        const char *text = cases[i / 2].text;
        const char *part = cases[i / 2].part;
        int error = cases[i / 2].error;
        int unread = cases[i / 2].stays || part == NULL ? 0 : error;
        struct lines lines;
        char start[80];
        char name[64];

        lines_init(&lines);
        check_problem(set, NULL, 0);
        overrides_loaded(set, &lines.log, (const unsigned char *)text,
                         text != NULL ? strlen(text) : 0, error);
        check_problem(set, part, unread);
        CHECK_INT(lines.count, part != NULL);
        CHECK_INT(lines.errors, part != NULL);
        overrides_file_name(set, name);
        snprintf(start, sizeof(start), "launchd: %s: ", name);
        CHECK(part == NULL || strncmp(lines.last, start, strlen(start)) == 0);
        if (unread != 0) {
            snprintf(start, sizeof(start), "error %d;", error);
            CHECK(strstr(lines.last, start) != NULL);
            /* The next try can work. */
            CHECK_INT(load(set, HEAD "<dict/>" TAIL), 0);
            check_problem(set, NULL, 0);
        }
        CHECK_INT(overrides_set(set, "b", false, NULL), 0);
        write_once(set, &mem, cases[i / 2].stays, 0);
        check_problem(set, cases[i / 2].stays ? part : NULL, 0);
        overrides_destroy(set);
    }
    CHECK_INT(memory.live, 0);
}

static void test_names(void)
{
    struct memory memory = {0};
    struct alloc mem = memory_hooks(&memory);
    static const struct {
        bool system;
        uid_t owner;
        const char *name;
    } cases[] = {
        {true, 7, "disabled.plist"},
        {false, 0, "disabled.0.plist"},
        {false, 501, "disabled.501.plist"},
        {false, 4294967294u, "disabled.4294967294.plist"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct overrides *set = overrides_create(&mem, cases[i].system, cases[i].owner);
        char name[64];

        overrides_file_name(set, name);
        CHECK(strcmp(name, cases[i].name) == 0);
        overrides_destroy(set);
    }
    CHECK_INT(memory.live, 0);
}

static void test_load(void)
{
    static const unsigned char binary[] = {
        'b', 'p', 'l', 'i', 's', 't', '0', '0', 0xd1, 1, 2, 0x51, 'a', 9, 8,  11, 13,
        0,   0,   0,   0,   0,   0,   1,   1,   0,    0, 0, 0,    0,   0, 0,  3,  0,
        0,   0,   0,   0,   0,   0,   0,   0,   0,    0, 0, 0,    0,   0, 14,
    };
    struct memory memory = {0};
    struct alloc mem = memory_hooks(&memory);
    struct overrides *set = overrides_create(&mem, true, 0);
    struct lines lines;
    struct listing two = {.sorted = true, .stop_at = 2};
    char *text;

    CHECK_INT(overrides_get(set, "b"), OVERRIDE_NONE);
    CHECK_INT(load(set,
                   HEAD "<dict><key>b</key><true/><key>a</key><false/>"
                        "<key>number</key><integer>1</integer><key>word</key><string>x</string>"
                        "<key>in/valid</key><true/><key>\n\x1b[2J</key><true/><key></key><true/>"
                        "<key>c &amp; d</key><true/></dict>" TAIL),
              5);
    CHECK_INT(overrides_get(set, "a"), OVERRIDE_ENABLED);
    CHECK_INT(overrides_get(set, "b"), OVERRIDE_DISABLED);
    CHECK_INT(overrides_get(set, "c & d"), OVERRIDE_DISABLED);
    CHECK_INT(overrides_get(set, "number"), OVERRIDE_NONE);
    CHECK_INT(overrides_get(set, "in/valid"), OVERRIDE_NONE);
    CHECK_INT(count_labels(set), 3);
    overrides_each(set, list_one, &two);
    CHECK_INT(two.count, 2);
    no_write(set);
    /* A second load does nothing. */
    CHECK_INT(load(set, "rubbish"), 0);
    CHECK_INT(count_labels(set), 3);
    CHECK_INT(overrides_set(set, "B", true, NULL), 0);
    /* The entries of no use are only in the old file. */
    text = write_start(set, &mem, true);
    CHECK(strstr(text, "<dict>\n"
                       "    <key>B</key>\n    <false/>\n"
                       "    <key>a</key>\n    <false/>\n"
                       "    <key>b</key>\n    <true/>\n"
                       "    <key>c &amp; d</key>\n    <true/>\n"
                       "</dict>\n") != NULL);
    free(text);
    overrides_destroy(set);

    set = overrides_create(&mem, true, 0);
    lines_init(&lines);
    overrides_loaded(set, &lines.log, binary, sizeof(binary), 0);
    CHECK_INT(lines.count, 0);
    CHECK_INT(overrides_get(set, "a"), OVERRIDE_DISABLED);
    overrides_destroy(set);
    CHECK_INT(memory.live, 0);
}

static void test_damaged(void)
{
    static const char *const texts[] = {
        "",
        "rubbish",
        HEAD "<array/>" TAIL,
        HEAD "<true/>" TAIL,
        HEAD "<dict><key>a</key><true/>",
        HEAD "<dict><key>a</key><true/><key>a</key><false/></dict>" TAIL,
    };
    static const int errors[] = {EPERM, EFBIG};
    struct memory memory = {0};
    struct alloc mem = memory_hooks(&memory);
    const size_t ntexts = sizeof(texts) / sizeof(texts[0]);

    for (size_t i = 0; i < ntexts + sizeof(errors) / sizeof(errors[0]); i++) {
        struct overrides *set = overrides_create(&mem, false, 501);

        if (i < ntexts) {
            CHECK_INT(load(set, texts[i]), 1);
        }
        else {
            load_error(set, errors[i - ntexts]);
        }
        CHECK_INT(count_labels(set), 0);
        no_write(set); /* not before there is something to write */
        CHECK_INT(overrides_set(set, "a", false, NULL), 0);
        write_once(set, &mem, true, EIO);
        no_write(set);
        CHECK_INT(overrides_set(set, "b", false, NULL), 0);
        write_once(set, &mem, true, 0);
        CHECK_INT(overrides_set(set, "c", false, NULL), 0);
        write_once(set, &mem, false, 0);
        overrides_destroy(set);
    }
    CHECK_INT(memory.live, 0);
}

/* The file may be a good one, so nothing takes its place until it has been read. */
static void test_not_read(void)
{
    static const int errors[] = {EAGAIN, EMFILE, ENOMEM, EIO, ETIMEDOUT, ENOTSUP};
    struct memory memory = {0};
    int unread = 0;
    struct alloc mem = memory_hooks(&memory);

    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        struct overrides *set = overrides_create(&mem, false, 501);
        struct ear ear;
        char *text;

        CHECK_INT(overrides_set(set, "a", false, listen(&ear)), 0);
        load_error(set, errors[i]);
        CHECK(ear.called == 1 && ear.error == errors[i]);
        CHECK(!overrides_were_read(set) && !overrides_wait(set));
        no_write(set);
        CHECK_INT(overrides_set(set, "c", true, listen(&ear)), 0);
        CHECK(overrides_wait(set));
        no_write(set);
        CHECK_INT(load(set, HEAD "<dict><key>a</key><false/><key>b</key><true/></dict>" TAIL), 0);
        CHECK(overrides_were_read(set));
        CHECK_INT(ear.called, 0);
        CHECK_INT(overrides_get(set, "a"), OVERRIDE_DISABLED);
        CHECK_INT(overrides_get(set, "b"), OVERRIDE_DISABLED);
        text = write_start(set, &mem, false);
        CHECK_INT(count_labels(set), 3);
        free(text);
        overrides_written(set, 0);
        CHECK(ear.called == 1 && ear.error == 0);
        overrides_destroy(set);
    }
    CHECK_INT(memory.live, 0);

    /* No memory to parse a good file is no damage. */
    memory.fail_at = 0;
    for (long at = 1;; at++) {
        struct overrides *set;
        long calls;

        memory.fail_at = 0;
        set = overrides_create(&mem, false, 501);
        calls = memory.calls;
        memory.fail_at = calls + at;
        (void)load(set, HEAD "<dict><key>a</key><true/><key>z</key><true/></dict>" TAIL);
        /* All of it or nothing. */
        CHECK(!overrides_were_read(set) || count_labels(set) == 2);
        if (memory.calls < memory.fail_at) {
            overrides_destroy(set);
            break;
        }
        memory.fail_at = 0;
        if (!overrides_were_read(set)) {
            unread++;
            CHECK_INT(count_labels(set), 0);
            CHECK_INT(overrides_set(set, "b", true, NULL), 0);
            CHECK_INT(load(set, HEAD "<dict><key>a</key><true/></dict>" TAIL), 0);
            CHECK_INT(overrides_get(set, "a"), OVERRIDE_DISABLED);
            write_once(set, &mem, false, 0);
        }
        overrides_destroy(set);
    }
    CHECK(unread > 3);
    CHECK_INT(memory.live, 0);
}

/* A change that comes before the file is read is newer than the file, and waits for it. */
static void test_early(void)
{
    struct memory memory = {0};
    struct alloc mem = memory_hooks(&memory);
    struct overrides *set = overrides_create(&mem, false, 501);
    struct ear ear;
    char *text;

    CHECK_INT(overrides_set(set, "a", false, listen(&ear)), 0);
    no_write(set);
    CHECK_INT(load(set, HEAD "<dict><key>a</key><false/><key>b</key><true/></dict>" TAIL), 0);
    CHECK_INT(overrides_get(set, "a"), OVERRIDE_DISABLED);
    CHECK_INT(ear.called, 0);
    text = write_start(set, &mem, false);
    CHECK(strstr(text, "<key>a</key>\n    <true/>") != NULL);
    CHECK(strstr(text, "<key>b</key>\n    <true/>") != NULL);
    free(text);
    overrides_written(set, 0);
    CHECK(ear.called == 1 && ear.error == 0);
    overrides_destroy(set);

    set = overrides_create(&mem, true, 0);
    load_error(set, ENOENT);
    CHECK_INT(overrides_set(set, "a", false, NULL), 0);
    write_once(set, &mem, false, 0);
    overrides_destroy(set);
    CHECK_INT(memory.live, 0);
}

/* The n-th label, in falling order: short, long, or long with characters that take more room. */
static void long_label(char label[LABEL_MAX], int kind, size_t n)
{
    memset(label, kind == 2 ? '&' : 'x', LABEL_MAX - 1);
    label[LABEL_MAX - 1] = '\0';
    for (size_t i = 6, value = 999999 - n; i-- > 0; value /= 10) {
        label[i] = (char)('0' + value % 10);
    }
    if (kind == 0) {
        label[6] = '\0';
    }
}

static void test_limits(void)
{
    struct memory memory = {0};
    struct alloc mem = memory_hooks(&memory);
    char label[LABEL_MAX + 1];
    struct ear ear;

    for (int kind = 0; kind < 3; kind++) {
        struct overrides *set = overrides_create(&mem, true, 0);
        size_t added = 0;
        char *text;

        load_error(set, ENOENT);
        for (;; added++) {
            long_label(label, kind, added);
            if (overrides_set(set, label, true, NULL) != 0) {
                break;
            }
            if (added % 500 == 0) {
                write_once(set, &mem, false, 0);
            }
        }
        CHECK(kind == 0 ? added == OVERRIDES_MAX : added < OVERRIDES_MAX && added > 700);
        CHECK_INT(overrides_set(set, label, true, listen(&ear)), ENOSPC);
        CHECK_INT(ear.called, 0);
        CHECK_INT(overrides_get(set, label), OVERRIDE_NONE);
        /* What is there can still change. */
        long_label(label, kind, 0);
        CHECK_INT(overrides_set(set, label, false, NULL), 0);
        text = write_start(set, &mem, false);
        CHECK(strlen(text) <= MAX_PLIST_BYTES && strlen(text) <= OVERRIDES_BYTES_MAX);
        CHECK(kind == 0 || strlen(text) > MAX_PLIST_BYTES / 100 * 97);
        CHECK_INT(count_labels(set), added);
        overrides_destroy(set);
        /* The file that was written is one that can be read. */
        set = overrides_create(&mem, true, 0);
        CHECK_INT(load(set, text), 0);
        CHECK_INT(count_labels(set), added);
        free(text);

        CHECK_INT(overrides_set(set, "", true, NULL), EINVAL);
        CHECK_INT(overrides_set(set, "a/b", true, NULL), EINVAL);
        CHECK_INT(overrides_set(set, "a\nb", true, NULL), EINVAL);
        memset(label, 'x', LABEL_MAX);
        label[LABEL_MAX] = '\0';
        CHECK_INT(overrides_set(set, label, true, NULL), EINVAL);
        overrides_destroy(set);
    }
    CHECK_INT(memory.live, 0);
}

/* A full file and early changes: something has no room, so the old file is kept. */
static void test_no_room(void)
{
    struct memory memory = {0};
    struct alloc mem = memory_hooks(&memory);
    struct overrides *set = overrides_create(&mem, true, 0);
    char *text = malloc(OVERRIDES_MAX * 32 + 200);
    size_t n;

    if (text == NULL) {
        abort();
    }
    n = (size_t)sprintf(text, HEAD "<dict>");
    for (int i = 0; i < OVERRIDES_MAX; i++) {
        n += (size_t)sprintf(text + n, "<key>%d</key><true/>", i);
    }
    strcpy(text + n, "</dict>" TAIL);
    CHECK_INT(overrides_set(set, "early", true, NULL), 0);
    CHECK_INT(load(set, text), 1);
    CHECK_INT(count_labels(set), OVERRIDES_MAX);
    CHECK_INT(overrides_get(set, "early"), OVERRIDE_ENABLED);
    write_once(set, &mem, true, 0);
    overrides_destroy(set);
    free(text);
    CHECK_INT(memory.live, 0);
}

/* ---- who hears of what ---- */

static void test_change_back(void)
{
    struct memory memory = {0};
    struct alloc mem = memory_hooks(&memory);

    for (int fails = 0; fails < 2; fails++) {
        struct overrides *set = overrides_create(&mem, true, 0);
        struct ear off, on, same;
        char *text;

        CHECK_INT(load(set, HEAD "<dict><key>a</key><false/><key>z</key><true/></dict>" TAIL), 0);
        CHECK_INT(overrides_set(set, "a", true, listen(&same)), 0);
        CHECK(same.called == 1 && same.error == 0);
        no_write(set);

        CHECK_INT(overrides_set(set, "a", false, listen(&off)), 0);
        text = write_start(set, &mem, false);
        CHECK(strstr(text, "<key>a</key>\n    <true/>") != NULL);
        free(text);
        no_write(set); /* one at a time */
        /* Back to what the file had before the write that runs. */
        CHECK_INT(overrides_set(set, "a", true, listen(&on)), 0);
        CHECK_INT(overrides_set(set, "z", false, listen(&same)), 0);
        CHECK(off.called == 0 && on.called == 0);
        CHECK(same.called == 1 && same.error == 0);
        no_write(set);
        overrides_written(set, fails != 0 ? EIO : 0);
        CHECK(off.called == 1 && off.error == (fails != 0 ? EIO : 0));
        CHECK_INT(on.called, 0);
        text = write_start(set, &mem, false);
        CHECK(strstr(text, "<key>a</key>\n    <false/>") != NULL);
        free(text);
        overrides_written(set, 0);
        CHECK(on.called == 1 && on.error == 0);
        no_write(set);
        CHECK_INT(overrides_set(set, "a", true, listen(&same)), 0);
        CHECK_INT(same.called, 1);
        overrides_destroy(set);
    }
    CHECK_INT(memory.live, 0);
}

static void test_failed_write(void)
{
    struct memory memory = {0};
    struct alloc mem = memory_hooks(&memory);
    struct overrides *set = overrides_create(&mem, true, 0);
    struct ear ear, again;
    char *text;

    load_error(set, ENOENT);
    overrides_written(set, 0); /* no write runs */
    CHECK_INT(overrides_set(set, "a", false, listen(&ear)), 0);
    write_once(set, &mem, false, EROFS);
    CHECK(ear.called == 1 && ear.error == EROFS);
    no_write(set); /* not over and over on a broken disk */
    CHECK_INT(overrides_get(set, "a"), OVERRIDE_DISABLED);

    /* The same value again is not saved yet, so it is written and not confirmed. */
    CHECK_INT(overrides_set(set, "a", false, listen(&again)), 0);
    CHECK_INT(again.called, 0);
    write_once(set, &mem, false, EROFS);
    CHECK(again.called == 1 && again.error == EROFS);

    CHECK_INT(overrides_set(set, "b", false, listen(&ear)), 0);
    text = write_start(set, &mem, false);
    CHECK(strstr(text, "<key>a</key>") != NULL && strstr(text, "<key>b</key>") != NULL);
    free(text);
    /* The same value during the write that has it waits for the one after. */
    CHECK_INT(overrides_set(set, "b", false, listen(&again)), 0);
    overrides_written(set, 0);
    CHECK(ear.called == 1 && ear.error == 0 && again.called == 0);
    write_once(set, &mem, false, 0);
    CHECK(again.called == 1 && again.error == 0);
    CHECK_INT(overrides_set(set, "a", false, listen(&again)), 0);
    CHECK(again.called == 1 && again.error == 0);
    overrides_destroy(set);
    CHECK_INT(memory.live, 0);
}

/* Waiters that free themselves, and change or end the set they waited for. */
struct busy {
    struct override_waiter waiter;
    struct overrides *set;
    char label[32];
    int again;
    bool ends;
};

static int busy_calls;

static void busy_done(struct override_waiter *waiter, int error)
{
    struct busy *busy = (struct busy *)(void *)waiter;

    busy_calls++;
    if (busy->ends) {
        overrides_destroy(busy->set);
    }
    else if (busy->again > 0) {
        struct busy *next = malloc(sizeof(*next));

        if (next == NULL) {
            abort();
        }
        *next = *busy;
        next->again--;
        next->label[0]++;
        if (overrides_set(busy->set, next->label, true, &next->waiter) != 0) {
            CHECK_INT(error, ECANCELED);
            free(next);
        }
    }
    memset(busy, 0x5a, sizeof(*busy));
    free(busy);
}

static struct override_waiter *busy_new(struct overrides *set, const char *label, int again,
                                        bool ends)
{
    struct busy *busy = calloc(1, sizeof(*busy));

    if (busy == NULL) {
        abort();
    }
    busy->waiter.done = busy_done;
    busy->set = set;
    busy->again = again;
    busy->ends = ends;
    strcpy(busy->label, label);
    return &busy->waiter;
}

static void test_busy_waiters(void)
{
    struct memory memory = {0};
    struct alloc mem = memory_hooks(&memory);
    struct overrides *set = overrides_create(&mem, true, 0);
    struct ear running, waiting;

    load_error(set, ENOENT);
    busy_calls = 0;
    CHECK_INT(overrides_set(set, "a", true, busy_new(set, "a", 2, false)), 0);
    CHECK_INT(overrides_set(set, "k", true, busy_new(set, "k", 0, false)), 0);
    write_once(set, &mem, false, 0);
    CHECK_INT(busy_calls, 2);
    write_once(set, &mem, false, 0);
    write_once(set, &mem, false, 0);
    CHECK_INT(busy_calls, 4);
    CHECK_INT(overrides_get(set, "c"), OVERRIDE_ENABLED);
    no_write(set);

    /* The end while a write runs, with somebody waiting for it and for the next. */
    CHECK_INT(overrides_set(set, "d", true, listen(&running)), 0);
    CHECK_INT(overrides_set(set, "e", true, busy_new(set, "e", 5, false)), 0);
    free(write_start(set, &mem, false));
    CHECK_INT(overrides_set(set, "f", true, listen(&waiting)), 0);
    overrides_destroy(set);
    CHECK(running.called == 1 && running.error == ECANCELED);
    CHECK(waiting.called == 1 && waiting.error == ECANCELED);
    CHECK_INT(busy_calls, 5);
    CHECK_INT(memory.live, 0);

    /* One that ends the set from inside; the others still hear. */
    set = overrides_create(&mem, true, 0);
    load_error(set, ENOENT);
    CHECK_INT(overrides_set(set, "a", true, busy_new(set, "a", 0, true)), 0);
    CHECK_INT(overrides_set(set, "b", true, listen(&running)), 0);
    free(write_start(set, &mem, false));
    CHECK_INT(overrides_set(set, "c", true, listen(&waiting)), 0);
    overrides_written(set, 0);
    CHECK(running.called == 1 && running.error == 0);
    CHECK(waiting.called == 1 && waiting.error == ECANCELED);
    CHECK_INT(memory.live, 0);
    overrides_destroy(NULL);
}

/* ---- memory ---- */

static void test_no_memory(void)
{
    long fail;

    for (fail = 1;; fail++) {
        struct memory memory = {.fail_at = fail};
        struct alloc mem = memory_hooks(&memory);
        struct overrides *set = overrides_create(&mem, true, 0);
        struct ear ears[12];
        int results[12];
        unsigned char *bytes = NULL;
        size_t length = 0;
        size_t before;
        bool set_aside = false;
        char label[32];

        if (set == NULL) {
            CHECK_INT(memory.live, 0);
            continue;
        }
        load(set, HEAD "<dict><key>x</key><false/><key>y</key><true/></dict>" TAIL);
        if (!overrides_were_read(set)) {
            load(set, HEAD "<dict><key>x</key><false/><key>y</key><true/></dict>" TAIL);
        }
        before = count_labels(set);
        for (int i = 0; i < 12; i++) {
            snprintf(label, sizeof(label), "l%d", i);
            results[i] = overrides_set(set, label, true, listen(&ears[i]));
            CHECK(results[i] == 0 || results[i] == ENOMEM);
            CHECK_INT(overrides_get(set, label),
                      results[i] == 0 ? OVERRIDE_ENABLED : OVERRIDE_NONE);
            before += results[i] == 0;
        }
        CHECK_INT(count_labels(set), before);
        if (overrides_next_write(set, &bytes, &length, &set_aside) == 1) {
            /* A file that was not taken in whole is not thrown away. */
            CHECK(set_aside || overrides_get(set, "y") == OVERRIDE_DISABLED);
            mem.free(mem.ctx, bytes);
            overrides_written(set, 0);
            for (int i = 0; i < 12; i++) {
                CHECK_INT(ears[i].called, results[i] == 0);
                CHECK_INT(ears[i].error, 0);
            }
        }
        else {
            for (int i = 0; i < 12; i++) {
                CHECK(ears[i].called == 1 && ears[i].error == ENOMEM);
            }
            /* The next change, also one that changes nothing, writes it all. */
            no_write(set);
            CHECK_INT(overrides_set(set, "l3", true, listen(&ears[0])), 0);
            CHECK_INT(ears[0].called, 0);
            write_once(set, &mem, false, 0);
            CHECK(ears[0].called == 1 && ears[0].error == 0);
        }
        overrides_destroy(set);
        CHECK_INT(memory.live, 0);
        if (memory.calls < fail) {
            break;
        }
    }
    CHECK(fail > 20);
}

/* ---- a model ---- */

#define MODEL_LABELS 40
#define MODEL_EARS 4096

struct expectation {
    struct ear ear;
    unsigned write; /* the write whose result it has to hear; 0: none */
};

static void check_disk(const struct alloc *mem, const char *text, const int *want)
{
    struct overrides *read = overrides_create(mem, true, 0);
    char label[32];
    size_t count = 0;

    CHECK_INT(load(read, text), 0);
    for (int i = 0; i < MODEL_LABELS; i++) {
        snprintf(label, sizeof(label), "label.%d", i);
        CHECK_INT(overrides_get(read, label), want[i]);
        count += want[i] != OVERRIDE_NONE;
    }
    CHECK_INT(count_labels(read), count);
    overrides_destroy(read);
}

static void test_model(uint32_t seed)
{
    static struct expectation ears[MODEL_EARS];
    struct memory memory = {0};
    struct alloc mem = memory_hooks(&memory);
    struct overrides *set = overrides_create(&mem, true, 0);
    int now[MODEL_LABELS] = {0};    /* what get has to say */
    bool saved[MODEL_LABELS] = {0}; /* the last change is on the disk */
    int results[MODEL_EARS + 2];
    bool changed[MODEL_LABELS] = {0}; /* since the write that runs began */
    unsigned started = 0, ended = 0;
    size_t used = 0;
    bool wanted = false;
    char label[32];
    char *running = NULL;
    int snapshot[MODEL_LABELS];

    load_error(set, ENOENT);
    while (used < MODEL_EARS) {
        uint32_t r = next_random(&seed) >> 4;

        if (r % 8 < 5) {
            int i = (int)(r / 8 % MODEL_LABELS);
            bool enabled = (r / 1024) % 2 != 0;
            int value = enabled ? OVERRIDE_ENABLED : OVERRIDE_DISABLED;
            struct expectation *e = &ears[used++];

            snprintf(label, sizeof(label), "label.%d", i);
            CHECK_INT(overrides_set(set, label, enabled, listen(&e->ear)), 0);
            if (now[i] == value && saved[i]) {
                CHECK(e->ear.called == 1 && e->ear.error == 0);
                e->write = 0;
                continue;
            }
            changed[i] = changed[i] || now[i] != value;
            saved[i] = false;
            now[i] = value;
            wanted = true;
            e->write = started + 1;
            CHECK_INT(e->ear.called, 0);
        }
        else if (r % 8 < 7) {
            if (running != NULL || !wanted) {
                no_write(set);
                continue;
            }
            running = write_start(set, &mem, false);
            started++;
            wanted = false;
            memcpy(snapshot, now, sizeof(snapshot));
            memset(changed, 0, sizeof(changed));
        }
        else if (running != NULL) {
            int error = (r / 8) % 3 == 0 ? EIO : 0;

            check_disk(&mem, running, snapshot);
            free(running);
            running = NULL;
            results[++ended] = error;
            overrides_written(set, error);
            for (int i = 0; i < MODEL_LABELS; i++) {
                saved[i] = saved[i] || (error == 0 && !changed[i] && now[i] != OVERRIDE_NONE);
            }
            for (size_t i = 0; i < used; i++) {
                CHECK_INT(ears[i].ear.called, ears[i].write <= ended);
                if (ears[i].write != 0 && ears[i].write <= ended) {
                    CHECK_INT(ears[i].ear.error, results[ears[i].write]);
                }
            }
        }
        for (int i = 0; i < MODEL_LABELS; i += 7) {
            snprintf(label, sizeof(label), "label.%d", i);
            CHECK_INT(overrides_get(set, label), now[i]);
        }
    }
    free(running);
    overrides_destroy(set);
    for (size_t i = 0; i < used; i++) {
        CHECK_INT(ears[i].ear.called, 1);
        CHECK(ears[i].write <= ended || ears[i].ear.error == ECANCELED);
    }
    CHECK_INT(memory.live, 0);
}

/* ---- input from outside ---- */

struct copy {
    const struct overrides *other;
    size_t count;
};

static bool copy_check(void *ctx, const char *label, bool enabled)
{
    struct copy *copy = ctx;

    copy->count++;
    CHECK_INT(overrides_get(copy->other, label), enabled ? OVERRIDE_ENABLED : OVERRIDE_DISABLED);
    return true;
}

void overrides_round_trip(const unsigned char *bytes, size_t length)
{
    struct memory memory = {0};
    struct alloc mem = memory_hooks(&memory);
    struct overrides *set = overrides_create(&mem, true, 0);
    struct overrides *again = overrides_create(&mem, true, 0);
    struct copy copy = {.other = again};
    unsigned char *out = NULL;
    size_t out_length = 0;
    bool set_aside = false;
    struct lines lines;

    lines_init(&lines);
    overrides_loaded(set, &lines.log, bytes, length, 0);
    CHECK(!lines.unprintable);
    CHECK_INT(
        overrides_set(set, "one more", overrides_get(set, "one more") != OVERRIDE_ENABLED, NULL),
        0);
    CHECK_INT(overrides_next_write(set, &out, &out_length, &set_aside), 1);
    CHECK_INT(load(again, (const char *)out), 0);
    CHECK_INT(strlen((const char *)out), out_length);
    overrides_each(set, copy_check, &copy);
    CHECK_INT(copy.count, count_labels(again));
    mem.free(mem.ctx, out);
    overrides_destroy(set);
    overrides_destroy(again);
    CHECK_INT(memory.live, 0);
}

static void test_fuzz(void)
{
    static const char xml[] = HEAD "<dict><key>com.example.a</key><true/><key>b&lt;&#38;</key>"
                                   "<false/><key>c</key><true></true><key>d</key><data>AAAA</data>"
                                   "<key>e</key><array><true/></array></dict>" TAIL;
    static const char *const parts[] = {"<key>", "</key>", "<true/>", "</dict>", "&amp;", "<dict>"};
    unsigned char bytes[1024];
    uint32_t seed = 0x1f123bb5u;

    for (int round = 0; round < 20000; round++) {
        size_t length = sizeof(xml) - 1;

        memcpy(bytes, xml, length);
        for (uint32_t n = next_random(&seed) % 4 + 1; n != 0; n--) {
            uint32_t r = next_random(&seed);
            size_t at = r % length;
            const char *part = parts[(r >> 12) % (sizeof(parts) / sizeof(parts[0]))];

            if ((r >> 28) < 10) {
                bytes[at] = (unsigned char)(r >> 16);
            }
            else if (at + strlen(part) <= length) {
                memcpy(bytes + at, part, strlen(part));
            }
        }
        if (next_random(&seed) % 8 == 0) {
            length = next_random(&seed) % (length + 1);
        }
        overrides_round_trip(bytes, length);
    }
}

void run_overrides_tests(void)
{
    test_problems();
    test_names();
    test_load();
    test_damaged();
    test_not_read();
    test_early();
    test_limits();
    test_no_room();
    test_change_back();
    test_failed_write();
    test_busy_waiters();
    test_no_memory();
    for (uint32_t seed = 1; seed <= 8; seed++) {
        test_model(seed * 0x9e3779b9u);
    }
    test_fuzz();
}
