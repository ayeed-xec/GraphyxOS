/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Bounded, rate-limited log formatter. Every line is truncated to LOG_LINE_MAX bytes.
 *
 * A console takes only so much in a second (and what it does not take is kept in console.c,
 * or lost and counted there), so the lines of one second are limited. The system has
 * LOG_BURST of each level, which no user can use up. Each user has LOG_USER_LINES, and
 * after those takes from LOG_SHARED_LINES that are for all users. Users for whom the table
 * has no place in this second are one user together, so nobody gets more by being many.
 * How many lines were lost is said with the first line after that second.
 *
 * Callers never pass environment values.
 */

#include "launchd.h"
#include "platform.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define LEVELS (sizeof(((struct log *)0)->count) / sizeof(unsigned))
#define OTHERS (LOG_USERS - 1) /* the place of all who have none */
#define WINDOW_MS 1000

void log_init(struct log *log, const struct platform *platform)
{
    memset(log, 0, sizeof(*log));
    log->platform = platform;
}

__attribute__((format(printf, 3, 0))) static void emit(struct log *log, enum log_level level,
                                                       const char *format, va_list args)
{
    static const char start[] = "launchd: ";
    const struct platform *p = log->platform;
    char line[LOG_LINE_MAX + 1];
    size_t length = sizeof(start) - 1;
    int n;

    memcpy(line, start, sizeof(start));
    n = vsnprintf(line + length, sizeof(line) - length, format, args);
    if (n < 0 || p->log_write == NULL) {
        return;
    }
    length = (size_t)n < sizeof(line) - length ? length + (size_t)n : sizeof(line) - 1;
    /* Names and paths come from users: none may start a line of its own or drive a terminal. */
    for (size_t i = 0; i < length; i++) {
        if ((unsigned char)line[i] < 0x20 || (unsigned char)line[i] >= 0x7f) {
            line[i] = '?';
        }
    }
    p->log_write(p->ctx, level, line, length);
}

/* A line of its own, that counts for nobody. */
__attribute__((format(printf, 3, 4))) static void say(struct log *log, enum log_level level,
                                                      const char *format, ...)
{
    va_list args;

    va_start(args, format);
    emit(log, level, format, args);
    va_end(args);
}

/* Says what the last second lost, and starts a new one. */
static void next_window(struct log *log, uint64_t now)
{
    for (size_t i = 0; i < LEVELS; i++) {
        if (log->lost[i] != 0) {
            say(log, (enum log_level)i, "%u log lines suppressed", log->lost[i]);
        }
    }
    for (size_t i = 0; i < log->nusers; i++) {
        const struct log_user *user = &log->users[i];

        if (user->lost != 0 && (i == OTHERS || user->uid == LOG_NOBODY)) {
            say(log, LOG_NOTE, "other users: %u log lines suppressed", user->lost);
        }
        else if (user->lost != 0) {
            say(log, LOG_NOTE, "user %u: %u log lines suppressed", (unsigned)user->uid, user->lost);
        }
    }
    memset(log->count, 0, sizeof(log->count));
    memset(log->lost, 0, sizeof(log->lost));
    memset(log->users, 0, sizeof(log->users));
    log->nusers = 0;
    log->shared = 0;
    log->window_ms = now;
}

/* The user's place in this second. */
static struct log_user *user_of(struct log *log, uid_t uid)
{
    size_t i = 0;

    while (i < log->nusers && i < OTHERS && log->users[i].uid != uid) {
        i++;
    }
    if (i == log->nusers) {
        log->users[i].uid = uid;
        log->nusers++;
    }
    return &log->users[i];
}

static bool may_log(struct log *log, uid_t uid, enum log_level level)
{
    struct log_user *user;

    if (uid == 0) {
        if (log->count[level] >= LOG_BURST) {
            log->lost[level]++;
            return false;
        }
        log->count[level]++;
        return true;
    }
    user = user_of(log, uid);
    if (user->count < LOG_USER_LINES) {
        user->count++;
        return true;
    }
    if (log->shared < LOG_SHARED_LINES) {
        log->shared++;
        return true;
    }
    user->lost++;
    return false;
}

__attribute__((format(printf, 4, 0))) static void
log_line(struct log *log, uid_t uid, enum log_level level, const char *format, va_list args)
{
    const struct platform *p = log != NULL ? log->platform : NULL;
    uint64_t now;

    if (p == NULL || (unsigned)level >= LEVELS) {
        return;
    }
    now = p->clock_monotonic_ms != NULL ? p->clock_monotonic_ms(p->ctx) : 0;
    if (now < log->window_ms || now - log->window_ms >= WINDOW_MS) {
        next_window(log, now);
    }
    if (may_log(log, uid, level)) {
        emit(log, level, format, args);
    }
}

uid_t log_about(struct log *log, uid_t uid)
{
    uid_t before = log->subject;

    log->subject = uid;
    return before;
}

void log_message(struct log *log, enum log_level level, const char *format, ...)
{
    va_list args;

    va_start(args, format);
    log_line(log, log != NULL ? log->subject : 0, level, format, args);
    va_end(args);
}

void log_message_for(struct log *log, uid_t uid, enum log_level level, const char *format, ...)
{
    va_list args;

    va_start(args, format);
    log_line(log, uid, level, format, args);
    va_end(args);
}
