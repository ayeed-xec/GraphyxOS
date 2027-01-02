/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The budgets of the log: no user takes the lines of the system or all lines of another
 * user, one second has a limit whoever writes, and what was lost is counted.
 */

#include "check.h"
#include "launchd.h"
#include "platform.h"

#include <string.h>

/* What one second can have: all budgets, and a line for each that lost something. */
#define SECOND_MAX (3 * LOG_BURST + LOG_USERS * LOG_USER_LINES + LOG_SHARED_LINES + 3 + LOG_USERS)

struct sink {
    struct platform platform;
    struct log log;
    uint64_t now;
    unsigned lines;
    unsigned levels[3];
    char last[LOG_LINE_MAX + 1];
    const char *wanted; /* how many lines have this in them */
    unsigned found;
};

static void sink_write(void *ctx, enum log_level level, const char *line, size_t length)
{
    struct sink *sink = ctx;

    CHECK(length <= LOG_LINE_MAX);
    memcpy(sink->last, line, length);
    sink->last[length] = '\0';
    sink->lines++;
    sink->levels[level]++;
    sink->found += sink->wanted != NULL && strstr(sink->last, sink->wanted) != NULL;
}

static uint64_t sink_clock(void *ctx)
{
    return ((struct sink *)ctx)->now;
}

static void sink_init(struct sink *sink)
{
    memset(sink, 0, sizeof(*sink));
    sink->platform.ctx = sink;
    sink->platform.log_write = sink_write;
    sink->platform.clock_monotonic_ms = sink_clock;
    log_init(&sink->log, &sink->platform);
}

static void next_second(struct sink *sink, const char *wanted)
{
    sink->now += 1000;
    sink->lines = 0;
    sink->wanted = wanted;
    sink->found = 0;
}

static void test_one_user(void)
{
    struct sink sink;

    sink_init(&sink);
    for (int i = 0; i < 9000; i++) {
        log_message_for(&sink.log, 501, (enum log_level)(i % 3), "flood");
    }
    CHECK_INT(sink.lines, LOG_USER_LINES + LOG_SHARED_LINES);
    /* The system has all of its lines. */
    sink.lines = 0;
    for (int i = 0; i < 3; i++) {
        for (unsigned k = 0; k < LOG_BURST; k++) {
            log_message(&sink.log, (enum log_level)i, "system");
        }
    }
    CHECK_INT(sink.lines, 3 * LOG_BURST);
    /* Another user has some. */
    sink.lines = 0;
    for (int i = 0; i < 100; i++) {
        log_message_for(&sink.log, 502, LOG_NOTE, "other");
    }
    CHECK_INT(sink.lines, LOG_USER_LINES);

    next_second(&sink, "launchd: user 501: 8935 log lines suppressed");
    log_message(&sink.log, LOG_INFO, "after");
    CHECK_INT(sink.found, 1);
    CHECK_INT(sink.lines, 3);
    CHECK(strcmp(sink.last, "launchd: after") == 0);
    /* It is said once, and the budgets are full again. */
    next_second(&sink, "suppressed");
    for (unsigned i = 0; i < LOG_USER_LINES + LOG_SHARED_LINES; i++) {
        log_message_for(&sink.log, 501, LOG_ERROR, "again");
    }
    CHECK_INT(sink.lines, LOG_USER_LINES + LOG_SHARED_LINES);
    CHECK_INT(sink.found, 0);
}

static void test_system(void)
{
    struct sink sink;

    sink_init(&sink);
    for (unsigned i = 0; i < LOG_BURST + 17; i++) {
        log_message(&sink.log, LOG_ERROR, "system");
        /* Root is the system. */
        log_message_for(&sink.log, 0, LOG_NOTE, "root");
    }
    CHECK_INT(sink.levels[LOG_ERROR], LOG_BURST);
    CHECK_INT(sink.levels[LOG_NOTE], LOG_BURST);
    /* The system takes nothing from a user either. */
    log_message_for(&sink.log, 501, LOG_ERROR, "user");
    CHECK(strcmp(sink.last, "launchd: user") == 0);
    next_second(&sink, "launchd: 17 log lines suppressed");
    log_message_for(&sink.log, 501, LOG_INFO, "after");
    CHECK_INT(sink.found, 2);
    CHECK_INT(sink.lines, 3);
}

/* More users than places: those without one share one, and nobody gains. */
static void test_many_users(void)
{
    struct sink sink;

    sink_init(&sink);
    for (int second = 0; second < 5; second++) {
        next_second(&sink, "launchd: other users: ");
        for (int round = 0; round < 50; round++) {
            for (uid_t uid = 501; uid < 501 + 300; uid++) {
                log_message_for(&sink.log, uid, LOG_ERROR, "crowd");
            }
        }
        for (unsigned i = 0; i < 2 * LOG_BURST; i++) {
            for (int level = 0; level < 3; level++) {
                log_message(&sink.log, (enum log_level)level, "system");
            }
        }
        CHECK(sink.lines <= SECOND_MAX);
        CHECK_INT(sink.found, second != 0);
    }

    /* One who comes late, and is one of many without a place, has no more than others. */
    next_second(&sink, "late");
    log_message(&sink.log, LOG_INFO, "tick");
    for (uid_t uid = 501; uid < 501 + LOG_USERS - 1; uid++) {
        for (unsigned i = 0; i < LOG_USER_LINES + LOG_SHARED_LINES; i++) {
            log_message_for(&sink.log, uid, LOG_ERROR, "early");
        }
    }
    for (unsigned i = 0; i < 10 * LOG_USER_LINES; i++) {
        log_message_for(&sink.log, 9000 + i % 10, LOG_ERROR, "late");
    }
    CHECK_INT(sink.found, LOG_USER_LINES);
}

static void test_odd_calls(void)
{
    struct sink sink;

    sink_init(&sink);
    log_message(NULL, LOG_ERROR, "nobody");
    log_message_for(NULL, 501, LOG_ERROR, "nobody");
    log_message_for(&sink.log, 501, (enum log_level)3, "no level");
    CHECK_INT(sink.lines, 0);
    log_message_for(&sink.log, 501, LOG_ERROR, "%s", "a\nb\x1b[2J\x7f");
    CHECK(strcmp(sink.last, "launchd: a?b?[2J?") == 0);
    /* Nor a byte over 0x7e: the controls of an 8-bit terminal, and marks that turn a line. */
    log_message_for(&sink.log, 501, LOG_ERROR, "%s",
                    "c\x9b"
                    "2Jd\xe2\x80\xae"
                    "e\xff");
    CHECK(strcmp(sink.last, "launchd: c?2Jd???e?") == 0);
    log_message_for(&sink.log, 501, LOG_ERROR, "%1000d", 7);
    CHECK_INT(strlen(sink.last), LOG_LINE_MAX);
    /* A clock that goes back starts a new second and does not stop the log. */
    sink.now = 5000;
    log_message(&sink.log, LOG_ERROR, "then");
    sink.now = 10;
    log_message(&sink.log, LOG_ERROR, "now");
    CHECK(strcmp(sink.last, "launchd: now") == 0);
}

void run_log_tests(void)
{
    test_one_user();
    test_system();
    test_many_users();
    test_odd_calls();
}
