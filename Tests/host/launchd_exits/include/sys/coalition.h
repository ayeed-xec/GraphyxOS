/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Kernel/xnu/osfmk/mach/coalition.h and bsd/sys/coalition.h. */

#ifndef MODEL_COALITION_H
#define MODEL_COALITION_H

#include <stdint.h>

#define COALITION_TYPE_RESOURCE 0
#define COALITION_TASKROLE_NONE (-1)
#define COALITION_CREATE_FLAGS_SET_TYPE(flags, type) ((flags) |= (uint32_t)(type) << 4)

int coalition_create(uint64_t *id, uint32_t flags);
int coalition_terminate(uint64_t id, uint32_t flags);
int coalition_reap(uint64_t id, uint32_t flags);

#endif
