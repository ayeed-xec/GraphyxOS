/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The GRAPHYX Authors
 *
 * The class of log handles (Docs/spec/libsystem_trace.md, behaviour 1; ADR-700). os/log.h
 * declares a handle as an os object, so Objective-C code retains and releases it. Every
 * handle has the counts of a global object, which OS_object of libdispatch leaves alone.
 */

#include <limits.h>
#include <stddef.h>
#include <stdlib.h>

#include <os/log.h>
#include <os/object_private.h>

#include "log_object.h"

_Static_assert(offsetof(struct os_log_s, next) == 16, "the header of an os object");

/* clang-format off */
__attribute__((visibility("default")))
_OS_OBJECT_DECL_SUBCLASS_INTERFACE(os_log, object)
    /* clang-format on */

    OS_OBJECT_OBJC_CLASS_DECL(os_log);

__attribute__((visibility("default"))) struct os_log_s _os_log_default = {
    .isa = &OS_OBJECT_CLASS_SYMBOL(os_log),
    .references = _OS_OBJECT_GLOBAL_REFCNT,
    .outside_references = _OS_OBJECT_GLOBAL_REFCNT,
};

@implementation OS_OBJECT_CLASS (os_log)

- (instancetype)init
{
    /* os_log_create() makes a handle. */
    abort();
}

- (void)dealloc
{
    struct os_log_s *log = (struct os_log_s *)self;

    free(log->subsystem);
    free(log->category);
    [super dealloc];
}

@end

struct os_log_s *log_object_create(void)
{
    struct os_log_s *log = (struct os_log_s *)_os_object_alloc([OS_OBJECT_CLASS(os_log) class],
                                                               sizeof(struct os_log_s));

    log->references = log->outside_references = _OS_OBJECT_GLOBAL_REFCNT;
    return log;
}

void log_object_destroy(struct os_log_s *log)
{
    _os_object_dealloc((_os_object_t)log);
}
