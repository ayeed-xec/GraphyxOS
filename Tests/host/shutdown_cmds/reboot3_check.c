/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * reboot3 of libxpc against every answer of launchd. The library is the real one; run.sh
 * gives reboot.c alone other names for the pipe and for nanosleep.
 */

#include "model.h"

#include <errno.h>
#include <mach/mach_init.h>
#include <reboot2.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <xpc/private.h>

#define TRIES 6

static int checks;
static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failures++;                                                                            \
            printf("%s:%d: failed: %s (errno %d, %d exchanges)\n", __FILE__, __LINE__, #cond,      \
                   errno, exchanges);                                                              \
        }                                                                                          \
    } while (0)

enum kind {
    ANSWER,   /* with "error" */
    LOST,     /* xpc_pipe_routine itself fails with the number */
    NO_ERROR, /* an answer without the key */
    WRONG,    /* the key has another type */
    NO_PIPE,
};

struct step {
    enum kind kind;
    int64_t error;
};

/* The last one goes on for ever. */
static struct step steps[8];
static int exchanges;
static int pauses;
static int64_t paused_ns;
static const char *mode;
static long fail_each; /* the allocation that fails in every try */

xpc_pipe_t played_pipe_create(mach_port_t port, uint64_t flags);
int played_pipe_routine(xpc_pipe_t pipe, xpc_object_t message, xpc_object_t *reply);
int played_nanosleep(const struct timespec *time, struct timespec *left);

static const struct step *step(void)
{
    int last = sizeof(steps) / sizeof(steps[0]) - 1;

    return &steps[exchanges < last ? exchanges : last];
}

xpc_pipe_t played_pipe_create(mach_port_t port, uint64_t flags)
{
    CHECK(port == bootstrap_port && flags == XPC_PIPE_INSIDE);
    if (step()->kind == NO_PIPE) {
        exchanges++;
        return NULL;
    }
    return xpc_dictionary_create(NULL, NULL, 0);
}

int played_nanosleep(const struct timespec *time, struct timespec *left)
{
    (void)left;
    CHECK(time->tv_sec == 0 && time->tv_nsec > 0 && time->tv_nsec < 1000000000);
    pauses++;
    paused_ns += time->tv_nsec;
    if (fail_each != 0) {
        fail_allocation(fail_each);
    }
    return 0;
}

int played_pipe_routine(xpc_pipe_t pipe, xpc_object_t message, xpc_object_t *reply)
{
    const struct step *now = step();

    (void)pipe;
    CHECK(xpc_dictionary_get_count(message) == 3);
    CHECK(xpc_dictionary_get_uint64(message, "version") == 1);
    CHECK(strcmp(xpc_dictionary_get_string(message, "op"), "reboot") == 0);
    CHECK(strcmp(xpc_dictionary_get_string(message, "mode"), mode) == 0);
    exchanges++;
    *reply = NULL;
    if (now->kind == LOST) {
        return (int)now->error;
    }
    *reply = xpc_dictionary_create(NULL, NULL, 0);
    xpc_dictionary_set_uint64(*reply, "version", 1);
    if (now->kind == ANSWER) {
        xpc_dictionary_set_int64(*reply, "error", now->error);
    }
    else if (now->kind == WRONG) {
        xpc_dictionary_set_string(*reply, "error", "0");
    }
    return 0;
}

/* The first answers up to one that is repeated. Returns errno, 0 for success. */
static int ask(int howto, struct step first, struct step second, struct step rest)
{
    void *result;

    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        steps[i] = i == 0 ? first : i == 1 ? second : rest;
    }
    exchanges = 0;
    pauses = 0;
    paused_ns = 0;
    mode = howto == RB_HALT ? "halt" : "restart";
    errno = 0;
    result = reboot3(howto);
    CHECK(result == NULL || errno != 0);
    return result != NULL ? errno : 0;
}

static int ask_once(int howto, enum kind kind, int64_t error)
{
    struct step all = {kind, error};

    return ask(howto, all, all, all);
}

static void test_answers(void)
{
    static const int final[] = {EPERM, EINVAL, ENOTSUP, EPROTONOSUPPORT, EMSGSIZE, 119};
    static const int passing[] = {ENOMEM, EAGAIN};
    static const int lost[] = {EPIPE, EIO, EBADMSG, ENOMEM};

    for (int howto = RB_AUTOBOOT; howto <= RB_HALT; howto += RB_HALT) {
        CHECK(ask_once(howto, ANSWER, 0) == 0 && exchanges == 1 && pauses == 0);
        CHECK(ask_once(howto, ANSWER, EALREADY) == 0 && exchanges == 1);
        for (size_t i = 0; i < sizeof(final) / sizeof(final[0]); i++) {
            CHECK(ask_once(howto, ANSWER, final[i]) == final[i] && exchanges == 1);
        }
        for (size_t i = 0; i < sizeof(passing) / sizeof(passing[0]); i++) {
            CHECK(ask_once(howto, ANSWER, passing[i]) == passing[i] && exchanges == TRIES);
        }
        /* A launchd that never answers does not hold the caller for long. */
        for (size_t i = 0; i < sizeof(lost) / sizeof(lost[0]); i++) {
            CHECK(ask_once(howto, LOST, lost[i]) == lost[i] && exchanges == TRIES);
            CHECK(pauses == TRIES - 1 && paused_ns == 310000000);
        }
        CHECK(ask_once(howto, NO_PIPE, 0) == EPIPE && exchanges == TRIES);
    }
    /* launchd had no memory, and then it had. */
    CHECK(ask(RB_AUTOBOOT, (struct step){ANSWER, ENOMEM}, (struct step){ANSWER, 0},
              (struct step){ANSWER, EPERM}) == 0 &&
          exchanges == 2);
    /* It began, and only its answer was lost. */
    CHECK(ask(RB_HALT, (struct step){LOST, EIO}, (struct step){ANSWER, EALREADY},
              (struct step){ANSWER, EPERM}) == 0 &&
          exchanges == 2);
    CHECK(ask(RB_HALT, (struct step){LOST, EPIPE}, (struct step){ANSWER, EPERM},
              (struct step){ANSWER, 0}) == EPERM &&
          exchanges == 2);
}

static void test_answers_that_say_nothing(void)
{
    uint64_t seed = 1;

    CHECK(ask_once(RB_AUTOBOOT, NO_ERROR, 0) == EBADMSG);
    CHECK(ask_once(RB_AUTOBOOT, WRONG, 0) == EBADMSG);
    /* Its low half is 0, which is no success. */
    CHECK(ask_once(RB_AUTOBOOT, ANSWER, INT64_C(1) << 32) == EBADMSG);
    CHECK(ask_once(RB_AUTOBOOT, ANSWER, -1) == EBADMSG);
    CHECK(ask_once(RB_AUTOBOOT, ANSWER, INT64_MIN) == EBADMSG);
    for (int i = 0; i < 20000; i++) {
        int64_t error;
        int result;

        seed = seed * 6364136223846793005u + 1442695040888963407u;
        error = (int64_t)seed >> (seed % 64);
        result = ask_once(RB_AUTOBOOT, ANSWER, error);
        if ((result == 0) != (error == 0 || error == EALREADY)) {
            CHECK(!"success that launchd did not say, or the other way round");
        }
    }
}

static void test_flags(void)
{
    for (int i = 0; i < 32; i++) {
        int flag = (int)(1u << i);

        if (flag == RB_HALT) {
            continue;
        }
        /* Refused without asking: launchd would not know what was left out. */
        CHECK(ask_once(flag, ANSWER, 0) == ENOTSUP && exchanges == 0);
        CHECK(ask_once(flag | RB_HALT, ANSWER, 0) == ENOTSUP && exchanges == 0);
    }
    CHECK(ask_once(-1, ANSWER, 0) == ENOTSUP && exchanges == 0);
}

static void test_no_memory(void)
{
    int retried = 0;
    long nth;

    for (nth = 1; nth < 1000; nth++) {
        int result;

        /* Once: the next try has it. */
        fail_allocation(nth);
        result = ask_once(RB_AUTOBOOT, ANSWER, 0);
        if (!allocation_failed()) {
            break;
        }
        /* Without a pause when it was one of launchd's, in an answer that still says 0. */
        CHECK(result == 0 && pauses <= 1);
        retried += pauses;
        /* Each time. */
        fail_each = nth;
        fail_allocation(nth);
        result = ask_once(RB_AUTOBOOT, LOST, ENOMEM);
        /* A pipe that is NULL does not say why. */
        CHECK((result == ENOMEM || result == EPIPE) && pauses == TRIES - 1);
        fail_each = 0;
        allocation_failed();
    }
    CHECK(nth < 1000 && retried > 3);
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    bootstrap_port = 4711;
    test_answers();
    test_answers_that_say_nothing();
    test_flags();
    test_no_memory();
    printf("reboot3: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
