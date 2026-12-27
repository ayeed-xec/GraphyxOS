/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the extension's IOKit side needs of the file system. */

#ifndef TMPFS_MODULE_H
#define TMPFS_MODULE_H

#include <sys/param.h>

#include <sys/mount.h>

__BEGIN_DECLS

extern struct vfs_fsentry tmpfs_fsentry;

int tmpfs_locks_init(void);
void tmpfs_locks_free(void);

__END_DECLS

#endif
