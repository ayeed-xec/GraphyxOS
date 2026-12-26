// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "internal.h"

XPC_EXPORT const char *const _xpc_error_key_description = "XPCErrorDescription";

static struct _xpc_object_s xpc_error_interrupted_object = {
    .type = &_xpc_type_error,
    .refcount = XPC_IMMORTAL_REFCOUNT,
    .u = {.error_desc = "Connection interrupted"},
};

static struct _xpc_object_s xpc_error_invalid_object = {
    .type = &_xpc_type_error,
    .refcount = XPC_IMMORTAL_REFCOUNT,
    .u = {.error_desc = "Connection invalid"},
};

static struct _xpc_object_s xpc_error_termination_object = {
    .type = &_xpc_type_error,
    .refcount = XPC_IMMORTAL_REFCOUNT,
    .u = {.error_desc = "Termination imminent"},
};

XPC_EXPORT xpc_object_t _xpc_error_connection_interrupted = &xpc_error_interrupted_object;
XPC_EXPORT xpc_object_t _xpc_error_connection_invalid = &xpc_error_invalid_object;
XPC_EXPORT xpc_object_t _xpc_error_termination_imminent = &xpc_error_termination_object;

void xpc_main(xpc_connection_handler_t handler)
{
    xpc_connection_t listener = xpc_connection_create(NULL, dispatch_get_main_queue());

    if (listener != NULL) {
        xpc_connection_resume(listener);
        if (handler != NULL) {
            handler(listener);
        }
    }
    dispatch_main();
}
