// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// <os/signpost.h>, ours (Docs/spec/os-signpost.md): every macro and function, and the
// values of behaviours 1 and 2. run.sh compiles it as C and as C++, and checks that
// names and formats land in __TEXT,__os_log.

#include <os/signpost.h>

#ifndef __cplusplus
#define static_assert _Static_assert
#endif

static_assert(OS_SIGNPOST_EVENT == 0 && OS_SIGNPOST_INTERVAL_BEGIN == 1, "event and begin");
static_assert(OS_SIGNPOST_INTERVAL_END == 2 && OS_SIGNPOST_TYPE_MASK == 3, "end and the mask");
static_assert(sizeof(os_signpost_type_t) == 1 && sizeof(os_signpost_id_t) == 8, "the widths");
static_assert(OS_SIGNPOST_ID_NULL == 0 && OS_SIGNPOST_ID_INVALID == UINT64_MAX, "no identifier");
static_assert(OS_SIGNPOST_ID_EXCLUSIVE == 0xEEEEB0B5B2B2EEEEull, "exclusive");

__BEGIN_DECLS
int trace(int count, const char *what);
__END_DECLS

int trace(int count, const char *what)
{
    os_log_t log = os_log_create("org.graphyx.test", OS_LOG_CATEGORY_POINTS_OF_INTEREST);
    os_signpost_id_t spid = os_signpost_id_generate(log);

    os_signpost_interval_begin(log, spid, "work");
    os_signpost_event_emit(log, OS_SIGNPOST_ID_EXCLUSIVE, "step", "%d of %{public}s", count, what);
    os_signpost_emit_with_type(log, OS_SIGNPOST_EVENT, os_signpost_id_make_with_pointer(log, what),
                               "typed", "count=%d", count);
    os_signpost_interval_end(log, spid, "work", "done");
    return os_signpost_enabled(log);
}
