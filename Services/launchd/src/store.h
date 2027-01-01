/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * When the files with enabled and disabled labels are read and written
 * (Docs/spec/launchd.md, "Enabled and disabled", ADR-414). One program does it,
 * for one file at a time, so launchd never waits for a disk. Private to
 * runtime.c, manage.c and their tests.
 */

#ifndef LAUNCHD_STORE_H
#define LAUNCHD_STORE_H

#include "launchd.h"
#include "overrides.h"

/* How long one run of the program may take. */
#define STORE_TIMEOUT_MS 20000u

/* The labels of the system, or those that the domains of one user share. */
struct saved_set {
    struct map_node by_uid; /* not the system's */
    struct saved_set *next; /* in the queue */
    struct overrides *overrides;
    uid_t uid;
    unsigned domains; /* that use it */
    bool loaded;      /* it was tried to read the file: domains take services */
    bool queued;
};

/* Makes the system's set, without its file. ENOMEM. */
int store_init(struct runtime *rt);
/* Waiters that are left hear ECANCELED. */
void store_free(struct runtime *rt);
/* Reads the system's file, which may block: before the first job runs. */
void store_load_system(struct runtime *rt);

/* The set of a user, for one domain more. One that is new will be read. NULL: no memory. */
struct saved_set *store_acquire(struct runtime *rt, uid_t uid);
/* What is still to be written is written. */
void store_release(struct runtime *rt, struct saved_set *set);
/* The set has a change that is not on the disk. */
void store_changed(struct runtime *rt, struct saved_set *set);
/* Takes the result of a program that ended, and starts the next. */
void store_turn(struct runtime *rt);
/* The program takes too long. */
void store_timeout(struct runtime *rt);
bool store_busy(const struct runtime *rt);

#endif
