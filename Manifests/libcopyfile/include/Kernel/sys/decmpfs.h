/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room userspace subset of the decmpfs on-disk header (ADR-144).
 * The pinned xnu header (Kernel/xnu/bsd/sys/decmpfs.h) pulls in kernel-only
 * vnode and kdebug headers; copyfile.c only reads the magic, the attribute
 * name and the disk header, whose fields are fixed by the on-disk format.
 */
#ifndef _DECMPFS_USER_H_
#define _DECMPFS_USER_H_

#include <stdint.h>

#define DECMPFS_MAGIC 0x636d7066 /* "cmpf" */
#define DECMPFS_XATTR_NAME "com.apple.decmpfs"

typedef struct __attribute__((packed)) {
    uint64_t value;
} decmpfs_raw_item_size;

typedef struct __attribute__((packed)) {
    uint32_t compression_magic;
    uint32_t compression_type;
    union {
        uint64_t uncompressed_size;
        decmpfs_raw_item_size _size;
    };
    unsigned char attr_bytes[0];
} decmpfs_disk_header;

#endif
