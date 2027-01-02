/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The GRAPHYX Authors
 *
 * What the files of libsystem_trace share.
 */

#ifndef TRACE_H
#define TRACE_H

#include <os/log.h>

#define TRACE_EXPORT __attribute__((visibility("default")))

/* Hands a finished message to libsystem_platform's transport with the handle's
 * subsystem. A disabled handle or a NULL message sends nothing. */
__attribute__((visibility("hidden"))) void trace_send(os_log_t log, os_log_type_t type,
                                                      const char *message);

#endif /* TRACE_H */
