/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef DEVICE_H
#define DEVICE_H

#include <apfs/host.h>
#include <limits.h>

/* A disk, or a file with the image of one, as the library's host. */
struct device {
    struct apfs_host host;
    int fd;
    int is_file;
    uint64_t bytes;
    char name[PATH_MAX];    /* "/dev/disk0s2" */
    char volumes[PATH_MAX]; /* "/dev/rdisk0s2s": what the names of its volumes begin with */
};

/* The path of a disk that is given as "disk0s2", "/dev/disk0s2" or "/dev/rdisk0s2"; any other name
   is a path already. */
void device_name(char out[PATH_MAX], const char *given);

/* Returns 0, or -1 with errno. */
int device_open(struct device *d, const char *name, int writable);
void device_close(struct device *d);

enum device_use { DEVICE_FREE, DEVICE_READ_ONLY, DEVICE_WRITABLE };
/* How the disk, or a volume in it, is mounted. */
enum device_use device_mounted(const char *name);

#endif
