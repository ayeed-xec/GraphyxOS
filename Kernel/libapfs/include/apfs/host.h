/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_HOST_H
#define APFS_HOST_H

#include <stddef.h>
#include <stdint.h>

#define APFS_HOST_VERSION 1

struct apfs_crypto;
struct apfs_host {
    void *dev;
    uint32_t block_size; /* the unit of the block calls: 4096 until the container is open */
    int (*read_blocks)(void *dev, uint64_t paddr, uint32_t count, void *buf);
    int (*write_blocks)(void *dev, uint64_t paddr, uint32_t count, const void *buf);
    int (*barrier)(void *dev);
    void *(*alloc)(size_t n);
    void (*free)(void *p, size_t n);
    void (*lock)(void *l);
    void (*unlock)(void *l);
    void *lock_ctx;
    const struct apfs_crypto *crypto;
    void (*log)(int level, const char *fmt, void *arg);
    void *log_arg;
    /* These two may be NULL; a block cache has them (cache.h). */
    /* Gives a block that is an object by itself, with its checksum verified, without a copy. It is
       valid until the next call on this host. Returns an APFS_ERR_ code. */
    int (*borrow)(void *dev, uint64_t paddr, const uint8_t **block);
    /* What was written to these blocks is not needed any more, whether it is on the device or not:
       they were allocated since the last barrier, and freed. */
    void (*forget)(void *dev, uint64_t paddr, uint64_t count);
};

int apfs_host_check(const struct apfs_host *host, int read_only);

#endif
