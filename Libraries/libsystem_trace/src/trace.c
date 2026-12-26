/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The GRAPHYX Authors
 *
 * libsystem_trace: the unified logging library, written from
 * Docs/spec/libsystem_trace.md and Docs/spec/os-log.md (ADR-160, ADR-139).
 * Messages are formatted here and handed to libsystem_platform's simple ASL
 * transport (_os_log_simple_shim, Libraries/libplatform/src/simple/log_simple.c).
 */

#include <os/log.h>
#include <os/log_private.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRACE_EXPORT __attribute__((visibility("default")))

/* The exported private sink of libsystem_platform (log_simple_private_impl.h). */
extern void _os_log_simple_shim(uint8_t type, const char *subsystem, const char *message);

extern void _libtrace_init(void);
extern void _libtrace_fork_child(void);
extern bool _os_trace_basesystem_storage_available(void);

struct os_log_s {
    char *subsystem;
    char *category;
};

TRACE_EXPORT struct os_log_s _os_log_default = {NULL, NULL};

/*
 * libSystem's hooks. A message is formatted on the caller's stack and leaves in
 * the same call, so the library has no state of the process to set up at
 * launch or to mend in a forked child.
 */
TRACE_EXPORT void _libtrace_init(void) {}

TRACE_EXPORT void _libtrace_fork_child(void) {}

/* Whether a recovery system keeps the messages it logs. No log is stored. */
TRACE_EXPORT bool _os_trace_basesystem_storage_available(void)
{
    return false;
}

static char *trace_strdup(const char *s)
{
    size_t len = strlen(s) + 1;
    char *copy = malloc(len);
    if (copy != NULL) {
        memcpy(copy, s, len);
    }
    return copy;
}

/*
 * Formats fmt and ap. When the text fits in buf (buf non-NULL and bufsize
 * greater than 0, NUL included) buf is returned; otherwise a malloc buffer of
 * the exact size is returned and the caller frees it. NULL means formatting
 * or allocation failed.
 */
static char *trace_format(char *buf, size_t bufsize, const char *fmt, va_list ap)
{
    va_list ap_copy;
    char *out;
    int n;

    va_copy(ap_copy, ap);
    n = vsnprintf(buf, bufsize, fmt, ap);
    if (n < 0) {
        va_end(ap_copy);
        return NULL;
    }
    if ((size_t)n < bufsize) {
        va_end(ap_copy);
        return buf;
    }
    out = malloc((size_t)n + 1);
    if (out != NULL) {
        vsnprintf(out, (size_t)n + 1, fmt, ap_copy);
    }
    va_end(ap_copy);
    return out;
}

static void trace_send(os_log_t log, os_log_type_t type, const char *message)
{
    if (log == OS_LOG_DISABLED || message == NULL) {
        return;
    }
    _os_log_simple_shim((uint8_t)type, log->subsystem, message);
}

TRACE_EXPORT os_log_t os_log_create(const char *subsystem, const char *category)
{
    struct os_log_s *log = calloc(1, sizeof(*log));

    if (log == NULL) {
        return OS_LOG_DISABLED;
    }
    if (subsystem != NULL && (log->subsystem = trace_strdup(subsystem)) == NULL) {
        free(log);
        return OS_LOG_DISABLED;
    }
    if (category != NULL && (log->category = trace_strdup(category)) == NULL) {
        free(log->subsystem);
        free(log);
        return OS_LOG_DISABLED;
    }
    return log;
}

TRACE_EXPORT bool os_log_type_enabled(os_log_t log, os_log_type_t type)
{
    (void)type;
    return log != OS_LOG_DISABLED;
}

TRACE_EXPORT void _os_log_internal(void *dso, os_log_t log, os_log_type_t type, const char *message,
                                   ...)
{
    char small[512];
    char *out;
    va_list ap;

    (void)dso;
    if (log == OS_LOG_DISABLED || message == NULL) {
        return;
    }
    va_start(ap, message);
    out = trace_format(small, sizeof(small), message, ap);
    va_end(ap);
    if (out == NULL) {
        return;
    }
    trace_send(log, type, out);
    if (out != small) {
        free(out);
    }
}

TRACE_EXPORT char *os_log_send_and_compose(uint64_t flags, const char **in_fmt, void *buf,
                                           size_t bufsize, os_log_t oslog, os_log_type_t type,
                                           const char *fmt, ...)
{
    char small[512];
    char *out;
    va_list ap;

    if (in_fmt != NULL && fmt != NULL) {
        *in_fmt = fmt;
    }
    if (flags == 0 || fmt == NULL) {
        return NULL;
    }
    va_start(ap, fmt);
    if (flags & OS_LOG_F_COMPOSE) {
        out = trace_format((char *)buf, bufsize, fmt, ap);
        va_end(ap);
        if (out != NULL && (flags & OS_LOG_F_SEND)) {
            trace_send(oslog, type, out);
        }
        return out;
    }
    out = trace_format(small, sizeof(small), fmt, ap);
    va_end(ap);
    if (out != NULL) {
        trace_send(oslog, type, out);
        if (out != small) {
            free(out);
        }
    }
    return NULL;
}

TRACE_EXPORT char *os_log_pack_send_and_compose(os_log_pack_t pack, os_log_t oslog,
                                                os_log_type_t type, char *buf, size_t bufsize)
{
    const char *message;
    char *out;
    size_t len;

    if (pack == NULL || pack->olp_format == NULL) {
        return NULL;
    }
    message = pack->olp_format;
    len = strlen(message) + 1;
    if (buf != NULL && bufsize >= len) {
        memcpy(buf, message, len);
        out = buf;
    }
    else {
        out = malloc(len);
        if (out == NULL) {
            return NULL;
        }
        memcpy(out, message, len);
    }
    trace_send(oslog, type, out);
    return out;
}

TRACE_EXPORT bool os_log_shim_enabled(void *addr)
{
    return addr != NULL;
}

TRACE_EXPORT void os_log_with_args_4syslog(os_log_t oslog, os_log_type_t type, const char *format,
                                           va_list args, void *addr)
{
    char small[512];
    char *out;

    (void)addr;
    if (format == NULL) {
        return;
    }
    out = trace_format(small, sizeof(small), format, args);
    if (out == NULL) {
        return;
    }
    trace_send(oslog, type, out);
    if (out != small) {
        free(out);
    }
}
