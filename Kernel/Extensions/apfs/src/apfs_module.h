/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the extension's IOKit side needs of the file system. */

#ifndef APFS_MODULE_H
#define APFS_MODULE_H

#include <sys/param.h>

#include <sys/mount.h>

__BEGIN_DECLS

extern struct vfs_fsentry apfs_fsentry;

int apfs_locks_init(void);
void apfs_locks_free(void);

__END_DECLS

#endif
