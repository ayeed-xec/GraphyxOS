/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* <os/lock.h> on the host: a lock that, like Apple's, must not be unlocked by
 * a thread that does not hold it. */

#ifndef OS_LOCK_H
#define OS_LOCK_H

#include <pthread.h>
#include <stdlib.h>

typedef pthread_mutex_t os_unfair_lock;

#define OS_UNFAIR_LOCK_INIT (pthread_mutex_t) PTHREAD_ERRORCHECK_MUTEX_INITIALIZER_NP

static inline void os_unfair_lock_lock(os_unfair_lock *lock)
{
    if (pthread_mutex_lock(lock) != 0) {
        abort();
    }
}

static inline void os_unfair_lock_unlock(os_unfair_lock *lock)
{
    if (pthread_mutex_unlock(lock) != 0) {
        abort();
    }
}

#endif
