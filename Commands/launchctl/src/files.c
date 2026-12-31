/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Reading property lists. launchd opens no file for a request (ADR-411), so what keeps
 * one user from handing a job to another, and any user to root, is checked here.
 *
 * launchctl(1) says that a configuration file belongs to root or to the user who loads it
 * and that neither group nor others may write it. That is asked of the file that was
 * opened, never of its name. The page says nothing of symbolic links. Users have them in
 * ~/Library/LaunchAgents and gain nothing with them, so they are followed; root does not
 * follow one in the last component, as who may write a directory could then choose which
 * of root's lists root loads.
 */

#include "launchctl.h"
#include "texts.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct names {
    char **names;
    size_t count;
    size_t capacity;
};

const char *file_refusal(const struct stat *st, uid_t owner)
{
    if (st->st_uid != 0 && st->st_uid != owner) {
        return TEXT_FILE_OWNER;
    }
    if ((st->st_mode & (S_IWGRP | S_IWOTH)) != 0) {
        return TEXT_FILE_MODE;
    }
    return NULL;
}

static int refuse(struct context *c, const char *path, const char *why)
{
    output(c->err, TEXT_FILE, path, why);
    return STATUS_FAILED;
}

static uid_t reader_of(const struct context *c, const struct source *source)
{
    return source->as_user ? source->user : c->euid;
}

/* Who may own the files but root. */
static uid_t owner_of(const struct context *c, const struct source *source)
{
    if (source->root_only) {
        return 0;
    }
    return source->for_user ? source->user : reader_of(c, source);
}

static bool switches_user(const struct context *c, const struct source *source)
{
    return source->as_user && source->user != c->euid;
}

/* openat with the rights of the source's user. Returns -1 after telling the user. */
static int open_source(struct context *c, const struct source *source, int directory,
                       const char *name, const char *path, bool *absent)
{
    uid_t reader = reader_of(c, source);
    /* A FIFO or a device must not hold us up before fstat says what it is. */
    int flags = O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOCTTY | (reader == 0 ? O_NOFOLLOW : 0);
    int fd;
    int error = 0;

    *absent = false;
    if (switches_user(c, source)) {
        error = c->platform->enter_user(c->platform->ctx, source->user);
        if (error != 0) {
            output(c->err, TEXT_NO_USER_SWITCH, (long long)source->user, strerror(error));
            return -1;
        }
    }
    fd = openat(directory, name, flags);
    error = errno;
    if (switches_user(c, source)) {
        c->platform->leave_user(c->platform->ctx);
    }
    if (fd < 0) {
        *absent = error == ENOENT;
        if (!*absent || !source->optional) {
            refuse(c, path, reader == 0 && error == ELOOP ? TEXT_FILE_LINK : strerror(error));
        }
    }
    return fd;
}

/* The size of a file may change while it is read, so the limit is on what was read. */
static int read_all(int fd, unsigned char *bytes, size_t capacity, size_t *length)
{
    size_t have = 0;

    while (have < capacity) {
        ssize_t n = read(fd, bytes + have, capacity - have);

        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0) {
            return errno;
        }
        if (n == 0) {
            break;
        }
        have += (size_t)n;
    }
    *length = have;
    return 0;
}

static int visit_file(struct context *c, uid_t owner, int fd, const struct stat *st,
                      struct job *job, job_visitor visit, void *arg)
{
    const char *why = file_refusal(st, owner);
    unsigned char *bytes;
    int error;
    int status;

    if (!S_ISREG(st->st_mode)) {
        why = TEXT_FILE_KIND;
    }
    if (why != NULL) {
        return refuse(c, job->path, why);
    }
    bytes = malloc(PLIST_FILE_MAX + 1);
    if (bytes == NULL) {
        output(c->err, TEXT_NO_MEMORY);
        return STATUS_FAILED;
    }
    error = read_all(fd, bytes, PLIST_FILE_MAX + 1, &job->length);
    if (error != 0) {
        status = refuse(c, job->path, strerror(error));
    }
    else if (job->length > PLIST_FILE_MAX) {
        status = refuse(c, job->path, TEXT_FILE_LARGE);
    }
    else {
        job->bytes = bytes;
        status = visit(c, job, arg);
    }
    free(bytes);
    return status;
}

static bool ends_with(const char *text, const char *end)
{
    size_t length = strlen(text);
    size_t tail = strlen(end);

    return length > tail && strcmp(text + length - tail, end) == 0;
}

/* Returns 0, ENOMEM, or E2BIG for too many. */
static int names_add(struct names *names, const char *name)
{
    if (names->count == PLIST_FILES_MAX) {
        return E2BIG;
    }
    if (names->count == names->capacity) {
        size_t capacity = names->capacity == 0 ? 64 : names->capacity * 2;
        char **larger = realloc(names->names, capacity * sizeof(*larger));

        if (larger == NULL) {
            return ENOMEM;
        }
        names->names = larger;
        names->capacity = capacity;
    }
    names->names[names->count] = strdup(name);
    if (names->names[names->count] == NULL) {
        return ENOMEM;
    }
    names->count++;
    return 0;
}

static void names_free(struct names *names)
{
    for (size_t i = 0; i < names->count; i++) {
        free(names->names[i]);
    }
    free(names->names);
}

static int by_name(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static int names_read(DIR *directory, struct names *names)
{
    for (;;) {
        const struct dirent *entry;
        int error;

        errno = 0;
        entry = readdir(directory);
        if (entry == NULL) {
            return errno;
        }
        if (entry->d_name[0] == '.' || !ends_with(entry->d_name, ".plist")) {
            continue;
        }
        error = names_add(names, entry->d_name);
        if (error != 0) {
            return error;
        }
    }
}

/* Takes fd. */
static int visit_directory(struct context *c, const struct source *source, int fd,
                           job_visitor visit, void *arg, size_t *found)
{
    uid_t owner = owner_of(c, source);
    struct names names = {0};
    char path[PATH_MAX];
    DIR *directory = fdopendir(fd);
    int first = 0;
    int error;

    if (directory == NULL) {
        first = refuse(c, source->path, strerror(errno));
        close(fd);
        return first;
    }
    error = names_read(directory, &names);
    if (error != 0) {
        first = refuse(c, source->path, error == E2BIG ? TEXT_FILE_MANY : strerror(error));
    }
    /* A part of a directory that is too large would be a surprise, so none of it. */
    if (error == 0 && names.count > 0) {
        qsort(names.names, names.count, sizeof(*names.names), by_name);
    }
    for (size_t i = 0; error == 0 && i < names.count; i++) {
        struct job job = {.path = path, .from_directory = true};
        struct stat st;
        bool absent;
        int status;
        int file;
        int length = snprintf(path, sizeof(path), "%s/%s", source->path, names.names[i]);

        ++*found;
        if (length < 0 || (size_t)length >= sizeof(path)) {
            status = refuse(c, names.names[i], TEXT_FILE_NAME);
        }
        else {
            file = open_source(c, source, dirfd(directory), names.names[i], path, &absent);
            if (file < 0) {
                /* One that went away since the directory was read is no error there. */
                status = absent && source->optional ? 0 : STATUS_FAILED;
            }
            else {
                status = fstat(file, &st) != 0 ? refuse(c, path, strerror(errno))
                                               : visit_file(c, owner, file, &st, &job, visit, arg);
                close(file);
            }
        }
        first = first != 0 ? first : status;
    }
    names_free(&names);
    closedir(directory);
    return first;
}

int files_visit(struct context *c, const struct source *source, job_visitor visit, void *arg,
                size_t *found)
{
    uid_t reader = reader_of(c, source);
    uid_t owner = owner_of(c, source);
    struct job job = {.path = source->path};
    const char *why;
    struct stat st;
    bool absent;
    int status;
    int fd = open_source(c, source, AT_FDCWD, source->path, source->path, &absent);

    if (fd < 0) {
        return absent && source->optional ? 0 : STATUS_FAILED;
    }
    if (fstat(fd, &st) != 0) {
        status = refuse(c, source->path, strerror(errno));
    }
    else if (!S_ISDIR(st.st_mode)) {
        ++*found;
        status = visit_file(c, owner, fd, &st, &job, visit, arg);
    }
    else if (ends_with(source->path, ".xpc") || ends_with(source->path, ".xpc/")) {
        status = refuse(c, source->path, TEXT_FILE_BUNDLE);
    }
    else {
        /* Who may write the directory could choose which of root's lists are loaded. */
        why = reader == 0 ? file_refusal(&st, reader) : NULL;
        if (why == NULL) {
            return visit_directory(c, source, fd, visit, arg, found);
        }
        status = refuse(c, source->path, why);
    }
    close(fd);
    return status;
}
