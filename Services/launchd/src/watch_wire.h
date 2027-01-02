/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The messages between launchd (watch.c) and /usr/libexec/launchd_watch (watch_paths.c),
 * see Docs/spec/launchd.md, "The watcher". Numbers have 4 bytes, most significant first:
 *
 *   length, type, id, then what the type has; length counts all that follows it
 *
 *   to the program     WATCH_WIRE_WATCH      kind, then the path without a NUL
 *                      WATCH_WIRE_FORGET
 *                      WATCH_WIRE_LOOK       of WATCH_EXISTS and WATCH_NOT_EMPTY: look now
 *   from the program   WATCH_WIRE_STATE      stamp
 *                      WATCH_WIRE_CONTENT    stamp, then the bytes of the file
 *                      WATCH_WIRE_FORGOTTEN  the answer to forget: no more comes for the id
 *                      WATCH_WIRE_NOTE       an enum watch_note, for the log
 *                      WATCH_WIRE_LOOKED     stamp: the answer to look, from a look that
 *                                            began after the request came
 *
 * A stamp of zeros says that nothing is there. WATCH_EXISTS and WATCH_NOT_EMPTY have only
 * that one and another one, whose first byte is 1. WATCH_CONTENT is answered with CONTENT
 * when there is a regular file that can be read and is not too large, else with STATE.
 */

#ifndef LAUNCHD_WATCH_WIRE_H
#define LAUNCHD_WATCH_WIRE_H

#include <stdint.h>

#include "watch.h"

#define WATCH_WIRE_CONTENT_MAX 65536u
#define WATCH_WIRE_HEADER 12u
#define WATCH_WIRE_STATE_BYTES (WATCH_WIRE_HEADER + WATCH_STAMP_BYTES)
#define WATCH_WIRE_REQUEST_MAX (WATCH_WIRE_HEADER + 4u + WATCH_PATH_MAX - 1u)

enum watch_wire_type {
    WATCH_WIRE_WATCH = 1,
    WATCH_WIRE_FORGET = 2,
    WATCH_WIRE_STATE = 3,
    WATCH_WIRE_CONTENT = 4,
    WATCH_WIRE_FORGOTTEN = 5,
    WATCH_WIRE_NOTE = 6,
    WATCH_WIRE_LOOK = 7,
    WATCH_WIRE_LOOKED = 8,
};

enum watch_note {
    WATCH_NOTE_DESCRIPTORS = 1, /* too few: some paths are looked at every few seconds */
    WATCH_NOTE_TOO_LARGE = 2,   /* the file has more than WATCH_WIRE_CONTENT_MAX bytes */
};

static inline uint32_t watch_wire_get(const unsigned char *from)
{
    return (uint32_t)from[0] << 24 | (uint32_t)from[1] << 16 | (uint32_t)from[2] << 8 | from[3];
}

static inline void watch_wire_put(unsigned char *to, uint32_t value)
{
    to[0] = (unsigned char)(value >> 24);
    to[1] = (unsigned char)(value >> 16);
    to[2] = (unsigned char)(value >> 8);
    to[3] = (unsigned char)value;
}

/* size is that of the whole message. */
static inline void watch_wire_header(unsigned char *to, uint32_t size, enum watch_wire_type type,
                                     uint32_t id)
{
    watch_wire_put(to, size - 4);
    watch_wire_put(to + 4, type);
    watch_wire_put(to + 8, id);
}

#endif
