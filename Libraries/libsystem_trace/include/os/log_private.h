/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The GRAPHYX Authors
 *
 * The logging calls libc's os_assumes() uses: one composed message without
 * going through the os_log macros, and the prepared message pack. Written
 * from Docs/spec/os-log.md.
 */

#ifndef __os_log_private_h
#define __os_log_private_h

#include <os/log.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/cdefs.h>

/* Bit 0: hand the composed message to the logging system; bit 1: format it
 * into the caller's buffer and return it. Both together return the message
 * and record it. */
#define OS_LOG_F_SEND 0x1
#define OS_LOG_F_COMPOSE 0x2

/* A prepared message: the format string and the arguments already packed
 * for the logging system (Docs/spec/os-log.md). */
struct os_log_pack_s {
    const char *olp_format;
    size_t olp_size;
};
typedef struct os_log_pack_s *os_log_pack_t;

__BEGIN_DECLS

char *os_log_send_and_compose(uint64_t flags, const char **in_fmt, void *buf, size_t bufsize,
                              os_log_t oslog, os_log_type_t type, const char *fmt, ...)
    __attribute__((format(printf, 7, 8)));

char *os_log_pack_send_and_compose(os_log_pack_t pack, os_log_t oslog, os_log_type_t type,
                                   char *buf, size_t bufsize);

/* Syslog/asl shim interface libsystem_asl calls (Docs/spec/os-log.md). */
bool os_log_shim_enabled(void *addr);

void os_log_with_args_4syslog(os_log_t oslog, os_log_type_t type, const char *format, va_list args,
                              void *addr) __attribute__((format(printf, 3, 0)));

__END_DECLS

#endif /* __os_log_private_h */
