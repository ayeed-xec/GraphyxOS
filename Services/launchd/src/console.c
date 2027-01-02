/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "console.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define NOTICE_MAX 64u

void console_init(struct console *c, const struct console_ops *ops, void *ctx)
{
    c->ops = ops;
    c->ctx = ctx;
    c->first = 0;
    c->kept = 0;
    c->lost = 0;
    c->lost_ever = 0;
    c->waiting = false;
}

bool console_pending(const struct console *c)
{
    return c->kept != 0;
}

static void keep(struct console *c, const char *bytes, size_t length)
{
    size_t at = (c->first + c->kept) % CONSOLE_KEPT_MAX;
    size_t part = CONSOLE_KEPT_MAX - at;

    if (length == 0) {
        return;
    }
    if (part > length) {
        part = length;
    }
    memcpy(c->bytes + at, bytes, part);
    memcpy(c->bytes, bytes + part, length - part);
    c->kept += length;
}

/* Sends kept bytes until there are none or the console takes no more. True when none are left. */
static bool send_kept(struct console *c)
{
    bool renewed = false;

    while (c->kept != 0) {
        size_t part = CONSOLE_KEPT_MAX - c->first;
        ssize_t n;

        if (part > c->kept) {
            part = c->kept;
        }
        n = c->ops->write(c->ctx, c->bytes + c->first, part);
        if (n > 0) {
            c->first = (c->first + (size_t)n) % CONSOLE_KEPT_MAX;
            c->kept -= (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0 && errno != EAGAIN && !renewed && c->ops->renew(c->ctx) == 0) {
            renewed = true; /* once in a call: a console that is gone again waits for the next */
            continue;
        }
        if (!c->waiting) {
            c->waiting = true;
            c->ops->want_room(c->ctx);
        }
        return false;
    }
    c->first = 0;
    return true;
}

static size_t notice(const struct console *c, char text[NOTICE_MAX])
{
    int n = snprintf(text, NOTICE_MAX, "[E] launchd: console: %llu lines lost\n",
                     (unsigned long long)c->lost);

    return n > 0 && (size_t)n < NOTICE_MAX ? (size_t)n : 0;
}

/* Keeps a whole line, after the count of the lost ones when there is one. False: no room. */
static bool keep_line(struct console *c, const char *line, size_t length, bool end)
{
    char text[NOTICE_MAX];
    size_t said = c->lost != 0 ? notice(c, text) : 0;
    size_t need = length + (end ? 1 : 0);

    if (need > CONSOLE_KEPT_MAX - c->kept || said > CONSOLE_KEPT_MAX - c->kept - need) {
        return false;
    }
    if (said != 0) {
        keep(c, text, said);
        c->lost = 0;
    }
    keep(c, line, length);
    if (end) {
        keep(c, "\n", 1);
    }
    return true;
}

void console_line(struct console *c, const char *line, size_t length)
{
    if (keep_line(c, line, length, true)) {
        (void)send_kept(c);
        return;
    }
    c->lost++;
    c->lost_ever++;
}

void console_ready(struct console *c)
{
    c->waiting = false;
    if (send_kept(c) && c->lost != 0 && keep_line(c, NULL, 0, false)) {
        (void)send_kept(c);
    }
}
