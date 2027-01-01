/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The variables that a domain gives its jobs (launchctl setenv). Kernel-free.
 * Order is that of the first setting; a failed allocation changes nothing.
 */

#ifndef LAUNCHD_ENVIRONMENT_H
#define LAUNCHD_ENVIRONMENT_H

#include "jobwire.h"

#include <stdbool.h>
#include <stddef.h>

struct alloc;
struct definition;

#define ENVIRONMENT_VARIABLES_MAX 512
#define ENVIRONMENT_TOTAL_MAX JOBWIRE_VARIABLES_BYTES /* names, values, '=' and NUL */

struct environment {
    char **entries; /* "NAME=value", then NULL; NULL while empty */
    size_t count;
    size_t bytes;
};

/* 0, EINVAL (empty name, '=' in it), E2BIG (also for more than one string of a request) or
 * ENOMEM. */
int environment_set(struct environment *env, const struct alloc *mem, const char *name,
                    const char *value);
/* 0 or ENOENT. */
int environment_unset(struct environment *env, const struct alloc *mem, const char *name);
const char *environment_get(const struct environment *env, const char *name);
void environment_free(struct environment *env, const struct alloc *mem);
/*
 * The environment of a job, allocated in one block: base, then the variables of
 * outer to inner domains, then the job's own; later ones win. NULL-terminated.
 */
int environment_merge(const struct alloc *mem, const char *const *base,
                      const struct environment *const *domains, size_t ndomains,
                      const char *const *own, char ***merged);
/* Whether a job can start with every environment that its domain can have. */
bool environment_leaves_room(const struct definition *def);

#endif
