/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "exits.h"
#include "suite.h"

#include <signal.h>
#include <string.h>

static const char *text_of(int status, int sig, uint32_t space, uint64_t code)
{
    static char text[128];
    struct exit_record record;

    memset(&record, 0, sizeof(record));
    record.status = status;
    record.signal = sig;
    record.reason.space = space;
    record.reason.code = code;
    memset(text, 'x', sizeof(text));
    exits_describe(&record, text, sizeof(text));
    return text;
}

static void test_ring(void)
{
    struct exits exits;
    struct exit_record record;

    memset(&exits, 0, sizeof(exits));
    memset(&record, 0, sizeof(record));
    CHECK(exits_get(&exits, 0) == NULL);
    for (int i = 1; i <= 11; i++) {
        record.pid = i;
        exits_add(&exits, &record);
        for (int back = 0; back < 6; back++) {
            const struct exit_record *got = exits_get(&exits, (size_t)back);

            if (back < i && back < (int)EXITS_KEPT) {
                CHECK(got != NULL && got->pid == i - back);
            }
            else {
                CHECK(got == NULL);
            }
        }
    }
}

static void test_crash(void)
{
    static const int faults[] = {SIGILL, SIGTRAP, SIGABRT, SIGFPE, SIGBUS, SIGSEGV, SIGSYS};
    struct exit_record record;

    for (int sig = 0; sig < 32; sig++) {
        bool fault = false;

        for (size_t i = 0; i < sizeof(faults) / sizeof(faults[0]); i++) {
            fault = fault || faults[i] == sig;
        }
        memset(&record, 0, sizeof(record));
        record.signal = sig;
        CHECK_INT(exits_is_crash(&record), fault);
        record.by_launchd = true;
        CHECK(!exits_is_crash(&record));
    }
    memset(&record, 0, sizeof(record));
    record.status = SIGSEGV;
    CHECK(!exits_is_crash(&record));
}

static void test_text(void)
{
    struct exit_record record;
    const char *whole;

    CHECK(strcmp(text_of(0, 0, 0, 0), "exited with status 0") == 0);
    CHECK(strcmp(text_of(3, 0, 0, 0), "exited with status 3") == 0);
    CHECK(strcmp(text_of(-1, SIGSEGV, 0, 0), "SIGSEGV") == 0);
    CHECK(strcmp(text_of(-1, SIGSEGV, 2, SIGSEGV), "SIGSEGV") == 0);
    CHECK(strcmp(text_of(-1, SIGKILL, 1, 3), "SIGKILL: jetsam (3)") == 0);
    CHECK(strcmp(text_of(-1, SIGKILL, 3, 1), "SIGKILL: codesigning (1)") == 0);
    CHECK(strcmp(text_of(-1, SIGABRT, 6, 4), "SIGABRT: dyld (4)") == 0);
    CHECK(strcmp(text_of(-1, SIGKILL, 49, 7), "SIGKILL: resources (7)") == 0);
    CHECK(strcmp(text_of(-1, SIGKILL, 50, 7), "SIGKILL: reason 50 (7)") == 0);
    CHECK(strcmp(text_of(1, 0, 7, 2), "exited with status 1: libxpc (2)") == 0);
    CHECK(strcmp(text_of(-1, 99, UINT32_MAX, UINT64_MAX),
                 "signal 99: reason 4294967295 (18446744073709551615)") == 0);

    memset(&record, 0, sizeof(record));
    record.signal = SIGKILL;
    record.reason.space = 1;
    record.reason.code = 3;
    whole = text_of(-1, SIGKILL, 1, 3);
    for (size_t cap = 0; cap <= strlen(whole) + 1; cap++) {
        char small[32];

        memset(small, 'x', sizeof(small));
        exits_describe(&record, small, cap);
        CHECK(small[cap] == 'x');
        CHECK(cap == 0 || (strlen(small) == cap - 1 && memcmp(small, whole, cap - 1) == 0));
    }
}

void run_exits_tests(void)
{
    test_ring();
    test_crash();
    test_text();
}
