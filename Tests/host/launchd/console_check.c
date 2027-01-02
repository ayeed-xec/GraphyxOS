/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The console store: a console that takes no more never holds launchd up, what is kept
 * leaves whole and in order, what is lost is counted and said, and nothing stays kept.
 */

#include "check.h"
#include "console.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OUT_MAX (8u * 1024u * 1024u)
#define LINE_BYTES 47u /* of a line of the test, with its end */

struct out {
    struct console console;
    char *bytes; /* what the console took */
    size_t length;
    size_t room;      /* bytes it takes before EAGAIN */
    size_t at_most;   /* bytes of one write; 0 is all */
    int error;        /* of the next writes, until renewed */
    unsigned renews;  /* how often a new console was asked for */
    int renew_result; /* what the asking gives */
    unsigned wanted;  /* calls of want_room */
    unsigned writes;
};

static ssize_t out_write(void *ctx, const char *bytes, size_t length)
{
    struct out *o = ctx;

    o->writes++;
    if (o->error != 0) {
        errno = o->error;
        return -1;
    }
    if (o->room == 0) {
        errno = EAGAIN;
        return -1;
    }
    if (length > o->room) {
        length = o->room;
    }
    if (o->at_most != 0 && length > o->at_most) {
        length = o->at_most;
    }
    CHECK(o->length + length <= OUT_MAX);
    memcpy(o->bytes + o->length, bytes, length);
    o->length += length;
    o->room -= length;
    return (ssize_t)length;
}

static void out_want_room(void *ctx)
{
    struct out *o = ctx;

    o->wanted++;
}

static int out_renew(void *ctx)
{
    struct out *o = ctx;

    o->renews++;
    if (o->renew_result == 0) {
        o->error = 0;
    }
    return o->renew_result;
}

static const struct console_ops out_ops = {out_write, out_want_room, out_renew};

static struct out *out_new(void)
{
    struct out *o = calloc(1, sizeof(*o));

    if (o == NULL || (o->bytes = malloc(OUT_MAX)) == NULL) {
        abort();
    }
    console_init(&o->console, &out_ops, o);
    return o;
}

static void out_free(struct out *o)
{
    free(o->bytes);
    free(o);
}

static void line(struct out *o, unsigned number)
{
    char text[64];
    int n = snprintf(text, sizeof(text), "line %08u of the test, with some more text", number);

    console_line(&o->console, text, (size_t)n);
}

/*
 * Reads what the console took: every line whole, the numbers rising, and the lost ones said.
 * Returns the lines of the test that arrived; *said is the sum of what the notices say.
 */
static unsigned read_out(struct out *o, unsigned long long *said)
{
    unsigned lines = 0;
    long long last = -1;
    size_t at = 0;

    *said = 0;
    while (at < o->length) {
        const char *end = memchr(o->bytes + at, '\n', o->length - at);
        unsigned long long lost;
        unsigned number;
        char rest[8];

        CHECK(end != NULL);
        if (end == NULL) {
            break;
        }
        if (sscanf(o->bytes + at, "[E] launchd: console: %llu lines los%1[t]", &lost, rest) == 2) {
            CHECK(lost > 0);
            *said += lost;
        }
        else {
            CHECK_INT(sscanf(o->bytes + at, "line %8u of the test, with some more tex%1[t]",
                             &number, rest),
                      2);
            CHECK_INT((size_t)(end - (o->bytes + at)), LINE_BYTES - 1);
            CHECK((long long)number > last);
            last = number;
            lines++;
        }
        at = (size_t)(end - o->bytes) + 1;
    }
    return lines;
}

static void test_room(void)
{
    struct out *o = out_new();
    unsigned long long said;

    o->room = OUT_MAX;
    for (unsigned i = 0; i < 1000; i++) {
        line(o, i);
    }
    CHECK_INT(read_out(o, &said), 1000);
    CHECK_INT(said, 0);
    CHECK(!console_pending(&o->console));
    CHECK_INT(o->wanted, 0);
    CHECK_INT(o->writes, 1000); /* one for a line */
    out_free(o);
}

static void test_no_room(void)
{
    struct out *o = out_new();
    unsigned long long said;
    unsigned writes;
    unsigned got;

    /* Nothing is taken: the store fills, the rest is counted, and no call waits or repeats. */
    for (unsigned i = 0; i < 5000; i++) {
        line(o, i);
    }
    CHECK_INT(o->length, 0);
    CHECK(console_pending(&o->console));
    CHECK_INT(o->wanted, 1); /* asked once, however many lines */
    CHECK(o->writes <= 5000);
    CHECK_INT(o->console.lost, 5000 - CONSOLE_KEPT_MAX / LINE_BYTES);
    CHECK_INT(o->console.lost_ever, o->console.lost);
    /* Room for a part: what leaves is whole lines in order, and it asks again. */
    o->room = 1000;
    o->at_most = 7;
    console_ready(&o->console);
    CHECK_INT(o->length, 1000);
    CHECK_INT(o->wanted, 2);
    /* Lines that come now stand behind the kept ones, and behind the count. */
    o->room = OUT_MAX;
    writes = o->writes;
    line(o, 5000);
    CHECK(o->writes > writes);
    console_ready(&o->console);
    CHECK(!console_pending(&o->console));
    got = read_out(o, &said);
    CHECK_INT(got + said, 5001);
    CHECK_INT(said, 5000 - CONSOLE_KEPT_MAX / LINE_BYTES);
    CHECK_INT(o->console.lost, 0);
    /* The count alone, when no line follows. */
    o->length = 0;
    o->room = 0;
    for (unsigned i = 0; i < 3000; i++) {
        line(o, 6000 + i);
    }
    o->room = OUT_MAX;
    o->at_most = 0;
    console_ready(&o->console);
    CHECK(!console_pending(&o->console));
    got = read_out(o, &said);
    CHECK(said > 0);
    CHECK_INT(got + said, 3000);
    CHECK(o->length > 40 && memcmp(o->bytes + o->length - 11, "lines lost\n", 11) == 0);
    out_free(o);
}

static void test_gone(void)
{
    struct out *o = out_new();
    unsigned long long said;

    o->room = OUT_MAX;
    o->error = EIO;
    line(o, 1);
    CHECK_INT(o->renews, 1);
    CHECK_INT(read_out(o, &said), 1); /* on the new console */
    /* No new console: kept, asked for once in a call, and no call repeats without end. */
    o->error = ENXIO;
    o->renew_result = -1;
    for (unsigned i = 2; i < 100; i++) {
        line(o, i);
    }
    CHECK_INT(o->renews, 99);
    CHECK(console_pending(&o->console));
    o->renew_result = 0;
    console_ready(&o->console);
    CHECK_INT(read_out(o, &said), 99);
    CHECK(!console_pending(&o->console));
    /* A line that no store holds is lost and counted, and the next one goes out. */
    {
        static char big[CONSOLE_KEPT_MAX + 1];

        memset(big, 'x', sizeof(big));
        console_line(&o->console, big, sizeof(big));
        CHECK_INT(o->console.lost, 1);
        console_line(&o->console, big, 0);
        CHECK_INT(o->console.lost, 0);
        CHECK(!console_pending(&o->console));
    }
    out_free(o);
}

/* Room for a line but not for the count before it: the line is lost too, nothing overflows. */
static void test_no_room_for_the_count(void)
{
    struct out *o = out_new();
    unsigned long long said;
    uint64_t lost;
    unsigned got;

    for (unsigned i = 0; i < 2000; i++) {
        line(o, i);
    }
    o->room = LINE_BYTES - (CONSOLE_KEPT_MAX - o->console.kept);
    console_ready(&o->console);
    CHECK_INT(CONSOLE_KEPT_MAX - o->console.kept, LINE_BYTES);
    lost = o->console.lost;
    line(o, 2000);
    CHECK_INT(o->console.lost, lost + 1);
    CHECK_INT(CONSOLE_KEPT_MAX - o->console.kept, LINE_BYTES);
    o->room = OUT_MAX;
    console_ready(&o->console);
    got = read_out(o, &said);
    CHECK_INT(got + said, 2001);
    CHECK_INT(said, lost + 1);
    out_free(o);
}

/* Any order of room, parts, errors and lines: all lines arrive or are counted, in order. */
static void test_any_order(void)
{
    struct out *o = out_new();
    unsigned long long said;
    unsigned state = 12345;
    unsigned sent = 0;
    unsigned got;

    for (unsigned i = 0; i < 200000; i++) {
        state = state * 1103515245u + 12345u;
        switch ((state >> 16) % 8) {
        case 0:
            o->room = (state >> 8) % 9000;
            o->at_most = (state >> 4) % 100;
            console_ready(&o->console);
            break;
        case 1:
            o->error = (state >> 8) % 4 == 0 ? EIO : 0;
            o->renew_result = (state >> 12) % 2 == 0 ? 0 : -1;
            break;
        default:
            line(o, sent++);
            break;
        }
        CHECK(o->console.kept <= CONSOLE_KEPT_MAX && o->console.first < CONSOLE_KEPT_MAX);
        if (o->length > OUT_MAX / 2) {
            got = read_out(o, &said);
            CHECK(got > 0);
            o->length = 0;
        }
    }
    o->error = 0;
    o->renew_result = 0;
    o->room = OUT_MAX / 4;
    o->at_most = 0;
    console_ready(&o->console);
    CHECK(!console_pending(&o->console));
    CHECK_INT(o->console.lost, 0);
    (void)read_out(o, &said);
    out_free(o);
}

void run_console_tests(void)
{
    test_room();
    test_no_room();
    test_gone();
    test_no_room_for_the_count();
    test_any_order();
}
