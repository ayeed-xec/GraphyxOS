/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What state_file.c needs from the system, so that the host suite can put a disk
 * behind it that loses its power. Each function returns 0 or an errno value.
 */

#ifndef LAUNCHD_STATE_FILE_OPS_H
#define LAUNCHD_STATE_FILE_OPS_H

#include "state_file.h"

#include <stdbool.h>
#include <stddef.h>
#include <sys/stat.h>
#include <sys/types.h>

struct state_files {
    void *ctx;
    uid_t owner; /* of the directory and of the files: root */

    int (*open)(void *ctx, int directory, const char *name, int flags, mode_t mode, int *fd);
    void (*close)(void *ctx, int fd);
    int (*stat)(void *ctx, int fd, struct stat *st);
    int (*chmod)(void *ctx, int fd, mode_t mode);
    /* May take or give fewer bytes than asked for; read gives 0 at the end. */
    int (*read)(void *ctx, int fd, void *bytes, size_t length, size_t *done);
    int (*write)(void *ctx, int fd, const void *bytes, size_t length, size_t *done);
    /* Until the medium has it: F_FULLFSYNC. ENOTSUP where there is no such thing. */
    int (*sync_medium)(void *ctx, int fd);
    int (*sync)(void *ctx, int fd);
    /* A second name for the entry itself, also when it is a symbolic link. */
    int (*link)(void *ctx, int directory, const char *from, const char *to);
    int (*rename)(void *ctx, int directory, const char *from, const char *to);
    int (*unlink)(void *ctx, int directory, const char *name);
    /* Every name in the directory, until callback returns false. */
    int (*list)(void *ctx, int directory, bool (*callback)(void *arg, const char *name), void *arg);
    int (*random)(void *ctx, void *bytes, size_t length);
    void *(*allocate)(void *ctx, size_t size); /* what free(3) takes */
};

/* Returns 0 when the file or directory behind fd is on the medium. */
int state_file_sync(const struct state_files *files, int fd);

#endif
