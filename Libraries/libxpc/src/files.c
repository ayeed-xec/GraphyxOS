// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "files.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool xpc_error_is_shortage(int error)
{
    return error == ENOMEM || error == EMFILE || error == ENFILE || error == EAGAIN;
}

bool xpc_has_suffix(const char *string, const char *suffix)
{
    size_t length = strlen(string);
    size_t tail = strlen(suffix);

    return length > tail && strcmp(string + length - tail, suffix) == 0;
}

int xpc_file_canonical(const char *path, char out[PATH_MAX])
{
    return realpath(path, out) != NULL ? 0 : errno;
}

static int read_all(int fd, unsigned char *bytes, size_t *length)
{
    size_t done = 0;

    while (done < *length) {
        ssize_t got = read(fd, bytes + done, *length - done);

        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got < 0) {
            return errno;
        }
        if (got == 0) {
            break;
        }
        done += (size_t)got;
    }
    *length = done;
    return 0;
}

int xpc_file_read(const char *path, size_t limit, unsigned char **bytes, size_t *length)
{
    /* Without O_NONBLOCK a FIFO of that name would hold up the caller. */
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    struct stat status;
    int error = 0;

    *bytes = NULL;
    *length = 0;
    if (fd < 0) {
        return errno;
    }
    if (fstat(fd, &status) != 0) {
        error = errno;
    }
    else if (!S_ISREG(status.st_mode)) {
        error = EINVAL;
    }
    else if (status.st_size < 0 || (unsigned long long)status.st_size > limit) {
        error = EFBIG;
    }
    else {
        *length = (size_t)status.st_size;
        *bytes = malloc(*length != 0 ? *length : 1);
        error = *bytes != NULL ? read_all(fd, *bytes, length) : ENOMEM;
    }
    close(fd);
    if (error != 0) {
        free(*bytes);
        *bytes = NULL;
        *length = 0;
    }
    return error;
}

static int compare_names(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

int xpc_directory_names(const char *path, const char *suffix, size_t entries, size_t limit,
                        struct xpc_names *out)
{
    DIR *directory = opendir(path);
    const struct dirent *entry;
    size_t capacity = 0;
    int error = 0;

    *out = (struct xpc_names){0};
    if (directory == NULL) {
        return errno;
    }
    while (entries-- != 0 && out->count < limit && (entry = readdir(directory)) != NULL) {
        if (!xpc_has_suffix(entry->d_name, suffix)) {
            continue;
        }
        if (out->count == capacity) {
            size_t larger = capacity != 0 ? capacity * 2 : 8;
            char **names = realloc(out->names, larger * sizeof(*names));

            if (names == NULL) {
                error = ENOMEM;
                break;
            }
            out->names = names;
            capacity = larger;
        }
        out->names[out->count] = strdup(entry->d_name);
        if (out->names[out->count] == NULL) {
            error = ENOMEM;
            break;
        }
        out->count++;
    }
    closedir(directory);
    if (error != 0) {
        xpc_names_free(out);
    }
    else if (out->count > 1) {
        qsort(out->names, out->count, sizeof(*out->names), compare_names);
    }
    return error;
}

void xpc_names_free(struct xpc_names *names)
{
    for (size_t i = 0; i < names->count; i++) {
        free(names->names[i]);
    }
    free(names->names);
    *names = (struct xpc_names){0};
}
