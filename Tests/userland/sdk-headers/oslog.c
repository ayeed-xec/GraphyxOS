// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// <os/log.h>, ours (Docs/spec/os-log.md): every function and macro of
// behaviours 4 and 5, and the type values of behaviour 1. run.sh also checks
// that the format strings land in __TEXT,__os_log.

#include <os/log.h>

_Static_assert(OS_LOG_TYPE_DEFAULT == 0x00 && OS_LOG_TYPE_INFO == 0x01, "default and info");
_Static_assert(OS_LOG_TYPE_DEBUG == 0x02 && OS_LOG_TYPE_ERROR == 0x10, "debug and error");
_Static_assert(OS_LOG_TYPE_FAULT == 0x11 && sizeof(os_log_type_t) == 1, "fault, and the width");

int report(int code);
int report(int code)
{
    os_log_t log = os_log_create("org.graphyx.test", "probe");
    if (log == OS_LOG_DISABLED) {
        log = OS_LOG_DEFAULT;
    }
    os_log(log, "code %d", code);
    os_log_info(log, "info %s", "text");
    os_log_debug(log, "debug %u", 1u);
    os_log_error(log, "error %ld", 2L);
    os_log_fault(log, "fault");
    os_log_with_type(log, OS_LOG_TYPE_ERROR, "typed %d", code);
    return os_log_type_enabled(log, OS_LOG_TYPE_ERROR) + os_log_info_enabled(log) +
           os_log_debug_enabled(log);
}
