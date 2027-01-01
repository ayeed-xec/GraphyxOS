/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LAUNCHCTL_CHECK_H
#define LAUNCHCTL_CHECK_H

#include "launchctl.h"

#include <stdio.h>
#include <string.h>

extern int checks;
extern int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failures++;                                                                            \
            printf("%s:%d: failed: %s\n  out: %.500s\n  err: %.500s\n  log: %.500s\n", __FILE__,   \
                   __LINE__, #cond, fake.out != NULL ? fake.out : "",                              \
                   fake.err != NULL ? fake.err : "", fake.log);                                    \
        }                                                                                          \
    } while (0)

/* A launchd that writes down each request and answers with what a test gave it. */
extern struct fake {
    uid_t euid;
    char root[1024];
    char home[1024];
    struct value *(*answer)(int nth, const struct value *request);
    int send_error;
    /* What happened: "op=print target=system;" for each request, "enter 501;" "leave;". */
    char log[65536];
    int requests;
    bool as_user;
    int enter_error;
    /* The data under "plist" of the last request. */
    char plist[4096];
    char *out;
    char *err;
} fake;

/* Runs launchctl with the arguments up to NULL and returns its status. */
int run(const char *argument, ...) __attribute__((sentinel));
int run_arguments(int argc, char **argv);
bool asked(const char *log);
bool said(const char *text);    /* on stderr */
bool printed(const char *text); /* on stdout */

/* Without an error, for more keys. */
struct value *reply_ok(void);
struct value *reply_error(int64_t error);
struct value *answer_ok(int nth, const struct value *request); /* and saved */
struct value *answer_unsaved(int nth, const struct value *request);

/* The nth allocation from now on fails; 0 for none. */
extern long fail_at;
extern bool allocation_failed;

void run_files_tests(const char *directory);

#endif
