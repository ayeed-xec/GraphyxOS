/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/* The BSD functions src/sysdir.c calls, for a host C library without them. */
#pragma once
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

static inline int host_issetugid(void)
{
    return 0;
}

static inline size_t host_strlcpy(char *to, const char *from, size_t size)
{
    return (size_t)snprintf(to, size, "%s", from);
}

static inline size_t host_strlcat(char *to, const char *from, size_t size)
{
    size_t used = strnlen(to, size);
    return used + host_strlcpy(to + used, from, size - used);
}

#define issetugid host_issetugid
#define strlcpy host_strlcpy
#define strlcat host_strlcat
