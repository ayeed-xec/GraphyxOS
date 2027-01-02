/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The GRAPHYX Authors
 *
 * Signposts: points and intervals of a program's work, recorded through a log
 * object. Written from Docs/spec/os-signpost.md; the numbers in comments are
 * its behaviours.
 */

#ifndef __os_signpost_h
#define __os_signpost_h

#include <os/log.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/cdefs.h>

__BEGIN_DECLS

/* 1 */
typedef uint8_t os_signpost_type_t;
enum {
    OS_SIGNPOST_EVENT = 0x00,
    OS_SIGNPOST_INTERVAL_BEGIN = 0x01,
    OS_SIGNPOST_INTERVAL_END = 0x02,
};
#define OS_SIGNPOST_TYPE_MASK 0x03

/* 2 */
typedef uint64_t os_signpost_id_t;
#define OS_SIGNPOST_ID_NULL ((os_signpost_id_t)0)
#define OS_SIGNPOST_ID_INVALID ((os_signpost_id_t)~0ull)
#define OS_SIGNPOST_ID_EXCLUSIVE ((os_signpost_id_t)0xEEEEB0B5B2B2EEEEull)

#define OS_LOG_CATEGORY_POINTS_OF_INTEREST "PointsOfInterest"

/* 3, 4, 5 */
bool os_signpost_enabled(os_log_t log);
os_signpost_id_t os_signpost_id_generate(os_log_t log);
os_signpost_id_t os_signpost_id_make_with_pointer(os_log_t log, const void *ptr);

/* 7: the entry point every macro ends in. buf holds the arguments as the
 * compiler's __builtin_os_log_format writes them. */
void _os_signpost_emit_with_name_impl(void *dso, os_log_t log, os_signpost_type_t type,
                                      os_signpost_id_t spid, const char *name, const char *format,
                                      uint8_t *buf, uint32_t size);

/* The format, or "" when the macro was called without one. */
#define _os_signpost_format(format, ...) "" format

/* 6: the name and the format are constants; the format and its arguments may be
 * left out. The arguments are evaluated only if the signpost is recorded. */
#define os_signpost_emit_with_type(log, type, spid, name, ...)                                     \
    __extension__({                                                                                \
        os_log_t _os_signpost_log = (log);                                                         \
        os_signpost_id_t _os_signpost_id = (spid);                                                 \
        if (_os_signpost_id != OS_SIGNPOST_ID_NULL && _os_signpost_id != OS_SIGNPOST_ID_INVALID && \
            os_signpost_enabled(_os_signpost_log)) {                                               \
            __attribute__((section("__TEXT,__os_log"))) static const char _os_signpost_name[] =    \
                "" name;                                                                           \
            __attribute__((section("__TEXT,__os_log"))) static const char _os_signpost_fmt[] =     \
                _os_signpost_format(__VA_ARGS__, 0);                                               \
            __attribute__((aligned(16))) uint8_t                                                   \
                _os_signpost_buf[__builtin_os_log_format_buffer_size("" __VA_ARGS__)];             \
            _os_signpost_emit_with_name_impl(                                                      \
                &__dso_handle, _os_signpost_log, (type), _os_signpost_id, _os_signpost_name,       \
                _os_signpost_fmt,                                                                  \
                (uint8_t *)__builtin_os_log_format(_os_signpost_buf, "" __VA_ARGS__),              \
                (uint32_t)sizeof(_os_signpost_buf));                                               \
        }                                                                                          \
    })

#define os_signpost_event_emit(log, spid, name, ...)                                               \
    os_signpost_emit_with_type(log, OS_SIGNPOST_EVENT, spid, name, ##__VA_ARGS__)
#define os_signpost_interval_begin(log, spid, name, ...)                                           \
    os_signpost_emit_with_type(log, OS_SIGNPOST_INTERVAL_BEGIN, spid, name, ##__VA_ARGS__)
#define os_signpost_interval_end(log, spid, name, ...)                                             \
    os_signpost_emit_with_type(log, OS_SIGNPOST_INTERVAL_END, spid, name, ##__VA_ARGS__)

__END_DECLS

#endif /* __os_signpost_h */
