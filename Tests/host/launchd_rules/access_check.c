/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * "Who may do what" (Docs/spec/launchd.md), every cell of it, written from the
 * document and not from access.c. Each triple is what root, the caller whose
 * uid is in the target, and a stranger get:
 *   F full   R reduced   - EPERM   n ENOTSUP
 * A uid in a target that has none (system, pid) must give nobody a right.
 */

#include "access.h"
#include "check.h"

#include <errno.h>
#include <string.h>

#define OWNER_UID 501
#define STRANGER_UID 502

struct expected {
    enum operation op;
    enum subject subject;
    const char *cells[4]; /* system, user/501, gui/501, pid/77 */
};

#define DOMAIN SUBJECT_DOMAIN
#define SERVICE SUBJECT_SERVICE

static const struct expected table[] = {
    /*                            system  user   gui    pid */
    {OP_BOOTSTRAP, DOMAIN, {"F--", "FF-", "F--", "n--"}},
    {OP_BOOTSTRAP, SERVICE, {"F--", "FF-", "FF-", "n--"}},
    {OP_BOOTOUT, DOMAIN, {"F--", "FF-", "FF-", "n--"}},
    {OP_BOOTOUT, SERVICE, {"F--", "FF-", "FF-", "n--"}},
    {OP_ENABLE, DOMAIN, {"F--", "FF-", "FF-", "n--"}},
    {OP_ENABLE, SERVICE, {"F--", "FF-", "FF-", "n--"}},
    {OP_DISABLE, DOMAIN, {"F--", "FF-", "FF-", "n--"}},
    {OP_DISABLE, SERVICE, {"F--", "FF-", "FF-", "n--"}},
    {OP_KICKSTART, DOMAIN, {"F--", "FF-", "FF-", "n--"}},
    {OP_KICKSTART, SERVICE, {"F--", "FF-", "FF-", "n--"}},
    {OP_WAIT_EXIT, DOMAIN, {"F--", "FF-", "FF-", "n--"}},
    {OP_WAIT_EXIT, SERVICE, {"F--", "FF-", "FF-", "n--"}},
    {OP_KILL, DOMAIN, {"F--", "FF-", "FF-", "n--"}},
    {OP_KILL, SERVICE, {"F--", "FF-", "FF-", "n--"}},
    {OP_PRINT, DOMAIN, {"FRR", "FF-", "FF-", "F--"}},
    {OP_PRINT, SERVICE, {"FRR", "FF-", "FF-", "F--"}},
    {OP_PRINT_DISABLED, DOMAIN, {"FRR", "FF-", "FF-", "n--"}},
    {OP_PRINT_DISABLED, SERVICE, {"FRR", "FF-", "FF-", "n--"}},
    {OP_BLAME, DOMAIN, {"FRR", "FF-", "FF-", "n--"}},
    {OP_BLAME, SERVICE, {"FRR", "FF-", "FF-", "n--"}},
    {OP_LIST, DOMAIN, {"FRR", "FF-", "FF-", "n--"}},
    {OP_LIST, SERVICE, {"FRR", "FF-", "FF-", "n--"}},
    {OP_SETENV, DOMAIN, {"F--", "FF-", "FF-", "n--"}},
    {OP_SETENV, SERVICE, {"F--", "FF-", "FF-", "n--"}},
    {OP_GETENV, DOMAIN, {"F--", "FF-", "FF-", "n--"}},
    {OP_GETENV, SERVICE, {"F--", "FF-", "FF-", "n--"}},
    {OP_UNSETENV, DOMAIN, {"F--", "FF-", "FF-", "n--"}},
    {OP_UNSETENV, SERVICE, {"F--", "FF-", "FF-", "n--"}},
    {OP_LIMIT_GET, DOMAIN, {"FFF", "FFF", "FFF", "n--"}},
    {OP_LIMIT_GET, SERVICE, {"FFF", "FFF", "FFF", "n--"}},
    {OP_LIMIT_SET, DOMAIN, {"F--", "F--", "F--", "n--"}},
    {OP_LIMIT_SET, SERVICE, {"F--", "F--", "F--", "n--"}},
    {OP_SUBMIT, DOMAIN, {"F--", "FF-", "FF-", "n--"}},
    {OP_SUBMIT, SERVICE, {"F--", "FF-", "FF-", "n--"}},
    {OP_REMOVE, DOMAIN, {"F--", "FF-", "FF-", "n--"}},
    {OP_REMOVE, SERVICE, {"F--", "FF-", "FF-", "n--"}},
    {OP_START, DOMAIN, {"F--", "FF-", "FF-", "n--"}},
    {OP_START, SERVICE, {"F--", "FF-", "FF-", "n--"}},
    {OP_STOP, DOMAIN, {"F--", "FF-", "FF-", "n--"}},
    {OP_STOP, SERVICE, {"F--", "FF-", "FF-", "n--"}},
    {OP_REBOOT, DOMAIN, {"F--", "F--", "F--", "n--"}},
    {OP_REBOOT, SERVICE, {"F--", "F--", "F--", "n--"}},
};

static const enum domain_kind kinds[4] = {DOMAIN_SYSTEM, DOMAIN_USER, DOMAIN_GUI, DOMAIN_PID};
static const uid_t callers[3] = {0, OWNER_UID, STRANGER_UID};

static char answer(enum operation op, enum subject subject, const struct target *target, uid_t euid)
{
    enum access access = (enum access)99;

    switch (access_check(op, subject, target, euid, &access)) {
    case 0:
        return access == ACCESS_FULL ? 'F' : access == ACCESS_REDUCED ? 'R' : '?';
    case EPERM:
        return '-';
    case ENOTSUP:
        return 'n';
    default:
        return '?';
    }
}

static void test_table(void)
{
    unsigned seen[OP_COUNT][2];
    struct target target;

    memset(seen, 0, sizeof(seen));
    memset(&target, 0, sizeof(target));
    target.uid = OWNER_UID;
    target.pid = 77;
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        const struct expected *e = &table[i];

        seen[e->op][e->subject]++;
        for (size_t kind = 0; kind < 4; kind++) {
            target.kind = kinds[kind];
            for (size_t caller = 0; caller < 3; caller++) {
                char got = answer(e->op, e->subject, &target, callers[caller]);

                if (got != e->cells[kind][caller]) {
                    printf("op %d subject %d kind %zu caller %zu: %c, want %c\n", (int)e->op,
                           (int)e->subject, kind, caller, got, e->cells[kind][caller]);
                }
                CHECK(got == e->cells[kind][caller]);
            }
        }
    }
    for (size_t op = 0; op < OP_COUNT; op++) {
        CHECK_INT(seen[op][SUBJECT_DOMAIN], 1);
        CHECK_INT(seen[op][SUBJECT_SERVICE], 1);
    }
}

static void test_unknown_values(void)
{
    struct target target;

    memset(&target, 0, sizeof(target));
    for (size_t kind = 0; kind < 4; kind++) {
        target.kind = kinds[kind];
        CHECK(answer(OP_COUNT, SUBJECT_SERVICE, &target, 0) == '-');
        CHECK(answer((enum operation) - 1, SUBJECT_SERVICE, &target, 0) == '-');
        CHECK(answer((enum operation)1000000, SUBJECT_DOMAIN, &target, 0) == '-');
        CHECK(answer(OP_PRINT, (enum subject)2, &target, 0) == '-');
        CHECK(answer(OP_BOOTSTRAP, (enum subject) - 1, &target, 0) == '-');
    }
    for (int op = 0; op < OP_COUNT; op++) {
        target.kind = (enum domain_kind)4;
        CHECK(answer((enum operation)op, SUBJECT_DOMAIN, &target, 0) == '-');
        CHECK(answer((enum operation)op, SUBJECT_SERVICE, &target, 0) == '-');
        target.kind = (enum domain_kind) - 1;
        CHECK(answer((enum operation)op, SUBJECT_DOMAIN, &target, 0) == '-');
        CHECK(answer((enum operation)op, SUBJECT_SERVICE, &target, 0) == '-');
        CHECK(answer((enum operation)op, SUBJECT_SERVICE, NULL, 0) == '-');
    }
}

static void test_ids(void)
{
    struct target target;

    memset(&target, 0, sizeof(target));
    target.kind = DOMAIN_USER;
    /* Root's own user domain is no other user's. */
    CHECK(answer(OP_PRINT, SUBJECT_DOMAIN, &target, 0) == 'F');
    CHECK(answer(OP_PRINT, SUBJECT_DOMAIN, &target, OWNER_UID) == '-');
    /* (uid_t)-1 is nobody and owns nothing. */
    target.uid = (uid_t)-1;
    CHECK(answer(OP_PRINT, SUBJECT_DOMAIN, &target, (uid_t)-1) == '-');
    target.uid = 4294967294u;
    CHECK(answer(OP_PRINT, SUBJECT_DOMAIN, &target, 4294967294u) == 'F');
}

void run_access_tests(void)
{
    test_table();
    test_unknown_values();
    test_ids();
}
