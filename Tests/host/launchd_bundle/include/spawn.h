/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What xpcproxy uses of Darwin's posix_spawn; proxy_check.c runs the program. */

#ifndef MODEL_SPAWN_H
#define MODEL_SPAWN_H

#include <sys/types.h>

#define POSIX_SPAWN_SETEXEC 0x0040
#define POSIX_SPAWN_START_SUSPENDED 0x0080
#define POSIX_SPAWN_CLOEXEC_DEFAULT 0x4000

typedef struct {
    short flags;
} posix_spawnattr_t;

typedef struct {
    unsigned inherited; /* one bit for each descriptor */
} posix_spawn_file_actions_t;

int posix_spawnattr_init(posix_spawnattr_t *attr);
int posix_spawnattr_setflags(posix_spawnattr_t *attr, short flags);
int posix_spawn_file_actions_init(posix_spawn_file_actions_t *actions);
int posix_spawn_file_actions_addinherit_np(posix_spawn_file_actions_t *actions, int fd);
int posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions,
                const posix_spawnattr_t *attr, char *const argv[], char *const envp[]);

#endif
