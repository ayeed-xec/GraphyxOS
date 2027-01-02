// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "deliver.h"

#include <stdlib.h>

struct call called;

static void completion(int kind, void *refcon, IOReturn result, uint32_t count)
{
    called.calls++;
    called.kind = kind;
    called.refcon = refcon;
    called.type = (uint32_t)result;
    called.count = count;
}
static void done0(void *refcon, IOReturn result)
{
    completion(0, refcon, result, 0);
}
static void done1(void *refcon, IOReturn result, void *a)
{
    completion(1, refcon, result, 1);
    called.args[0] = (uint64_t)a;
}
static void done2(void *refcon, IOReturn result, void *a, void *b)
{
    completion(2, refcon, result, 2);
    called.args[0] = (uint64_t)a;
    called.args[1] = (uint64_t)b;
}
static void done(void *refcon, IOReturn result, void **args, uint32_t count)
{
    completion(3, refcon, result, count);
    // every argument the callee is told of must be there to read
    for (uint32_t i = 0; i < count; i++) {
        uint64_t a;
        memcpy(&a, (const char *)args + i * sizeof(a), sizeof(a));
        called.args[i % 16] = a;
    }
}
void *const completions[4] = {(void *)done0, (void *)done1, (void *)done2, (void *)done};

void on_matching(void *refcon, io_iterator_t iterator)
{
    called.calls++;
    called.kind = 100;
    called.refcon = refcon;
    called.object = iterator;
}

void on_interest(void *refcon, io_service_t service, uint32_t type, void *argument)
{
    called.calls++;
    called.kind = 200;
    called.refcon = refcon;
    called.object = service;
    called.type = type;
    called.argument = argument;
}

bool deliver(const void *bytes, size_t size)
{
    // of this size exactly, so that the sanitizer sees a read behind the message
    mach_msg_header_t *msg = malloc(size);
    if (!msg)
        abort();
    memcpy(msg, bytes, size);
    int before[PORTS];
    memcpy(before, port_refs, sizeof(before));
    if (msg->msgh_remote_port)
        port_refs[msg->msgh_remote_port]++;
    if (msg->msgh_bits & MACH_MSGH_BITS_COMPLEX && size >= sizeof(*msg) + sizeof(mach_msg_body_t)) {
        const mach_msg_body_t *body = (const mach_msg_body_t *)(msg + 1);
        const mach_msg_port_descriptor_t *ports = (const mach_msg_port_descriptor_t *)(body + 1);
        size_t room = (size - sizeof(*msg) - sizeof(*body)) / sizeof(*ports);
        for (size_t i = 0; i < body->msgh_descriptor_count && i < room; i++) {
            if (ports[i].type == MACH_MSG_PORT_DESCRIPTOR && ports[i].name < PORTS && ports[i].name)
                port_refs[ports[i].name]++;
        }
    }
    called = (struct call){0};
    IODispatchCalloutFromMessage(NULL, msg, NULL);
    bool all = memcmp(before, port_refs, sizeof(before)) == 0;
    free(msg);
    return all;
}
