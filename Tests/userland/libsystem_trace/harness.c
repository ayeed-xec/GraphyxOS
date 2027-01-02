/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The GRAPHYX Authors
 *
 * Host behaviour harness for Libraries/libsystem_trace/src/trace.c
 * (Docs/spec/libsystem_trace.md, Docs/spec/os-log.md). It replaces
 * libsystem_platform's _os_log_simple_shim with a recorder and checks what
 * the library formats and sends.
 */

#include <os/log.h>
#include <os/log_private.h>

#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "harness.h"

char last_subsystem[256];
char last_message[4096];
int last_subsystem_null;
int sent;
int last_type;
int failures;

void _os_log_simple_shim(uint8_t type, const char *subsystem, const char *message)
{
    sent++;
    last_type = type;
    last_subsystem_null = subsystem == NULL;
    snprintf(last_subsystem, sizeof(last_subsystem), "%s", subsystem ? subsystem : "");
    snprintf(last_message, sizeof(last_message), "%s", message ? message : "");
}

static void call_4syslog(os_log_t log, os_log_type_t type, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    os_log_with_args_4syslog(log, type, fmt, ap, (void *)0x1000);
    va_end(ap);
}

/* Threads that ask for the same 64 pairs in another order each get the same handles. */
enum { THREADS = 8, PAIRS = 64 };
static os_log_t seen[THREADS][PAIRS];

static void *ask(void *number)
{
    size_t const thread = (size_t)(uintptr_t)number;

    for (size_t i = 0; i < PAIRS; i++) {
        size_t const pair = (i * (2 * thread + 1)) % PAIRS;
        char category[16];

        snprintf(category, sizeof(category), "%zu", pair);
        seen[thread][pair] = os_log_create("org.graphyx.threads", category);
    }
    return NULL;
}

static void at_once(void)
{
    pthread_t threads[THREADS];

    for (size_t i = 0; i < THREADS; i++) {
        CHECK(pthread_create(&threads[i], NULL, ask, (void *)(uintptr_t)i) == 0);
    }
    for (size_t i = 0; i < THREADS; i++) {
        CHECK(pthread_join(threads[i], NULL) == 0);
    }
    for (size_t i = 0; i < PAIRS; i++) {
        for (size_t thread = 1; thread < THREADS; thread++) {
            CHECK(seen[thread][i] != NULL && seen[thread][i] == seen[0][i]);
        }
        CHECK(i == 0 || seen[0][i] != seen[0][i - 1]);
    }
}

void reset(void)
{
    sent = 0;
    last_type = -1;
    last_subsystem_null = 0;
    last_subsystem[0] = '\0';
    last_message[0] = '\0';
}

int main(void)
{
    char buf[16];
    char small[8];
    const char *in_fmt = NULL;
    os_log_t log;
    struct os_log_pack_s pack;

    CHECK(sizeof(os_log_type_t) == 1);
    CHECK(os_log_type_enabled(OS_LOG_DEFAULT, OS_LOG_TYPE_DEFAULT));
    CHECK(!os_log_type_enabled(OS_LOG_DISABLED, OS_LOG_TYPE_ERROR));

    {
        char sub[] = "org.graphyx.test";
        char cat[16] = "unit";
        log = os_log_create(sub, cat);
        strcpy(sub, "mutated");
        strcpy(cat, "mutated");
    }
    CHECK(log != OS_LOG_DISABLED && log != OS_LOG_DEFAULT);
    CHECK(os_log_type_enabled(log, OS_LOG_TYPE_DEBUG));
    CHECK(os_log_create("org.graphyx.test", "unit") == log);
    CHECK(os_log_create("org.graphyx.test", "other") != log);
    CHECK(os_log_create("org.graphyx.other", "unit") != log);
    CHECK(os_log_create(NULL, "unit") != log);
    CHECK(os_log_create(NULL, NULL) == os_log_create(NULL, NULL));
    at_once();

    reset();
    _os_log_internal(NULL, log, OS_LOG_TYPE_ERROR, "value %d %s", 42, "ok");
    CHECK(sent == 1);
    CHECK(last_type == OS_LOG_TYPE_ERROR);
    CHECK(!last_subsystem_null && strcmp(last_subsystem, "org.graphyx.test") == 0);
    CHECK(strcmp(last_message, "value 42 ok") == 0);

    reset();
    _os_log_internal(NULL, OS_LOG_DEFAULT, OS_LOG_TYPE_DEFAULT, "%s", "plain");
    CHECK(sent == 1 && last_subsystem_null);
    CHECK(last_type == OS_LOG_TYPE_DEFAULT);
    CHECK(strcmp(last_message, "plain") == 0);

    reset();
    _os_log_internal(NULL, OS_LOG_DISABLED, OS_LOG_TYPE_ERROR, "dropped %d", 1);
    CHECK(sent == 0);

    {
        char longfmt[700];
        char expect[700];
        memset(longfmt, 'a', sizeof(longfmt) - 1);
        longfmt[0] = 'X';
        longfmt[sizeof(longfmt) - 1] = '\0';
        memset(expect, 'a', sizeof(expect) - 1);
        expect[0] = 'X';
        expect[sizeof(expect) - 1] = '\0';
        reset();
        _os_log_internal(NULL, OS_LOG_DEFAULT, OS_LOG_TYPE_INFO, "%s", longfmt);
        CHECK(sent == 1);
        CHECK(strcmp(last_message, expect) == 0);
    }

    reset();
    CHECK(os_log_send_and_compose(OS_LOG_F_SEND | OS_LOG_F_COMPOSE, &in_fmt, buf, sizeof(buf), log,
                                  OS_LOG_TYPE_ERROR, "n=%d", 7) == buf);
    CHECK(strcmp(buf, "n=7") == 0);
    CHECK(in_fmt != NULL && strcmp(in_fmt, "n=%d") == 0);
    CHECK(sent == 1 && strcmp(last_message, "n=7") == 0);
    CHECK(last_type == OS_LOG_TYPE_ERROR);

    reset();
    in_fmt = NULL;
    {
        char *out =
            os_log_send_and_compose(OS_LOG_F_COMPOSE, &in_fmt, small, sizeof(small), OS_LOG_DEFAULT,
                                    OS_LOG_TYPE_DEFAULT, "a long message %d", 12345);
        CHECK(out != NULL && out != small);
        CHECK(strcmp(out, "a long message 12345") == 0);
        CHECK(sent == 0);
        free(out);
    }
    CHECK(in_fmt != NULL && strcmp(in_fmt, "a long message %d") == 0);

    reset();
    CHECK(os_log_send_and_compose(OS_LOG_F_SEND, NULL, NULL, 0, log, OS_LOG_TYPE_DEBUG, "send %s",
                                  "only") == NULL);
    CHECK(sent == 1 && strcmp(last_message, "send only") == 0);
    CHECK(last_type == OS_LOG_TYPE_DEBUG);

    reset();
    CHECK(os_log_send_and_compose(0, NULL, buf, sizeof(buf), log, OS_LOG_TYPE_ERROR, "none") ==
          NULL);
    CHECK(sent == 0);

    reset();
    pack.olp_format = "pack message";
    pack.olp_size = strlen(pack.olp_format) + 1;
    CHECK(os_log_pack_send_and_compose(&pack, log, OS_LOG_TYPE_ERROR, buf, sizeof(buf)) == buf);
    CHECK(strcmp(buf, "pack message") == 0);
    CHECK(sent == 1 && strcmp(last_message, "pack message") == 0);
    {
        char tiny[4];
        char *out = os_log_pack_send_and_compose(&pack, OS_LOG_DEFAULT, OS_LOG_TYPE_DEFAULT, tiny,
                                                 sizeof(tiny));
        CHECK(out != NULL && out != tiny);
        CHECK(out != NULL && strcmp(out, "pack message") == 0);
        CHECK(sent == 2 && last_subsystem_null);
        free(out);
    }
    CHECK(os_log_pack_send_and_compose(NULL, log, OS_LOG_TYPE_ERROR, buf, sizeof(buf)) == NULL);

    CHECK(os_log_shim_enabled(&pack));
    CHECK(!os_log_shim_enabled(NULL));

    reset();
    call_4syslog(log, OS_LOG_TYPE_INFO, "sys %d %s", 42, "ok");
    CHECK(sent == 1 && strcmp(last_message, "sys 42 ok") == 0);
    CHECK(last_type == OS_LOG_TYPE_INFO);
    CHECK(!last_subsystem_null && strcmp(last_subsystem, "org.graphyx.test") == 0);

    signposts(log);

    if (failures != 0) {
        fprintf(stderr, "harness: %d failures\n", failures);
        return 1;
    }
    printf("harness: ok\n");
    return 0;
}
