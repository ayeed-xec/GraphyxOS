/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What launchd says on the console, kept while the console takes no more.
 *
 * Process 1 never waits for the console. A line goes out at once when the console has room.
 * When it has none, the line is kept here, whole, and goes out when the console says that
 * it has room again. When this store is full as well, the line is lost and counted, and the
 * count is said with one line as soon as there is room for it. Lines leave in the order in
 * which they came, and never in parts mixed with other lines of launchd.
 */

#ifndef LAUNCHD_CONSOLE_H
#define LAUNCHD_CONSOLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define CONSOLE_KEPT_MAX 65536u /* bytes kept: some hundred lines */

struct console_ops {
    /*
     * Writes without waiting. Returns the bytes taken, or -1 with errno: EAGAIN when the
     * console has no room now, anything else when it is gone.
     */
    ssize_t (*write)(void *ctx, const char *bytes, size_t length);
    /* Asks for one call of console_ready when there may be room again. */
    void (*want_room)(void *ctx);
    /* The console is gone: gets another one. Returns 0 when there is one. */
    int (*renew)(void *ctx);
};

struct console {
    const struct console_ops *ops;
    void *ctx;
    size_t first;       /* of the kept bytes */
    size_t kept;        /* how many */
    uint64_t lost;      /* lines lost and not said yet */
    uint64_t lost_ever; /* lines lost at all */
    bool waiting;       /* want_room was called and console_ready not yet */
    char bytes[CONSOLE_KEPT_MAX];
};

void console_init(struct console *c, const struct console_ops *ops, void *ctx);
/* One line, without its end of line, which is added. Never waits and never fails. */
void console_line(struct console *c, const char *line, size_t length);
/* The console may have room: sends what is kept, as far as it goes. */
void console_ready(struct console *c);
/* Whether bytes are kept. */
bool console_pending(const struct console *c);

#endif
