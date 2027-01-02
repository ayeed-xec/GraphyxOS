/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * StartCalendarInterval and the rules of the local time (Docs/spec/launchd.md,
 * "Calendar"). It knows no clock, reads no file and calls no routine of the C library
 * that depends on a time zone.
 */

#ifndef LAUNCHD_CALENDAR_H
#define LAUNCHD_CALENDAR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "launchd.h"

#define CALENDAR_ENTRIES_MAX 512u
#define CALENDAR_ZONE_BYTES_MAX 65536u

/* -1 matches everything. */
struct calendar_entry {
    int8_t minute;
    int8_t hour;
    int8_t day;
    int8_t weekday; /* 0 is Sunday; 7 becomes 0 */
    int8_t month;   /* 1 is January */
};

struct zone;

/*
 * The value of the key, a dictionary or an array of them. An entry that is wrong is
 * logged and left out, and so is one that is never due. 0, or ENOMEM; *entries is for the
 * caller to free, NULL with a count of 0.
 */
int calendar_parse(const struct alloc *mem, struct log *log, const char *label,
                   const struct plist *value, struct calendar_entry **entries, size_t *count);

/*
 * The rules in the bytes of a TZif file. NULL with *why, a static text, when they are not
 * whole; plist_no_memory when memory ran out. Every use of a NULL zone means UTC.
 */
struct zone *zone_parse(const struct alloc *mem, const unsigned char *bytes, size_t length,
                        const char **why);
void zone_free(const struct alloc *mem, struct zone *zone);
/* Seconds to add to UTC at this moment, in seconds since 1970. */
int32_t zone_offset(const struct zone *zone, int64_t utc);

/*
 * The first moment after `after` at which one of the entries is due, in seconds since 1970.
 * False when there is none within nine years, or when `after` is more than half of what an
 * int64_t holds, which no clock shows. The work does not depend on how far away it is.
 */
bool calendar_next(const struct calendar_entry *entries, size_t count, const struct zone *zone,
                   int64_t after, int64_t *next);

#endif
