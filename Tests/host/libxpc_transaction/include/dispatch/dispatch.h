/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Adds what transaction.c uses; played.c has it, with a clock that only the tests move. */

#ifndef TRANSACTION_DISPATCH_H
#define TRANSACTION_DISPATCH_H

#include_next <dispatch/dispatch.h>

#define DISPATCH_TIME_NOW 0ull
#define NSEC_PER_SEC 1000000000ull
#define DISPATCH_QUEUE_PRIORITY_DEFAULT 0

dispatch_time_t dispatch_time(dispatch_time_t when, int64_t delta);
void dispatch_after_f(dispatch_time_t when, dispatch_queue_t queue, void *context,
                      dispatch_function_t work);
dispatch_queue_t dispatch_get_global_queue(intptr_t identifier, uintptr_t flags);
void dispatch_set_context(struct dispatch_object *object, void *context);
void *dispatch_get_context(struct dispatch_object *object);
void dispatch_set_finalizer_f(struct dispatch_object *object, dispatch_function_t finalizer);

#endif
