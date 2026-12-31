/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "device.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/disk.h>
#include <sys/mount.h>
#include <sys/param.h>
#endif

#define DISK "/dev/disk"
#define RAW_DISK "/dev/rdisk"

static int read_device(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    const struct device *d = dev;
    const size_t length = (size_t)count * d->host.block_size;
    size_t done = 0;

    if (paddr > (uint64_t)INT64_MAX / d->host.block_size)
        return -1;
    while (done < length) {
        const ssize_t n = pread(d->fd, (char *)buf + done, length - done,
                                (off_t)(paddr * d->host.block_size + done));

        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        done += (size_t)n;
    }
    return 0;
}

static int write_device(void *dev, uint64_t paddr, uint32_t count, const void *buf)
{
    const struct device *d = dev;
    const size_t length = (size_t)count * d->host.block_size;
    size_t done = 0;

    if (paddr > (uint64_t)INT64_MAX / d->host.block_size)
        return -1;
    while (done < length) {
        const ssize_t n = pwrite(d->fd, (const char *)buf + done, length - done,
                                 (off_t)(paddr * d->host.block_size + done));

        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            if (n == 0)
                errno = ENOSPC;
            return -1;
        }
        done += (size_t)n;
    }
    return 0;
}

/* What was written is on the disk, not in its cache. */
static int flush_device(void *dev)
{
    const struct device *d = dev;

#ifdef DKIOCSYNCHRONIZE
    if (!d->is_file) {
        dk_synchronize_t all;

        memset(&all, 0, sizeof(all));
        return fsync(d->fd) != 0 ? -1 : ioctl(d->fd, DKIOCSYNCHRONIZE, &all);
    }
#endif
#ifdef F_FULLFSYNC
    if (fcntl(d->fd, F_FULLFSYNC, 0) == 0)
        return 0;
#endif
    return fsync(d->fd);
}

static void *allocate(size_t n)
{
    return malloc(n);
}

static void release(void *p, size_t n)
{
    (void)n;
    free(p);
}

void device_name(char out[PATH_MAX], const char *given)
{
    if (strncmp(given, "disk", 4) == 0 && strchr(given, '/') == NULL && access(given, F_OK) != 0)
        snprintf(out, PATH_MAX, "/dev/%s", given);
    else if (strncmp(given, RAW_DISK, sizeof(RAW_DISK) - 1) == 0)
        snprintf(out, PATH_MAX, "/dev/%s", given + sizeof("/dev/r") - 1);
    else
        snprintf(out, PATH_MAX, "%s", given);
}

static int device_size(struct device *d)
{
#ifdef DKIOCGETBLOCKCOUNT
    uint32_t size;
    uint64_t count;
#endif
    struct stat st;
    off_t end;

    if (fstat(d->fd, &st) != 0)
        return -1;
    if (S_ISDIR(st.st_mode)) {
        errno = EISDIR;
        return -1;
    }
    d->is_file = S_ISREG(st.st_mode);
    if (d->is_file) {
        d->bytes = (uint64_t)st.st_size;
        return 0;
    }
#ifdef DKIOCGETBLOCKCOUNT
    if (ioctl(d->fd, DKIOCGETBLOCKSIZE, &size) == 0 &&
        ioctl(d->fd, DKIOCGETBLOCKCOUNT, &count) == 0 && size != 0 && count <= UINT64_MAX / size) {
        d->bytes = size * count;
        return 0;
    }
#endif
    end = lseek(d->fd, 0, SEEK_END);
    if (end < 0)
        return -1;
    if (end == 0) {
        errno = ENOTBLK;
        return -1;
    }
    d->bytes = (uint64_t)end;
    return 0;
}

int device_open(struct device *d, const char *name, int writable)
{
    char raw[PATH_MAX];
    const int disk = strncmp(name, DISK, sizeof(DISK) - 1) == 0;
    int error;

    memset(d, 0, sizeof(*d));
    snprintf(d->name, sizeof(d->name), "%s", name);
    if (disk)
        snprintf(raw, sizeof(raw), "/dev/r%s", name + sizeof("/dev/") - 1);
    else
        snprintf(raw, sizeof(raw), "%s", name);
    snprintf(d->volumes, sizeof(d->volumes), "%.*ss", PATH_MAX - 2, raw);
    /* The character device: what is read is what the disk has, not what is in the buffer cache. */
    d->fd = open(raw, (writable ? O_RDWR : O_RDONLY) | O_CLOEXEC);
    if (d->fd < 0 && disk && errno == ENOENT)
        d->fd = open(name, (writable ? O_RDWR : O_RDONLY) | O_CLOEXEC);
    if (d->fd < 0)
        return -1;
    if (device_size(d) != 0) {
        error = errno;
        close(d->fd);
        errno = error;
        return -1;
    }
    d->host.dev = d;
    d->host.block_size = 4096;
    d->host.read_blocks = read_device;
    if (writable)
        d->host.write_blocks = write_device;
    d->host.barrier = flush_device;
    d->host.alloc = allocate;
    d->host.free = release;
    return 0;
}

void device_close(struct device *d)
{
    close(d->fd);
}

enum device_use device_mounted(const char *name)
{
    enum device_use use = DEVICE_FREE;
#ifdef __APPLE__
    const size_t length = strlen(name);
    struct statfs *list;
    const int count = getmntinfo(&list, MNT_NOWAIT);

    for (int i = 0; i < count; i++) {
        const char *from = list[i].f_mntfromname;

        /* The disk itself, or "s" and the number of a volume behind it. */
        if (strncmp(from, name, length) != 0 || (from[length] != '\0' && from[length] != 's'))
            continue;
        if ((list[i].f_flags & MNT_RDONLY) == 0)
            return DEVICE_WRITABLE;
        use = DEVICE_READ_ONLY;
    }
#else
    (void)name;
#endif
    return use;
}
