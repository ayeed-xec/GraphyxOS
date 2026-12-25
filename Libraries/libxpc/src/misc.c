// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <mach/mach.h>

#include "internal.h"

/* Declared in <servers/bootstrap.h>, staged by the Libc manifest for Libc only. */
XPC_EXPORT kern_return_t bootstrap_parent(mach_port_t bp, mach_port_t *parent_port);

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

/*
 * launchd's bootstrap protocol (protocol_jobmgr.defs): subsystem 400, where
 * routine parent is the fifth entry (create_server, check_in, register,
 * look_up, parent), so the MIG request id is 404 and its reply id is 504.
 */
#define BOOTSTRAP_SUBSYSTEM 400u
#define BOOTSTRAP_PARENT_ROUTINE 4u
#define BOOTSTRAP_PARENT_REQUEST_ID (BOOTSTRAP_SUBSYSTEM + BOOTSTRAP_PARENT_ROUTINE)
#define BOOTSTRAP_PARENT_REPLY_ID (BOOTSTRAP_PARENT_REQUEST_ID + 100u)

kern_return_t bootstrap_parent(mach_port_t bp, mach_port_t *parent_port)
{
    unsigned char reply_buffer[256] __attribute__((aligned(8)));
    mach_port_t reply_port = MACH_PORT_NULL;
    mach_port_t received = MACH_PORT_NULL;
    mach_msg_header_t *reply;
    mach_msg_header_t request;
    kern_return_t kr;

    if (parent_port == NULL) {
        return KERN_INVALID_ARGUMENT;
    }
    *parent_port = MACH_PORT_NULL;
    if (bp == MACH_PORT_NULL) {
        return KERN_INVALID_ARGUMENT;
    }
    kr = mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &reply_port);
    if (kr != KERN_SUCCESS) {
        return kr;
    }
    memset(&request, 0, sizeof(request));
    request.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
    request.msgh_size = sizeof(request);
    request.msgh_remote_port = bp;
    request.msgh_local_port = reply_port;
    request.msgh_id = BOOTSTRAP_PARENT_REQUEST_ID;
    kr = mach_msg(&request, MACH_SEND_MSG, sizeof(request), 0, MACH_PORT_NULL,
                  MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
    if (kr != MACH_MSG_SUCCESS) {
        mach_port_destroy(mach_task_self(), reply_port);
        return kr;
    }
    memset(reply_buffer, 0, sizeof(reply_buffer));
    reply = (mach_msg_header_t *)reply_buffer;
    reply->msgh_size = sizeof(reply_buffer);
    kr = mach_msg(reply, MACH_RCV_MSG, 0, sizeof(reply_buffer), reply_port, MACH_MSG_TIMEOUT_NONE,
                  MACH_PORT_NULL);
    if (kr != MACH_MSG_SUCCESS) {
        mach_port_destroy(mach_task_self(), reply_port);
        return kr;
    }
    kr = KERN_FAILURE;
    if (reply->msgh_id == BOOTSTRAP_PARENT_REPLY_ID) {
        size_t offset = sizeof(mach_msg_header_t);
        uint32_t descriptor_count = 0;
        if ((reply->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0 &&
            reply->msgh_size >= offset + sizeof(uint32_t)) {
            memcpy(&descriptor_count, reply_buffer + offset, sizeof(descriptor_count));
            offset += sizeof(uint32_t);
            for (uint32_t i = 0; i < descriptor_count; i++) {
                uint8_t type = reply_buffer[offset + 11];
                if (type == MACH_MSG_PORT_DESCRIPTOR) {
                    mach_msg_port_descriptor_t descriptor;
                    memcpy(&descriptor, reply_buffer + offset, sizeof(descriptor));
                    if (received == MACH_PORT_NULL) {
                        received = descriptor.name;
                    }
                    else if (descriptor.name != MACH_PORT_NULL) {
                        mach_port_deallocate(mach_task_self(), descriptor.name);
                    }
                    offset += sizeof(descriptor);
                }
                else if (type == MACH_MSG_OOL_DESCRIPTOR) {
                    offset += 16;
                }
                else {
                    break;
                }
            }
        }
        if (offset + 12 <= reply->msgh_size) {
            int32_t return_code = 0;
            memcpy(&return_code, reply_buffer + offset + 8, sizeof(return_code));
            if (return_code == KERN_SUCCESS && received != MACH_PORT_NULL) {
                *parent_port = received;
                received = MACH_PORT_NULL;
                kr = KERN_SUCCESS;
            }
            else if (return_code != KERN_SUCCESS) {
                kr = return_code;
            }
        }
        if (received != MACH_PORT_NULL) {
            mach_port_deallocate(mach_task_self(), received);
        }
    }
    mach_port_destroy(mach_task_self(), reply_port);
    return kr;
}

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
