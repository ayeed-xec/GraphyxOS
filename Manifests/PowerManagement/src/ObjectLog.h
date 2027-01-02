/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * powerd logs CoreFoundation objects (%@). The unified log of this system has
 * C conversions alone (Docs/spec/libsystem_trace.md, behaviour 4), so a message
 * is made by CoreFoundation first.
 */

#ifndef OBJECT_LOG_H
#define OBJECT_LOG_H

#include <os/log.h>

void log_with_objects(os_log_t log, os_log_type_t type, const char *format, ...);

#endif
