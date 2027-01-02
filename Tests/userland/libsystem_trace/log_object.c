/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The GRAPHYX Authors
 *
 * Stands in for log_object.m, which needs the Objective-C runtime. The booted system tests
 * the real one (Tests/images/userland/objc-arc.m).
 */

#include <stdlib.h>

#include "log_object.h"

struct os_log_s _os_log_default;

struct os_log_s *log_object_create(void)
{
    return calloc(1, sizeof(struct os_log_s));
}

void log_object_destroy(struct os_log_s *log)
{
    free(log->subsystem);
    free(log->category);
    free(log);
}
