/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Which labels launchctl enabled or disabled, for the system and for each user
 * (Docs/spec/launchd.md, "Enabled and disabled", ADR-414). Kernel-free: the
 * files are read and written by launchd_state, which the platform starts.
 */

#ifndef LAUNCHD_OVERRIDES_H
#define LAUNCHD_OVERRIDES_H

#include "launchd.h"

#define OVERRIDES_MAX 4096
/* Not all labels of the full length fit; what is written can be read again. */
#define OVERRIDES_BYTES_MAX MAX_PLIST_BYTES

enum override {
    OVERRIDE_NONE,
    OVERRIDE_ENABLED,
    OVERRIDE_DISABLED,
};

/* Someone who wants to hear when a change is on the disk, or that it is not. */
struct override_waiter {
    struct override_waiter *next;
    void (*done)(struct override_waiter *waiter, int error); /* once; may free it */
};

struct overrides; /* the set of one owner */

/* system: owner is ignored. */
struct overrides *overrides_create(const struct alloc *mem, bool system, uid_t owner);
/* Waiters still there hear ECANCELED. */
void overrides_destroy(struct overrides *set);

/*
 * The bytes of the file, or error (ENOENT: there is none). A damaged one, which EPERM and
 * EFBIG also say that it is, is not the set: overrides_want_previous is true until the answer
 * about its previous copy is there, and until then the set is not read. One with entries that
 * are of no use is the set, and is to be set aside by the next write. All that keeps a label of
 * the file from counting is logged as an error. After any other error the file is still to
 * be read: until then there is no write, and the waiters hear the error. A label set before
 * this counts more than the file.
 */
void overrides_loaded(struct overrides *set, struct log *log, const unsigned char *bytes,
                      size_t length, int error);
/* The file is there and no set: its previous copy is to be asked for, once. */
bool overrides_want_previous(const struct overrides *set);
/*
 * The bytes of "<name>.previous", or error, for a set that wants them. A good copy is the
 * set, and the log says that the last change may be missing. Without one (ENOENT), or
 * with one that is damaged, the set is empty. Either way the next write sets the file
 * aside. After any other error nothing is known: the waiters hear it, there is no write,
 * and the file is to be read again, and then its copy.
 */
void overrides_previous_loaded(struct overrides *set, struct log *log, const unsigned char *bytes,
                               size_t length, int error);
bool overrides_were_read(const struct overrides *set);
/*
 * Why labels of the file do not count, a static text such as "it is too large", or NULL
 * when all of them do. *error is the errno value when it could not be read, else 0. A file
 * that was read in the end is no problem any more; a damaged one is until launchd ends, as
 * nothing brings its labels back, or its last change where the previous copy is used.
 */
const char *overrides_problem(const struct overrides *set, int *error);
/* Whether a change waits to be written. */
bool overrides_wait(const struct overrides *set);
enum override overrides_get(const struct overrides *set, const char *label);
/*
 * Changes the set, and queues waiter unless it is NULL. Returns 0, or ENOSPC,
 * ENOMEM, EINVAL for no label, ECANCELED from a waiter of overrides_destroy; then nothing is
 * changed and the waiter is not called. A value that the label has and that is on the disk already
 * calls the waiter at once with 0.
 */
int overrides_set(struct overrides *set, const char *label, bool enabled,
                  struct override_waiter *waiter);
/* In the byte order of the labels, until callback returns false, which changes nothing. */
void overrides_each(const struct overrides *set,
                    bool (*callback)(void *ctx, const char *label, bool enabled), void *ctx);

/*
 * The next write, when there is one to make and none runs: 1 with the file's whole
 * content, which the caller frees with mem, and *set_aside true when the old file is
 * damaged. 0: nothing to do. When memory runs out the waiters hear ENOMEM. overrides_written says
 * how it ended; changes made meanwhile need another write.
 */
int overrides_next_write(struct overrides *set, unsigned char **bytes, size_t *length,
                         bool *set_aside);
void overrides_written(struct overrides *set, int error);

/* "disabled.plist" or "disabled.501.plist". */
void overrides_file_name(const struct overrides *set, char name[64]);

#endif
