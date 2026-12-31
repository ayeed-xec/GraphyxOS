/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* watch_paths.c: one behaviour after the other. */

#include "check.h"
#include "files.h"

#include <errno.h>
#include <string.h>

#define FINE 1000
#define COARSE 2000000000
#define DIRECTORY WATCH_FILE_DIRECTORY
#define REGULAR WATCH_FILE_REGULAR
#define LINK WATCH_FILE_LINK
#define OTHER WATCH_FILE_OTHER

static const unsigned char absent[WATCH_STAMP_BYTES];

/* Lets the program look; how many new states it said for the id. */
static size_t news(struct files *f, uint32_t id)
{
    size_t before = f->heard[id].count;

    CHECK_INT(files_run(f, 4000), 0);
    return f->heard[id].count - before;
}

static bool is_there(const struct files *f, uint32_t id)
{
    return memcmp(f->heard[id].stamp, absent, sizeof(absent)) != 0;
}

static struct files *start(int64_t tick_ns, size_t limit)
{
    struct files *f = files_new(tick_ns, limit);

    CHECK_INT(files_make(f, "/a", DIRECTORY, NULL), 0);
    CHECK_INT(files_make(f, "/a/b", DIRECTORY, NULL), 0);
    CHECK_INT(files_make(f, "/a/b/c", REGULAR, NULL), 0);
    files_pass(f, 5000);
    return f;
}

static void test_file(void)
{
    struct files *f = start(FINE, 64);

    CHECK_INT(files_ask(f, 1, WATCH_CHANGE, "/a/b/c"), 0);
    CHECK_INT(files_ask(f, 2, WATCH_EXISTS, "/a/b/c"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK(is_there(f, 1) && is_there(f, 2));
    CHECK_INT(news(f, 1), 0);
    CHECK_INT(files_write(f, "/a/b/c", 0, 'x'), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK_INT(files_old_time(f, "/a/b/c"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK_INT(files_mode(f, "/a/b/c", 4), 0);
    CHECK_INT(news(f, 1), 1);
    /* A neighbour is no change of the file. */
    CHECK_INT(files_make(f, "/a/b/a", REGULAR, NULL), 0);
    CHECK_INT(news(f, 1), 0);
    CHECK_INT(f->heard[2].count, 1);

    /* Replaced by rename, removed, made again. */
    CHECK_INT(files_rename(f, "/a/b/a", "/a/b/c"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK_INT(files_write(f, "/a/b/c", 1, 'x'), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK_INT(f->heard[2].count, 1);
    CHECK_INT(files_remove(f, "/a/b/c"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK(!is_there(f, 1) && !is_there(f, 2));
    CHECK_INT(files_make(f, "/a/b/c", REGULAR, NULL), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK(is_there(f, 1) && is_there(f, 2));

    CHECK_INT(files_forget(f, 1), 0);
    CHECK_INT(files_forget(f, 2), 0);
    CHECK_INT(f->heard[1].forgotten, 1);
    CHECK_INT(f->nopen, 0);
    files_free(f);
}

static void test_missing(void)
{
    struct files *f = files_new(FINE, 64);

    CHECK_INT(files_ask(f, 1, WATCH_EXISTS, "/a/b/c"), 0);
    CHECK_INT(files_ask(f, 2, WATCH_NOT_EMPTY, "/a/b"), 0);
    CHECK_INT(files_ask(f, 3, WATCH_CHANGE, "/a/b/"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK_INT(f->nopen, 1);
    CHECK_INT(files_make(f, "/a", DIRECTORY, NULL), 0);
    CHECK_INT(news(f, 1), 0);
    CHECK_INT(files_make(f, "/a/b", DIRECTORY, NULL), 0);
    CHECK_INT(news(f, 3), 1);
    CHECK(!is_there(f, 1) && !is_there(f, 2) && is_there(f, 3));
    CHECK_INT(files_make(f, "/a/b/c", OTHER, NULL), 0);
    CHECK_INT(news(f, 3), 1);
    CHECK(is_there(f, 1) && is_there(f, 2));
    /* The directories went with another name, and come back. */
    CHECK_INT(files_rename(f, "/a", "/b"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK(!is_there(f, 1) && !is_there(f, 2) && !is_there(f, 3));
    CHECK_INT(files_rename(f, "/b", "/a"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK_INT(files_remove(f, "/a/b/c"), 0);
    CHECK_INT(news(f, 2), 1);
    CHECK_INT(files_remove(f, "/a/b"), 0);
    CHECK_INT(files_make(f, "/a/b", REGULAR, NULL), 0);
    CHECK_INT(news(f, 3), 1);
    CHECK(!is_there(f, 3)); /* the path ends with a slash */
    CHECK_INT(f->specials_opened, 0);
    files_free(f);
}

static void test_links(void)
{
    struct files *f = start(FINE, 64);

    CHECK_INT(files_make(f, "/r", LINK, "a/b/c"), 0);
    CHECK_INT(files_make(f, "/s", LINK, "/r"), 0);
    CHECK_INT(files_make(f, "/a/u", LINK, "../s"), 0);
    CHECK_INT(files_make(f, "/x", LINK, "/y"), 0);
    CHECK_INT(files_make(f, "/y", LINK, "x"), 0);
    CHECK_INT(files_make(f, "/d", LINK, "/a/b"), 0);
    CHECK_INT(files_ask(f, 1, WATCH_CHANGE, "/r"), 0);
    CHECK_INT(files_ask(f, 2, WATCH_CHANGE, "/a/u"), 0);
    CHECK_INT(files_ask(f, 3, WATCH_EXISTS, "/x"), 0);
    CHECK_INT(files_ask(f, 4, WATCH_NOT_EMPTY, "/d"), 0);
    CHECK_INT(files_ask(f, 5, WATCH_CHANGE, "/a/b/c"), 0);
    CHECK_INT(files_ask(f, 6, WATCH_CHANGE, "/d/../b/./c"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK(is_there(f, 1) && is_there(f, 2) && !is_there(f, 3) && is_there(f, 4));
    /* The same file by four ways. */
    CHECK(memcmp(f->heard[1].stamp, f->heard[5].stamp, WATCH_STAMP_BYTES) == 0);
    CHECK(memcmp(f->heard[2].stamp, f->heard[5].stamp, WATCH_STAMP_BYTES) == 0);
    CHECK(memcmp(f->heard[6].stamp, f->heard[5].stamp, WATCH_STAMP_BYTES) == 0);
    CHECK_INT(files_write(f, "/a/b/c", 2, 'x'), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK_INT(f->heard[2].count, 2);
    /* A link in the middle of the chain gets another target. */
    CHECK_INT(files_make(f, "/t", REGULAR, NULL), 0);
    CHECK_INT(files_make(f, "/n", LINK, "t"), 0);
    CHECK_INT(files_rename(f, "/n", "/r"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK_INT(f->heard[2].count, 3);
    CHECK_INT(f->heard[5].count, 2);
    /* The loop ends. */
    CHECK_INT(files_remove(f, "/y"), 0);
    CHECK_INT(files_make(f, "/y", REGULAR, NULL), 0);
    CHECK_INT(news(f, 3), 1);
    /* The directory behind a link is replaced. */
    CHECK_INT(files_make(f, "/a/n", DIRECTORY, NULL), 0);
    CHECK_INT(files_rename(f, "/a/b", "/a/o"), 0);
    CHECK_INT(files_rename(f, "/a/n", "/a/b"), 0);
    CHECK_INT(news(f, 4), 1);
    CHECK(!is_there(f, 4) && !is_there(f, 5) && !is_there(f, 6));
    CHECK_INT(files_make(f, "/a/b/z", OTHER, NULL), 0);
    CHECK_INT(news(f, 4), 1);
    files_free(f);
}

static void test_mounts(void)
{
    struct files *f = start(FINE, 64);

    CHECK_INT(files_ask(f, 1, WATCH_CHANGE, "/a/b/c"), 0);
    CHECK_INT(files_ask(f, 2, WATCH_EXISTS, "/a/b/b"), 0);
    CHECK_INT(files_ask(f, 3, WATCH_CHANGE, "/a/b"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK_INT(files_mount(f, "/a/b"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK(!is_there(f, 1) && is_there(f, 2));
    CHECK_INT(f->heard[3].count, 2);
    CHECK_INT(files_mount(f, "/a"), 0);
    CHECK_INT(news(f, 2), 1);
    CHECK_INT(files_unmount(f, "/a"), 0);
    CHECK_INT(news(f, 2), 1);
    CHECK_INT(files_unmount(f, "/a/b"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK(is_there(f, 1) && !is_there(f, 2));
    files_free(f);
}

static void test_rights(void)
{
    struct files *f = start(FINE, 64);

    CHECK_INT(files_ask(f, 1, WATCH_CHANGE, "/a/b/c"), 0);
    CHECK_INT(files_ask(f, 2, WATCH_NOT_EMPTY, "/a/b"), 0);
    CHECK_INT(news(f, 1), 1);
    /* Searched, not read: the way goes on, and what is in it cannot be told. */
    CHECK_INT(files_mode(f, "/a/b", MAY_SEARCH), 0);
    CHECK_INT(news(f, 1), 0);
    CHECK(is_there(f, 1) && !is_there(f, 2));
    CHECK_INT(files_mode(f, "/a/b", MAY_SEARCH | MAY_READ), 0);
    CHECK_INT(news(f, 2), 1);
    CHECK(is_there(f, 2));
    /* Neither: no descriptor, so no event says when that ends. */
    CHECK_INT(files_mode(f, "/a/b", 0), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK(!is_there(f, 1) && !is_there(f, 2));
    CHECK_INT(files_mode(f, "/a/b", MAY_SEARCH | MAY_READ), 0);
    CHECK_INT(files_run(f, WATCH_POLL_MS + 1000), 0);
    CHECK(is_there(f, 1) && is_there(f, 2));
    /* A file that cannot be read has a stamp all the same, from a look now and then. */
    CHECK_INT(files_mode(f, "/a/b/c", 0), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK(is_there(f, 1));
    CHECK_INT(files_write(f, "/a/b/c", 9, 'x'), 0);
    CHECK_INT(files_run(f, WATCH_POLL_MS + 1000), 0);
    CHECK_INT(f->heard[1].count, 5);
    CHECK_INT(f->heard[1].notes[WATCH_NOTE_DESCRIPTORS], 0);
    files_free(f);
}

static void test_specials(void)
{
    struct files *f = files_new(FINE, 64);

    CHECK_INT(files_make(f, "/p", OTHER, NULL), 0);
    for (uint32_t kind = WATCH_CHANGE; kind <= WATCH_CONTENT; kind++) {
        CHECK_INT(files_ask(f, kind, (enum watch_kind)kind, "/p"), 0);
    }
    CHECK_INT(news(f, 1), 1);
    CHECK(is_there(f, WATCH_CHANGE) && is_there(f, WATCH_EXISTS));
    CHECK(!is_there(f, WATCH_NOT_EMPTY) && !f->heard[WATCH_CONTENT].has_content);
    CHECK_INT(files_remove(f, "/p"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK_INT(f->specials_opened, 0);
    files_free(f);
}

static void test_content(void)
{
    struct files *f = start(COARSE, 64);

    CHECK_INT(files_ask(f, 1, WATCH_CONTENT, "/a/b/c"), 0);
    CHECK_INT(files_ask(f, 2, WATCH_CONTENT, "/a/b"), 0);
    CHECK_INT(files_ask(f, 3, WATCH_CONTENT, "/a/x"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK(f->heard[1].has_content && f->heard[1].length == 0);
    CHECK(!f->heard[2].has_content && is_there(f, 2));
    CHECK(!f->heard[3].has_content && !is_there(f, 3));
    CHECK_INT(files_write(f, "/a/b/c", WATCH_WIRE_CONTENT_MAX, 'x'), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK_INT(f->heard[1].length, WATCH_WIRE_CONTENT_MAX);
    CHECK_INT(f->heard[1].fill, 'x');
    /* Within one tick of the clock, and at once: the bytes themselves tell. */
    CHECK_INT(files_write(f, "/a/b/c", WATCH_WIRE_CONTENT_MAX, 'y'), 0);
    CHECK_INT(files_run(f, 250), 0);
    CHECK_INT(f->heard[1].fill, 'y');
    CHECK_INT(files_write(f, "/a/b/c", WATCH_WIRE_CONTENT_MAX, 'z'), 0);
    CHECK_INT(files_run(f, 250), 0);
    CHECK_INT(f->heard[1].fill, 'z');
    CHECK_INT(files_write(f, "/a/b/c", WATCH_WIRE_CONTENT_MAX + 1, 'z'), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK_INT(files_write(f, "/a/b/c", WATCH_WIRE_CONTENT_MAX + 2, 'z'), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK(!f->heard[1].has_content && is_there(f, 1));
    CHECK_INT(f->heard[1].notes[WATCH_NOTE_TOO_LARGE], 1);
    files_free(f);
}

/* Two writes of the same size have the same times where a second is the smallest unit. */
static void test_ticks(void)
{
    struct files *f = start(COARSE, 64);
    unsigned char stamp[WATCH_STAMP_BYTES];

    CHECK_INT(files_ask(f, 1, WATCH_CHANGE, "/a/b/c"), 0);
    CHECK_INT(files_ask(f, 2, WATCH_CHANGE, "/a/b"), 0);
    CHECK_INT(news(f, 1), 1);
    for (uint64_t ms = 0; ms < 3000; ms += 70) {
        size_t said = f->heard[1].count;

        CHECK_INT(files_write(f, "/a/b/c", 5, 'x'), 0);
        CHECK_INT(files_run(f, ms), 0);
        said = f->heard[1].count;
        memcpy(stamp, f->heard[1].stamp, sizeof(stamp));
        CHECK_INT(files_write(f, "/a/b/c", 5, 'y'), 0);
        /* If the first write was said, the second one is said too. */
        CHECK_INT(files_run(f, 5000), 0);
        CHECK_INT(f->heard[1].count, said + 1);
        CHECK(memcmp(stamp, f->heard[1].stamp, sizeof(stamp)) != 0);
    }
    CHECK_INT(f->heard[2].count, 1);
    /* A name that came and went is a change too. */
    CHECK_INT(files_make(f, "/a/b/x", REGULAR, NULL), 0);
    CHECK_INT(files_remove(f, "/a/b/x"), 0);
    CHECK_INT(news(f, 2), 1);
    files_free(f);
}

/* Where only the names say that a directory changed. */
static void test_names(void)
{
    struct files *f = start(FINE, 64);

    f->still = true;
    CHECK_INT(files_ask(f, 1, WATCH_CHANGE, "/a/b"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK_INT(files_make(f, "/a/b/x", REGULAR, NULL), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK_INT(files_rename(f, "/a/b/x", "/a/b/y"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK_INT(files_remove(f, "/a/b/y"), 0);
    CHECK_INT(news(f, 1), 1);
    files_free(f);
}

static void write_always(struct files *f)
{
    (void)files_write(f, "/a/b/c", f->changes++ % 7, 'x');
}

static void name_always(struct files *f)
{
    if (files_make(f, "/a/b/x", REGULAR, NULL) != 0) {
        (void)files_remove(f, "/a/b/x");
    }
}

static void test_busy(void)
{
    static void (*const always[])(struct files *) = {write_always, name_always};
    static const char *const paths[] = {"/a/b/c", "/a/b"};

    for (size_t i = 0; i < 4; i++) {
        struct files *f = start(i < 2 ? FINE : COARSE, 64);
        int inode;
        size_t looks;

        CHECK_INT(files_resolve(f, paths[i % 2], true, &inode), 0);
        CHECK_INT(files_make(f, "/q", REGULAR, NULL), 0);
        CHECK_INT(files_ask(f, 1, WATCH_CHANGE, paths[i % 2]), 0);
        CHECK_INT(files_ask(f, 2, WATCH_CHANGE, "/q"), 0);
        CHECK_INT(files_run(f, 4000), 0);
        f->between = always[i % 2];
        looks = f->looks[inode];
        CHECK_INT(files_run(f, 10000), 0);
        /* 100 looks, each with two to open it and one or two to measure it. */
        CHECK(f->looks[inode] - looks <= 440);
        CHECK(f->looks[inode] - looks >= 270);
        /* It is said now and then, although no look is a quiet one. */
        CHECK(f->heard[1].count >= 3 && f->heard[1].count <= 13);
        f->between = NULL;
        CHECK_INT(files_write(f, "/q", 1, 'x'), 0);
        f->between = always[i % 2];
        CHECK_INT(files_run(f, 3500), 0);
        CHECK_INT(f->heard[2].count, 2);
        f->between = NULL;
        CHECK_INT(files_run(f, 9000), 0);
        CHECK_INT(news(f, 1), 0);
        files_free(f);
    }

    {
        struct files *f = start(FINE, 64);

        CHECK_INT(files_ask(f, 1, WATCH_CHANGE, "/a/b/c"), 0);
        CHECK_INT(news(f, 1), 1);
        for (int i = 0; i < 50; i++) {
            CHECK_INT(files_write(f, "/a/b/c", (uint64_t)i, 'x'), 0);
            CHECK_INT(files_run(f, 1), 0);
        }
        CHECK_INT(news(f, 1), 1);
        files_free(f);
    }
}

static void test_deep(void)
{
    char path[WATCH_PATH_MAX] = "";
    struct files *f = files_new(FINE, 256);

    for (int i = 0; i < 80; i++) {
        strcat(path, "/d");
        CHECK_INT(files_make(f, path, DIRECTORY, NULL), 0);
    }
    CHECK_INT(files_ask(f, 1, WATCH_CHANGE, path), 0);
    CHECK_INT(files_run(f, 1000), 0);
    CHECK_INT(f->heard[1].count, 1);
    CHECK(is_there(f, 1));
    CHECK_INT(f->nopen, WATCH_PATH_DESCRIPTORS_MAX);
    CHECK(f->most_open <= WATCH_PATH_DESCRIPTORS_MAX + 1);
    strcat(path, "/x");
    CHECK_INT(files_make(f, path, REGULAR, NULL), 0);
    CHECK_INT(files_run(f, WATCH_POLL_MS + 1000), 0);
    CHECK_INT(f->heard[1].count, 2);
    files_free(f);

    /* The longest path, and links that make one that is too long. */
    f = files_new(FINE, 64);
    memset(path, '/', sizeof(path));
    path[sizeof(path) - 2] = 'a';
    path[sizeof(path) - 1] = '\0';
    CHECK_INT(files_make(f, "/a", DIRECTORY, NULL), 0);
    CHECK_INT(files_ask(f, 1, WATCH_EXISTS, path), 0);
    path[sizeof(path) - 2] = '/';
    CHECK_INT(files_make(f, "/l", LINK, path), 0);
    CHECK_INT(files_ask(f, 2, WATCH_EXISTS, "/l"), 0);
    CHECK_INT(files_ask(f, 3, WATCH_EXISTS, "/l/a"), 0);
    CHECK_INT(files_ask(f, 4, WATCH_CHANGE, "/"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK(is_there(f, 1) && is_there(f, 2) && !is_there(f, 3) && is_there(f, 4));
    files_free(f);
}

static void test_descriptors(void)
{
    struct files *f = start(FINE, WATCH_DESCRIPTORS_SPARE + 2);
    size_t notes = 0;

    CHECK_INT(files_make(f, "/q", REGULAR, NULL), 0);
    for (uint32_t id = 1; id < 40; id++) {
        CHECK_INT(files_ask(f, id, id % 2 != 0 ? WATCH_CHANGE : WATCH_CONTENT,
                            id % 4 < 2 ? "/a/b/c" : "/q"),
                  0);
    }
    CHECK_INT(files_run(f, 1000), 0);
    CHECK(f->most_open <= WATCH_DESCRIPTORS_SPARE + 2);
    CHECK_INT(files_write(f, "/a/b/c", 3, 'n'), 0);
    CHECK_INT(files_run(f, WATCH_POLL_MS + 1000), 0);
    for (uint32_t id = 1; id < 40; id++) {
        CHECK_INT(f->heard[id].count, id % 4 < 2 ? 2 : 1);
        CHECK(is_there(f, id));
        notes += f->heard[id].notes[WATCH_NOTE_DESCRIPTORS];
    }
    CHECK_INT(f->heard[4].fill, 'n');
    CHECK_INT(notes, 1);
    /* When there are some again, events come again. */
    for (uint32_t id = 2; id < 40; id++) {
        if (id % 4 >= 2) {
            CHECK_INT(files_forget(f, id), 0);
        }
    }
    files_free(f);

    /* None at all. */
    f = start(FINE, 1);
    CHECK_INT(files_ask(f, 1, WATCH_CHANGE, "/a/b/c"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK(is_there(f, 1));
    CHECK_INT(files_remove(f, "/a/b/c"), 0);
    CHECK_INT(files_run(f, WATCH_POLL_MS + 1000), 0);
    CHECK(!is_there(f, 1));
    files_free(f);
}

static void test_faults(void)
{
    struct files *f = start(FINE, 64);

    f->fault = EIO;
    CHECK_INT(files_ask(f, 1, WATCH_CONTENT, "/a/b/c"), 0);
    CHECK_INT(files_ask(f, 2, WATCH_EXISTS, "/a/b/c"), 0);
    CHECK_INT(files_run(f, 60000), 0);
    CHECK_INT(f->heard[1].count, 0);
    f->fault = 0;
    CHECK_INT(files_run(f, WATCH_POLL_MS + 1000), 0);
    CHECK(is_there(f, 1) && is_there(f, 2));
    f->fault = ETIMEDOUT;
    CHECK_INT(files_write(f, "/a/b/c", 3, 'x'), 0);
    CHECK_INT(files_run(f, 60000), 0);
    f->fault = 0;
    CHECK_INT(files_run(f, WATCH_POLL_MS + 1000), 0);
    CHECK_INT(f->heard[1].count, 2);
    CHECK_INT(f->heard[2].count, 1);
    /* A server that tells nothing is asked. */
    files_restart(f);
    f->remote = true;
    CHECK_INT(files_ask(f, 1, WATCH_CHANGE, "/a/b/c"), 0);
    CHECK_INT(news(f, 1), 1);
    f->inodes[2].modified_ns = 5;
    f->inodes[3].modified_ns = 5;
    CHECK_INT(files_run(f, WATCH_POLL_MS + 1000), 0);
    CHECK_INT(f->heard[1].count, 2);
    /* launchd is gone. */
    f->say_error = EPIPE;
    CHECK_INT(files_write(f, "/a/b/c", 1, 'x'), 0);
    CHECK_INT(files_run(f, 6000), EPIPE);
    files_free(f);
}

/* Each of these at each step of a look: none is so rare that a random one must find it. */
static void change_number(struct files *f, int number)
{
    switch (number) {
    case 0:
        CHECK_INT(files_mode(f, "/a/b", MAY_SEARCH | MAY_READ), 0);
        break;
    case 1:
        CHECK_INT(files_mode(f, "/a/b", MAY_SEARCH), 0);
        break;
    case 2:
        CHECK_INT(files_mode(f, "/a", 0), 0);
        break;
    case 3:
        CHECK_INT(files_write(f, "/a/b/c", 0, 'x'), 0);
        break;
    case 4:
        CHECK_INT(files_remove(f, "/a/b/c"), 0);
        break;
    case 5:
        CHECK_INT(files_rename(f, "/new", "/a/b/c"), 0);
        break;
    case 6:
        CHECK_INT(files_rename(f, "/a/b", "/b"), 0);
        break;
    case 7:
        CHECK_INT(files_mount(f, "/a/b"), 0);
        break;
    case 8:
        CHECK_INT(files_rename(f, "/m", "/l"), 0);
        break;
    case 9:
        CHECK_INT(files_mode(f, "/a/b/c", 0), 0);
        break;
    default:
        /* The directory is replaced, and the old one emptied: the file was always there. */
        CHECK_INT(files_rename(f, "/a/b", "/b"), 0);
        CHECK_INT(files_rename(f, "/n", "/a/b"), 0);
        CHECK_INT(files_remove(f, "/b/c"), 0);
        break;
    }
}

static int step_number;
static int step_of_change;

static void change_at_step(struct files *f)
{
    if (++step_number == step_of_change) {
        change_number(f, (int)f->changes);
    }
}

static void test_each_step(void)
{
    static const char *const paths[] = {"/a/b/c", "/a/b", "/l"};

    for (int number = 0; number < 11; number++) {
        for (uint32_t which = 0; which < 24; which++) {
            enum watch_kind kind = (enum watch_kind)(1 + which % 4);
            const char *path = paths[which / 4 % 3];

            for (step_of_change = 1;; step_of_change++) {
                struct files *f = start(FINE, 64);
                struct files_truth before;
                struct files_truth now;
                bool over;

                CHECK_INT(files_make(f, "/new", REGULAR, NULL), 0);
                CHECK_INT(files_make(f, "/n", DIRECTORY, NULL), 0);
                CHECK_INT(files_make(f, "/n/c", REGULAR, NULL), 0);
                CHECK_INT(files_make(f, "/l", LINK, "a/b/c"), 0);
                CHECK_INT(files_make(f, "/m", LINK, "a/b"), 0);
                CHECK_INT(files_mode(f, "/a/b", which < 12 ? MAY_SEARCH : 5), 0);
                files_pass(f, 1000);
                before = files_truth(f, path);
                CHECK_INT(files_ask(f, 1, kind, path), 0);
                f->changes = (size_t)number;
                step_number = 0;
                f->between = change_at_step;
                CHECK_INT(files_run(f, 50), 0);
                over = step_number < step_of_change;
                f->between = NULL;
                CHECK_INT(files_run(f, 12000), 0);
                now = files_truth(f, path);
                CHECK(files_right(f, kind, path, &f->heard[1]));
                /* It was said before the change, or only what is so afterwards. */
                CHECK(f->heard[1].count <= 2);
                if (number == 10 && kind != WATCH_NOT_EMPTY) {
                    CHECK_INT(f->heard[1].absences, 0);
                }
                if (kind == WATCH_CHANGE && f->heard[1].count == 2) {
                    CHECK(memcmp(&before, &now, sizeof(now)) != 0);
                }
                files_free(f);
                if (over) {
                    break;
                }
            }
            CHECK(step_of_change > 8);
        }
    }
}

static int one_life(struct files *f)
{
    int error = files_ask(f, 1, WATCH_CHANGE, "/a/b/c");

    if (error == 0) {
        error = files_ask(f, 2, WATCH_CONTENT, "/a/b/c");
    }
    if (error == 0) {
        error = files_ask(f, 3, WATCH_NOT_EMPTY, "/a/b");
    }
    if (error == 0) {
        error = files_run(f, 1000);
    }
    (void)files_rename(f, "/a/b", "/a/x");
    (void)files_rename(f, "/a/x", "/a/b");
    (void)files_mode(f, "/a/b/c", 5);
    if (error == 0) {
        error = files_run(f, 1000);
    }
    return error == 0 ? files_forget(f, 2) : error;
}

static void test_memory(void)
{
    for (long at = 1;; at++) {
        struct files *f = start(FINE, 64);
        int error;

        files_restart(f);
        f->fail_at = at;
        error = one_life(f);
        if (f->fail_at > 0) {
            CHECK_INT(error, 0);
            files_free(f);
            CHECK(at > 15);
            return;
        }
        /* A larger table is the only thing that it can do without. */
        CHECK(error == ENOMEM || error == 0);
        files_free(f);
    }
}

/* launchd asks what a path is now. */
static void test_asked(void)
{
    unsigned char message[WATCH_WIRE_HEADER + 1] = {0};
    struct files *f = start(FINE, 64);
    int wait_ms = 0;

    CHECK_INT(files_ask(f, 1, WATCH_NOT_EMPTY, "/a/b"), 0);
    CHECK_INT(files_ask(f, 2, WATCH_EXISTS, "/a/x"), 0);
    CHECK_INT(files_ask(f, 3, WATCH_CHANGE, "/a"), 0);
    CHECK_INT(news(f, 1), 1);
    CHECK(is_there(f, 1) && !is_there(f, 2));
    /* The answer comes when nothing is new, and is no news. */
    CHECK_INT(files_look(f, 1), 0);
    CHECK_INT(files_look(f, 1), 0);
    CHECK_INT(news(f, 1), 0);
    CHECK(f->heard[1].looked == 1 && f->heard[1].looked_there);
    CHECK_INT(news(f, 1), 0);
    CHECK_INT(f->heard[1].looked, 1);
    /* It has what a change made of the path, which is then not said once more. */
    CHECK_INT(files_remove(f, "/a/b/c"), 0);
    CHECK_INT(files_make(f, "/a/x", REGULAR, NULL), 0);
    CHECK_INT(files_look(f, 1), 0);
    CHECK_INT(files_look(f, 2), 0);
    CHECK_INT(files_run(f, 1), 0);
    CHECK(f->heard[1].looked == 2 && !f->heard[1].looked_there);
    CHECK(f->heard[2].looked == 1 && f->heard[2].looked_there);
    CHECK_INT(news(f, 1) + news(f, 2), 0);
    CHECK(!is_there(f, 1) && is_there(f, 2));
    /* It does not wait until the path is left alone. */
    f->between = name_always;
    CHECK_INT(files_look(f, 1), 0);
    CHECK_INT(files_run(f, 1), 0);
    CHECK_INT(f->heard[1].looked, 3);
    f->between = NULL;
    CHECK_INT(files_run(f, 4000), 0);
    /* What a look found before the request came is not the answer. */
    CHECK_INT(files_ask(f, 4, WATCH_EXISTS, "/a/y"), 0);
    CHECK_INT(watch_paths_turn(f->paths, &wait_ms), 0);
    CHECK_INT(wait_ms, 0);
    CHECK_INT(f->heard[4].count, 0);
    CHECK_INT(files_make(f, "/a/y", REGULAR, NULL), 0);
    CHECK_INT(files_look(f, 4), 0);
    CHECK_INT(files_run(f, 1), 0);
    CHECK(f->heard[4].looked == 1 && f->heard[4].looked_there);
    CHECK_INT(news(f, 4), 0);
    /* Only for a path that it has, of a kind that is there or not, and with nothing more. */
    CHECK_INT(files_look(f, 9), EPROTO);
    files_restart(f);
    CHECK_INT(files_ask(f, 3, WATCH_CHANGE, "/a"), 0);
    CHECK_INT(files_look(f, 3), EPROTO);
    files_restart(f);
    CHECK_INT(files_ask(f, 1, WATCH_EXISTS, "/a"), 0);
    watch_wire_header(message, sizeof(message), WATCH_WIRE_LOOK, 1);
    CHECK_INT(watch_paths_take(f->paths, message, sizeof(message)), EPROTO);
    files_free(f);
}

static void hear_nothing(struct files *f, const unsigned char *bytes, size_t length)
{
    (void)f;
    (void)bytes;
    (void)length;
}

static void test_requests(void)
{
    unsigned char bytes[2048];
    uint32_t seed = 77;
    struct files *f = start(FINE, 64);

    CHECK_INT(files_ask(f, 1, WATCH_CHANGE, "/a"), 0);
    CHECK_INT(files_ask(f, 1, WATCH_CHANGE, "/a"), EPROTO);
    files_restart(f);
    CHECK_INT(files_ask(f, 1, WATCH_CHANGE, "a"), EPROTO);
    files_restart(f);
    CHECK_INT(files_ask(f, 1, WATCH_CHANGE, ""), EPROTO);
    files_restart(f);
    CHECK_INT(files_ask(f, 1, (enum watch_kind)5, "/a"), EPROTO);
    files_restart(f);
    CHECK_INT(files_ask(f, 0, WATCH_CHANGE, "/a"), EPROTO);
    files_restart(f);
    CHECK_INT(files_forget(f, 9), EPROTO);
    /* Damaged ones: any answer is right that is not a crash. */
    f->said = hear_nothing;
    for (int round = 0; round < 3000; round++) {
        size_t length = 0;

        files_restart(f);
        while (length < 1000) {
            uint32_t dice = next_random(&seed);
            size_t size = WATCH_WIRE_HEADER + 4 + 1 + dice % 9;

            for (size_t i = 0; i < size; i++) {
                bytes[length + i] = "/ab."[next_random(&seed) % 4];
            }
            watch_wire_header(bytes + length, (uint32_t)size, WATCH_WIRE_WATCH, 1 + dice % 70);
            watch_wire_put(bytes + length + WATCH_WIRE_HEADER, 1 + dice % 4);
            bytes[length + WATCH_WIRE_HEADER + 4] = '/';
            length += size;
        }
        for (uint32_t n = next_random(&seed) % 4; n != 0; n--) {
            bytes[next_random(&seed) % length] = (unsigned char)next_random(&seed);
        }
        for (size_t at = 0; at < length;) {
            size_t n = 1 + next_random(&seed) % 200;

            n = n < length - at ? n : length - at;
            if (watch_paths_take(f->paths, bytes + at, n) != 0 || files_run(f, 10) != 0) {
                break;
            }
            at += n;
        }
    }
    files_free(f);
}

void run_paths_tests(void)
{
    test_file();
    test_missing();
    test_links();
    test_mounts();
    test_rights();
    test_specials();
    test_content();
    test_ticks();
    test_names();
    test_busy();
    test_deep();
    test_descriptors();
    test_faults();
    test_each_step();
    test_memory();
    test_asked();
    test_requests();
}
