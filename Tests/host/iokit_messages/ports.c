// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Ports as counters.
#include <mach/mach.h>
#include <stdlib.h>

int port_refs[PORTS];
mach_msg_header_t last_sent;
mach_msg_size_t last_sent_size;
int sends;

mach_port_t mach_task_self(void)
{
    return 1000;
}

kern_return_t mach_port_get_refs(mach_port_t task, mach_port_t name, int right,
                                 mach_port_urefs_t *refs)
{
    (void)task;
    (void)right;
    if (name >= PORTS || port_refs[name] == 0)
        return KERN_INVALID_NAME;
    *refs = (mach_port_urefs_t)port_refs[name];
    return KERN_SUCCESS;
}

kern_return_t mach_port_deallocate(mach_port_t task, mach_port_t name)
{
    (void)task;
    if (name == MACH_PORT_NULL || name >= PORTS)
        return KERN_INVALID_NAME;
    // giving back more than one has is how a name comes to mean another port
    if (--port_refs[name] < 0)
        abort();
    return KERN_SUCCESS;
}

kern_return_t mach_port_allocate(mach_port_t task, int right, mach_port_t *name)
{
    (void)task;
    (void)right;
    *name = PORTS - 1;
    port_refs[*name] = 1;
    return KERN_SUCCESS;
}

kern_return_t mach_port_mod_refs(mach_port_t task, mach_port_t name, int right, int delta)
{
    (void)task;
    (void)right;
    port_refs[name] += delta;
    return KERN_SUCCESS;
}

static natural_t limit = 5;
kern_return_t mach_port_get_attributes(mach_port_t task, mach_port_t name, int flavor,
                                       mach_port_info_t info, mach_msg_type_number_t *count)
{
    (void)task;
    (void)name;
    (void)flavor;
    (void)count;
    *info = limit;
    return KERN_SUCCESS;
}
kern_return_t mach_port_set_attributes(mach_port_t task, mach_port_t name, int flavor,
                                       mach_port_info_t info, mach_msg_type_number_t count)
{
    (void)task;
    (void)name;
    (void)flavor;
    (void)count;
    limit = *info;
    return KERN_SUCCESS;
}

// As libsystem_kernel does it: the remote port and every port in the body.
void mach_msg_destroy(mach_msg_header_t *msg)
{
    mach_port_deallocate(0, msg->msgh_remote_port);
    if (!(msg->msgh_bits & MACH_MSGH_BITS_COMPLEX) ||
        msg->msgh_size < sizeof(*msg) + sizeof(mach_msg_body_t))
        return;
    const mach_msg_body_t *body = (const mach_msg_body_t *)(msg + 1);
    const mach_msg_port_descriptor_t *ports = (const mach_msg_port_descriptor_t *)(body + 1);
    size_t room = (msg->msgh_size - sizeof(*msg) - sizeof(*body)) / sizeof(*ports);
    for (size_t i = 0; i < body->msgh_descriptor_count && i < room; i++) {
        if (ports[i].type == MACH_MSG_PORT_DESCRIPTOR)
            mach_port_deallocate(0, ports[i].name);
    }
}

kern_return_t mach_msg(mach_msg_header_t *msg, int option, mach_msg_size_t send,
                       mach_msg_size_t receive, mach_port_t name, natural_t timeout,
                       mach_port_t notify)
{
    (void)receive;
    (void)name;
    (void)timeout;
    (void)notify;
    if (option & MACH_SEND_MSG) {
        last_sent = *msg;
        last_sent_size = send;
        sends++;
    }
    return MACH_MSG_SUCCESS;
}
