/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What mount(2) takes for a tmpfs volume, from mount_tmpfs(8). */

#ifndef TMPFS_MOUNT_H
#define TMPFS_MOUNT_H

#include <stdint.h>

#define TMPFS_MOUNT_VERSION 1u

/* Names that differ in case alone are different names. */
#define TMPFS_MOUNT_CASE_SENSITIVE 0x1u

struct tmpfs_mount_args {
    uint32_t version;
    uint32_t flags;
    uint64_t max_bytes; /* 0: half of the memory of the machine */
    uint64_t max_nodes; /* 0: one for every 4096 bytes of the volume */
};

#endif
