/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LAUNCHD_ALLOC_H
#define LAUNCHD_ALLOC_H

#include <stddef.h>

/* Allocation hooks; every allocation of the core goes through these. */
struct alloc {
    void *ctx;
    void *(*alloc)(void *ctx, size_t size);
    void *(*realloc)(void *ctx, void *ptr, size_t size);
    void (*free)(void *ctx, void *ptr);
};

#endif
