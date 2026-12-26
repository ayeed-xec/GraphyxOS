/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Threads, and what they wait on. */

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <time.h>

#include "check.h"

#define THREADS 8
#define ROUNDS 20000

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static pthread_key_t key;
static _Thread_local uintptr_t own = 5;
static atomic_int destroyed;
static int initialized;
static int turn;
static long counter;

static void initialize(void)
{
    initialized++;
}

static void destroy(void *value)
{
    if (value != NULL)
        atomic_fetch_add(&destroyed, 1);
}

static void *count(void *argument)
{
    const uintptr_t number = (uintptr_t)argument;

    pthread_once(&once, initialize);
    pthread_setspecific(key, &lock);
    own += number;
    for (int i = 0; i < ROUNDS; i++) {
        pthread_mutex_lock(&lock);
        counter++;
        pthread_mutex_unlock(&lock);
    }
    /* One after the other, in order. */
    pthread_mutex_lock(&lock);
    while (turn != (int)number)
        pthread_cond_wait(&changed, &lock);
    turn++;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
    return (void *)own;
}

int main(void)
{
    pthread_t threads[THREADS];
    struct timespec soon;
    int wrong = 0;

    CHECK(pthread_key_create(&key, destroy) == 0);
    for (uintptr_t i = 0; i < THREADS; i++)
        CHECK(pthread_create(&threads[i], NULL, count, (void *)i) == 0);
    for (uintptr_t i = 0; i < THREADS; i++) {
        void *result = NULL;

        wrong += pthread_join(threads[i], &result) != 0 || (uintptr_t)result != 5 + i;
    }
    CHECK(wrong == 0);
    CHECK(own == 5);
    CHECK(counter == (long)THREADS * ROUNDS);
    CHECK(turn == THREADS);
    CHECK(initialized == 1);
    CHECK(destroyed == THREADS);

    clock_gettime(CLOCK_REALTIME, &soon);
    soon.tv_nsec += 20000000;
    if (soon.tv_nsec >= 1000000000) {
        soon.tv_sec++;
        soon.tv_nsec -= 1000000000;
    }
    pthread_mutex_lock(&lock);
    CHECK(pthread_cond_timedwait(&changed, &lock, &soon) == ETIMEDOUT);
    pthread_mutex_unlock(&lock);
    return finish("threads");
}
