/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The GRAPHYX Authors
 *
 * The unified logging interface: log objects, message types and the macros
 * that record a message. Written from Docs/spec/os-log.md; the numbers in
 * comments are its behaviours.
 */

#ifndef __os_log_h
#define __os_log_h

#include <Availability.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/cdefs.h>

#if __has_include(<os/object.h>)
#include <os/object.h>
#endif

__BEGIN_DECLS

/* 2: an os object where <os/object.h> declares them, else an opaque pointer. */
#ifdef OS_OBJECT_DECL
OS_OBJECT_DECL(os_log);
#else
typedef struct os_log_s *os_log_t;
#endif

/* 1 */
typedef uint8_t os_log_type_t;
enum {
    OS_LOG_TYPE_DEFAULT = 0x00,
    OS_LOG_TYPE_INFO = 0x01,
    OS_LOG_TYPE_DEBUG = 0x02,
    OS_LOG_TYPE_ERROR = 0x10,
    OS_LOG_TYPE_FAULT = 0x11,
};

/* 3 */
extern struct os_log_s _os_log_default;
#define OS_LOG_DISABLED ((os_log_t)0)
#ifdef OS_OBJECT_GLOBAL_OBJECT
#define OS_LOG_DEFAULT OS_OBJECT_GLOBAL_OBJECT(os_log_t, _os_log_default)
#else
#define OS_LOG_DEFAULT ((os_log_t) & _os_log_default)
#endif

/* 4 */
/* The caller owns the handle, which is how code with ARC knows to release it. */
#ifdef OS_OBJECT_RETURNS_RETAINED
OS_OBJECT_RETURNS_RETAINED
#endif
os_log_t os_log_create(const char *subsystem, const char *category);
bool os_log_type_enabled(os_log_t log, os_log_type_t type);
#define os_log_info_enabled(log) os_log_type_enabled(log, OS_LOG_TYPE_INFO)
#define os_log_debug_enabled(log) os_log_type_enabled(log, OS_LOG_TYPE_DEBUG)

/* 5: the entry point every message macro ends in. The linker's __dso_handle
 * alias names the image's mach header on Darwin (libplatform's
 * log_simple_private_impl.h declares the same type). */
struct mach_header;
extern struct mach_header __dso_handle;
void _os_log_internal(void *dso, os_log_t log, os_log_type_t type, const char *message, ...)
    __osloglike(4, 5);

/* Never called: it only lets the compiler check the arguments against the
 * format, as printf would. */
static inline void _os_log_check_format(const char *format, ...) __osloglike(1, 2);
static inline void _os_log_check_format(const char *format, ...)
{
    (void)format;
}

#define os_log_with_type(log, type, format, ...)                                                   \
    __extension__({                                                                                \
        _Static_assert(__builtin_constant_p(format), "os_log needs a constant format string");     \
        __attribute__((section("__TEXT,__os_log"))) static const char _os_log_format[] = format;   \
        if (0) {                                                                                   \
            _os_log_check_format(format, ##__VA_ARGS__);                                           \
        }                                                                                          \
        else {                                                                                     \
            _os_log_internal(&__dso_handle, log, type, _os_log_format, ##__VA_ARGS__);             \
        }                                                                                          \
        __asm__(""); /* not a tail call */                                                         \
    })

#define os_log(log, format, ...) os_log_with_type(log, OS_LOG_TYPE_DEFAULT, format, ##__VA_ARGS__)
#define os_log_info(log, format, ...) os_log_with_type(log, OS_LOG_TYPE_INFO, format, ##__VA_ARGS__)
#define os_log_debug(log, format, ...)                                                             \
    os_log_with_type(log, OS_LOG_TYPE_DEBUG, format, ##__VA_ARGS__)
#define os_log_error(log, format, ...)                                                             \
    os_log_with_type(log, OS_LOG_TYPE_ERROR, format, ##__VA_ARGS__)
#define os_log_fault(log, format, ...)                                                             \
    os_log_with_type(log, OS_LOG_TYPE_FAULT, format, ##__VA_ARGS__)

__END_DECLS

#endif /* __os_log_h */
