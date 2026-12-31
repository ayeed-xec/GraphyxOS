/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Bounded, rate-limited log formatter. Every line is truncated to
 * LOG_LINE_MAX bytes; a level emits at most LOG_BURST lines per second
 * and reports the count it suppressed when the next window opens. Callers
 * never pass environment values.
 */

#include "launchd.h"
#include "platform.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void log_init(struct log *log, const struct platform *platform)
{
    memset(log, 0, sizeof(*log));
    log->platform = platform;
}

static void emit(struct log *log, enum log_level level, const char *text, size_t length)
{
    const struct platform *p = log->platform;

    if (p != NULL && p->log_write != NULL) {
        p->log_write(p->ctx, level, text, length);
    }
}

void log_message(struct log *log, enum log_level level, const char *format, ...)
{
    const struct platform *p = log->platform;
    char line[LOG_LINE_MAX + 1];
    uint64_t now;
    unsigned idx = (unsigned)level;
    int n;
    va_list args;

    if (log == NULL || p == NULL || idx >= 3) {
        return;
    }
    now = p->clock_monotonic_ms != NULL ? p->clock_monotonic_ms(p->ctx) : 0;
    if (now < log->window_ms[idx] || now - log->window_ms[idx] >= 1000) {
        if (log->suppressed[idx] > 0) {
            char note[64];

            log->suppressed[idx] = 0;
            n = snprintf(note, sizeof(note), "launchd: (log lines suppressed)");
            if (n > 0) {
                emit(log, level, note, (size_t)n);
            }
        }
        log->window_ms[idx] = now;
        log->count[idx] = 0;
    }
    if (log->count[idx] >= LOG_BURST) {
        log->suppressed[idx]++;
        return;
    }
    log->count[idx]++;
    n = snprintf(line, sizeof(line), "launchd: ");
    va_start(args, format);
    if (n < 0 || (size_t)n >= sizeof(line)) {
        va_end(args);
        return;
    }
    {
        int m = vsnprintf(line + n, sizeof(line) - (size_t)n, format, args);

        va_end(args);
        if (m < 0) {
            return;
        }
        if ((size_t)m >= sizeof(line) - (size_t)n) {
            n = (int)sizeof(line) - 1;
        }
        else {
            n += m;
        }
    }
    /* Names and paths come from users: none may start a line of its own or drive a terminal. */
    for (int i = 0; i < n; i++) {
        if ((unsigned char)line[i] < 0x20 || line[i] == 0x7f) {
            line[i] = '?';
        }
    }
    emit(log, level, line, (size_t)n);
}
