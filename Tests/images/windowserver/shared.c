// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <mach/mach_vm.h>
#include <mach/task_info.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "roles.h"

unsigned long checks;
unsigned long failures;

void check_failed(const char *file, int line, const char *what)
{
    const char *name = strrchr(file, '/');
    failures++;
    printf("%s:%d: failed: %s\n", name != NULL ? name + 1 : file, line, what);
    fflush(stdout);
}

struct role role_take(bool is_server)
{
    const mach_port_t self = mach_task_self();
    mach_port_t launchd = MACH_PORT_NULL;
    mach_port_t reply = mig_get_reply_port();
    union {
        struct check_in question;
        struct {
            struct check_in_reply message;
            mach_msg_max_trailer_t trailer;
        } answer;
    } m = {0};
    if (task_get_bootstrap_port(self, &launchd) != KERN_SUCCESS)
        abort();
    m.question =
        (struct check_in){.header = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND,
                                                                 MACH_MSG_TYPE_MAKE_SEND_ONCE),
                                     .msgh_size = sizeof m.question,
                                     .msgh_remote_port = launchd,
                                     .msgh_local_port = reply,
                                     .msgh_id = CHECK_IN_ID},
                          .is_server = is_server};
    if (mach_msg(&m.question.header, MACH_SEND_MSG | MACH_RCV_MSG, sizeof m.question, sizeof m,
                 reply, 0, MACH_PORT_NULL) != MACH_MSG_SUCCESS)
        abort();
    return (struct role){m.answer.message.service.name, m.answer.message.control.name,
                         m.answer.message.epoch, m.answer.message.die_at};
}

bool control_send(mach_port_t control, struct control what)
{
    what.header = (mach_msg_header_t){.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0),
                                      .msgh_size = sizeof what,
                                      .msgh_remote_port = control,
                                      .msgh_id = CONTROL_ID};
    return mach_msg(&what.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof what, 0, MACH_PORT_NULL,
                    0, MACH_PORT_NULL) == MACH_MSG_SUCCESS;
}

bool state_ask(mach_port_t control, struct state *out, uint32_t milliseconds)
{
    const mach_port_t self = mach_task_self();
    mach_port_t reply = MACH_PORT_NULL; // its own, so that a late answer goes with it
    struct {
        struct state state;
        mach_msg_max_trailer_t trailer;
    } answer;
    struct control what = {.kind = CONTROL_ASK};
    if (mach_port_allocate(self, MACH_PORT_RIGHT_RECEIVE, &reply) != KERN_SUCCESS)
        abort();
    what.header = (mach_msg_header_t){
        .msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE),
        .msgh_size = sizeof what,
        .msgh_remote_port = control,
        .msgh_local_port = reply,
        .msgh_id = CONTROL_ID};
    bool ok = mach_msg(&what.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof what, 0,
                       MACH_PORT_NULL, milliseconds, MACH_PORT_NULL) == MACH_MSG_SUCCESS;
    // A server that dies with the question sends its send-once right's notification.
    ok = ok &&
         mach_msg(&answer.state.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof answer, reply,
                  milliseconds, MACH_PORT_NULL) == MACH_MSG_SUCCESS &&
         answer.state.header.msgh_id == CONTROL_ID;
    if (ok)
        *out = answer.state;
    mach_port_mod_refs(self, reply, MACH_PORT_RIGHT_RECEIVE, -1);
    return ok;
}

bool admits_all(uint32_t user)
{
    (void)user;
    return true;
}

void seal_plain(void *context, const uint8_t *bytes, size_t length, uint8_t out[32])
{
    (void)context;
    uint64_t sum = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < length; i++)
        sum = (sum ^ bytes[i]) * UINT64_C(1099511628211);
    for (size_t i = 0; i < 32; i++)
        out[i] = (uint8_t)(sum >> (i % 8 * 8));
}

uint32_t names_count(void)
{
    mach_port_name_array_t names;
    mach_port_type_array_t types;
    mach_msg_type_number_t count = 0;
    mach_msg_type_number_t type_count = 0;
    const mach_port_t self = mach_task_self();
    if (mach_port_names(self, &names, &count, &types, &type_count) != KERN_SUCCESS)
        return 0;
    mach_vm_deallocate(self, (mach_vm_address_t)names, count * sizeof *names);
    mach_vm_deallocate(self, (mach_vm_address_t)types, type_count * sizeof *types);
    return count;
}

uint64_t footprint(void)
{
    task_vm_info_data_t info;
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &count) != KERN_SUCCESS)
        return 0;
    return info.phys_footprint;
}

bool message_wait(mach_port_t port, uint32_t milliseconds)
{
    mach_msg_header_t none; // too small for any: the message stays in its queue
    return mach_msg(&none, MACH_RCV_MSG | MACH_RCV_LARGE | MACH_RCV_TIMEOUT, 0, sizeof none, port,
                    milliseconds, MACH_PORT_NULL) == MACH_RCV_TOO_LARGE;
}
