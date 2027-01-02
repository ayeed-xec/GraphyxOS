// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "book.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define NAME "order"

static bool ours(int fd, size_t size)
{
    struct stat about;
    return fstat(fd, &about) == 0 && S_ISREG(about.st_mode) && about.st_uid == geteuid() &&
           (about.st_mode & 077) == 0 && about.st_nlink == 1 && about.st_size == (off_t)size;
}

// Every byte is written, so that a store into the mapping never finds the volume full. A server
// that dies here leaves a file that is too short, which the next one replaces.
static bool fill(int fd, size_t size)
{
    static const char zeros[4096];
    while (size > 0) {
        const ssize_t put = write(fd, zeros, size < sizeof zeros ? size : sizeof zeros);
        if (put < 0 && errno == EINTR)
            continue;
        if (put <= 0)
            return false;
        size -= (size_t)put;
    }
    return true;
}

static int make(int directory, size_t size)
{
    if (unlinkat(directory, NAME, 0) != 0 && errno != ENOENT)
        return -1;
    const int fd =
        openat(directory, NAME, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return -1;
    if (fchmod(fd, 0600) == 0 && fill(fd, size))
        return fd;
    close(fd);
    unlinkat(directory, NAME, 0);
    return -1;
}

void *book_map(const char *directory, size_t size)
{
    void *memory = MAP_FAILED;
    const int in = open(directory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (in < 0)
        return NULL;
    int fd = openat(in, NAME, O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0 && !ours(fd, size)) {
        close(fd);
        fd = -1;
    }
    if (fd < 0)
        fd = make(in, size);
    if (fd >= 0) {
        memory = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
    }
    close(in);
    return memory == MAP_FAILED ? NULL : memory;
}
