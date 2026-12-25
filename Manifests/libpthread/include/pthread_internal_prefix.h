/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room declarations libpthread's sources rely on that the pinned header
 * trees do not provide: libpthread/src/pthread_mutex.c tests the bool
 * _os_xbs_chrooted (no pinned header declares it), and
 * pthread.c calls the three os/thread_self_restrict.h APIs whose header is an
 * empty stub in xnu/libsyscall. The signatures below restate the calls as
 * pthread.c makes them.
 */
#ifndef PTHREAD_INTERNAL_PREFIX_H
#define PTHREAD_INTERNAL_PREFIX_H

/* True when the process is chrooted, the flag pthread_mutex.c tests. */
extern _Bool _os_xbs_chrooted;

int os_thread_self_restrict_rwx_is_supported(void);
void os_thread_self_restrict_rwx_to_rx(void);
void os_thread_self_restrict_rwx_to_rw(void);

#endif
