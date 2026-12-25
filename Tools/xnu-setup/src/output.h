// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * write_output: how setsegname and kextsymboltool put their result on disk.
 *
 * A regular file (or a name that does not exist yet) is written as a
 * temporary file beside it and renamed over it, so a reader, a parallel make
 * or an interrupted run never leaves or sees half an object. Anything else
 * that already exists under the name (/dev/null, a pipe) is written in place,
 * since renaming over it would replace the device node with a file.
 *
 * The new file gets mode 0755 less the umask, what open(2) with 0755 gives.
 * Returns 0, or the errno of the step that failed; the temporary file is gone
 * either way.
 */

#ifndef XNU_SETUP_OUTPUT_H
#define XNU_SETUP_OUTPUT_H

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static int write_all(int fd, const uint8_t *data, size_t size)
{
    size_t done = 0;
    while (done < size) {
        ssize_t n = write(fd, data + done, size - done);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return errno;
        }
        done += (size_t)n;
    }
    return 0;
}

static int write_output(const char *path, const uint8_t *data, size_t size)
{
    struct stat st;
    if (lstat(path, &st) == 0 && !S_ISREG(st.st_mode)) {
        int fd = open(path, O_WRONLY | O_TRUNC);
        if (fd < 0) {
            return errno;
        }
        int error = write_all(fd, data, size);
        if (close(fd) < 0 && error == 0) {
            error = errno;
        }
        return error;
    }

    char temporary[PATH_MAX];
    int n = snprintf(temporary, sizeof(temporary), "%s.XXXXXX", path);
    if (n < 0 || (size_t)n >= sizeof(temporary)) {
        return ENAMETOOLONG;
    }
    int fd = mkstemp(temporary);
    if (fd < 0) {
        return errno;
    }
    mode_t mask = umask(0);
    umask(mask);
    int error = write_all(fd, data, size);
    if (error == 0 && fchmod(fd, 0755 & ~mask) < 0) {
        error = errno;
    }
    if (close(fd) < 0 && error == 0) {
        error = errno;
    }
    if (error == 0 && rename(temporary, path) < 0) {
        error = errno;
    }
    if (error != 0) {
        unlink(temporary);
    }
    return error;
}

#endif /* XNU_SETUP_OUTPUT_H */
