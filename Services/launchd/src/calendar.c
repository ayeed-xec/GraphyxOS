/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "calendar.h"

#include <errno.h>

int calendar_parse(const struct alloc *mem, struct log *log, const char *label,
                   const struct plist *value, struct calendar_entry **entries, size_t *count)
{
    (void)mem;
    (void)log;
    (void)label;
    (void)value;
    (void)entries;
    (void)count;
    return ENOTSUP;
}

struct zone *zone_parse(const struct alloc *mem, const unsigned char *bytes, size_t length,
                        const char **why)
{
    (void)mem;
    (void)bytes;
    (void)length;
    (void)why;
    return NULL;
}

void zone_free(const struct alloc *mem, struct zone *zone)
{
    (void)mem;
    (void)zone;
}

int32_t zone_offset(const struct zone *zone, int64_t utc)
{
    (void)zone;
    (void)utc;
    return 0;
}

bool calendar_next(const struct calendar_entry *entries, size_t count, const struct zone *zone,
                   int64_t after, int64_t *next)
{
    (void)entries;
    (void)count;
    (void)zone;
    (void)after;
    (void)next;
    return false;
}
