/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * reach_answer_wait on a socket pair that stands for the routing socket: the answer is found among
 * other messages, and the wait ends when its time is up, also while other messages keep coming.
 */

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "reachability_route.h"

static unsigned checks;
static int failures;

#define CHECK(what)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(what)) {                                                                             \
            printf("wait.c:%d: %s\n", __LINE__, #what);                                            \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static int64_t now_ms(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* A bare answer (struct rt_msghdr of the pinned xnu, no addresses) sent to the other end. */
static void answer_send(int to, int32_t sequence, int32_t pid)
{
    uint8_t bytes[92] = {92, 0, 5, 4};
    int32_t flags = 0x1 | 0x2; /* RTF_UP | RTF_GATEWAY */

    memcpy(bytes + 8, &flags, 4);
    memcpy(bytes + 16, &pid, 4);
    memcpy(bytes + 20, &sequence, 4);
    if (send(to, bytes, sizeof(bytes), 0) != (ssize_t)sizeof(bytes)) {
        printf("wait.c: send: %s\n", strerror(errno));
        failures++;
    }
}

struct talker {
    int to;
    int count;
};

/* Messages for somebody else, one every 20 ms. */
static void *talk(void *argument)
{
    struct talker *talker = argument;
    struct timespec pause = {0, 20 * 1000 * 1000};
    int at;

    for (at = 0; at < talker->count; at++) {
        answer_send(talker->to, 1000 + at, 77);
        nanosleep(&pause, NULL);
    }
    return NULL;
}

int main(void)
{
    struct reach_answer answer;
    struct talker talker;
    pthread_t thread;
    int64_t start, took;
    int pair[2];

    if (socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == -1) {
        printf("wait.c: socketpair: %s\n", strerror(errno));
        return 1;
    }

    /* The answer is there already. */
    answer_send(pair[1], 7, 42);
    memset(&answer, 0, sizeof(answer));
    CHECK(reach_answer_wait(pair[0], 7, 42, 1000, &answer) == 0);
    CHECK(answer.sequence == 7 && answer.pid == 42);
    CHECK(answer.route_flags == (REACH_ROUTE_UP | REACH_ROUTE_GATEWAY));

    /* It comes after messages with another sequence number, another process, and no sense. */
    answer_send(pair[1], 8, 42);
    answer_send(pair[1], 9, 43);
    CHECK(send(pair[1], "short", 5, 0) == 5);
    answer_send(pair[1], 9, 42);
    memset(&answer, 0, sizeof(answer));
    CHECK(reach_answer_wait(pair[0], 9, 42, 1000, &answer) == 0);
    CHECK(answer.sequence == 9 && answer.pid == 42);

    /* Nothing comes: the wait ends when its time is up, and not before. */
    memset(&answer, 0x5a, sizeof(answer));
    start = now_ms();
    errno = 0;
    CHECK(reach_answer_wait(pair[0], 10, 42, 200, &answer) == -1);
    CHECK(errno == ETIMEDOUT);
    took = now_ms() - start;
    CHECK(took >= 200 && took < 1500);
    CHECK(answer.sequence == 0x5a5a5a5a);

    /* No time at all. */
    errno = 0;
    CHECK(reach_answer_wait(pair[0], 10, 42, 0, &answer) == -1);
    CHECK(errno == ETIMEDOUT);

    /* Other messages keep coming for two seconds: the limit is for the whole wait. */
    talker.to = pair[1];
    talker.count = 100;
    if (pthread_create(&thread, NULL, talk, &talker) != 0) {
        printf("wait.c: pthread_create failed\n");
        return 1;
    }
    start = now_ms();
    errno = 0;
    CHECK(reach_answer_wait(pair[0], 11, 42, 300, &answer) == -1);
    CHECK(errno == ETIMEDOUT);
    took = now_ms() - start;
    CHECK(took >= 300 && took < 1500);
    pthread_join(thread, NULL);

    /* What the talker left is skipped, and the answer behind it is found. */
    answer_send(pair[1], 12, 42);
    CHECK(reach_answer_wait(pair[0], 12, 42, 1000, &answer) == 0);
    CHECK(answer.sequence == 12);

    /* A socket that cannot be read is an error of its own, at once. */
    close(pair[0]);
    start = now_ms();
    errno = 0;
    CHECK(reach_answer_wait(pair[0], 13, 42, 1000, &answer) == -1);
    CHECK(errno != ETIMEDOUT && errno != 0);
    CHECK(now_ms() - start < 500);
    close(pair[1]);

    if (failures) {
        printf("systemconfiguration_reachability: wait: %d of %u checks failed\n", failures,
               checks);
        return 1;
    }
    printf("systemconfiguration_reachability: wait: %u checks passed\n", checks);
    return 0;
}
