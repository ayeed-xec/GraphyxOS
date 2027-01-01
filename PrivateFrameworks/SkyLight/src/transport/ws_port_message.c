// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_port_message.h"

#include <mach/mach_time.h>
#include <mach/notify.h>
#include <mach_debug/ipc_info.h>
#include <string.h>

// The places in an audit token. bsm/libbsm.h has functions for them in a library of its own.
enum { TOKEN_EUID = 1, TOKEN_PID = 5, TOKEN_PID_VERSION = 7 };

static bool one_right(const mach_msg_header_t *header)
{
    const struct ws_port_surface *message = (const struct ws_port_surface *)header;
    return header->msgh_size >= sizeof *message && message->body.msgh_descriptor_count == 1 &&
           message->memory.type == MACH_MSG_PORT_DESCRIPTOR &&
           message->memory.disposition == MACH_MSG_TYPE_PORT_SEND;
}

// Nobody is asked for an answer, so nobody may want one.
static bool no_reply(const mach_msg_header_t *header)
{
    return header->msgh_remote_port == MACH_PORT_NULL &&
           header->msgh_voucher_port == MACH_PORT_NULL;
}

static enum ws_port_kind read_notice(const mach_msg_header_t *header, struct ws_port_content *out)
{
    // The two kinds have their number at the same place, behind the NDR record.
    const mach_dead_name_notification_t *notice = (const mach_dead_name_notification_t *)header;
    if (header->msgh_id == MACH_NOTIFY_NO_SENDERS)
        return WS_PORT_NO_SENDERS;
    if (header->msgh_size < offsetof(mach_dead_name_notification_t, trailer))
        return WS_PORT_OTHER_NOTICE;
    out->name = notice->not_port;
    if (header->msgh_id == MACH_NOTIFY_SEND_POSSIBLE)
        return WS_PORT_SEND_POSSIBLE;
    if (header->msgh_id == MACH_NOTIFY_DEAD_NAME)
        return WS_PORT_DEAD_NAME;
    return WS_PORT_OTHER_NOTICE;
}

static enum ws_port_kind read_message(const mach_msg_header_t *header, struct ws_port_content *out)
{
    const bool complex = (header->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0;
    if (!no_reply(header) || (complex && !one_right(header)))
        return WS_PORT_BAD;
    switch (header->msgh_id) {
    case WS_PORT_CONNECT_ID: {
        const struct ws_port_connect *connect = (const struct ws_port_connect *)header;
        if (!complex || header->msgh_size != sizeof *connect)
            return WS_PORT_BAD;
        out->version = connect->version;
        return WS_PORT_CONNECT;
    }
    case WS_PORT_ACCEPT_ID: {
        const struct ws_port_accept *accept = (const struct ws_port_accept *)header;
        if (!complex || header->msgh_size != sizeof *accept)
            return WS_PORT_BAD;
        out->version = accept->version;
        out->status = accept->status;
        return WS_PORT_ACCEPT;
    }
    case WS_PORT_MESSAGE_ID: {
        size_t before = complex ? sizeof(struct ws_port_surface) : sizeof *header;
        out->bytes = (const uint8_t *)header + before;
        out->length = header->msgh_size - before;
        return WS_PORT_MESSAGE;
    }
    default:
        return WS_PORT_BAD;
    }
}

struct ws_port_content ws_port_read(const mach_msg_header_t *header)
{
    struct ws_port_content content = {.kind = WS_PORT_BAD};
    const mach_msg_audit_trailer_t *trailer =
        (const mach_msg_audit_trailer_t *)((const uint8_t *)header + round_msg(header->msgh_size));
    if (trailer->msgh_trailer_type != MACH_MSG_TRAILER_FORMAT_0 ||
        trailer->msgh_trailer_size < sizeof *trailer)
        return content;
    content.sender.pid = trailer->msgh_audit.val[TOKEN_PID];
    content.sender.version = trailer->msgh_audit.val[TOKEN_PID_VERSION];
    content.sender.user = trailer->msgh_audit.val[TOKEN_EUID];
    // The kernel's own token is all zero, and so is no process's: 0 is the pid of the kernel.
    if (content.sender.pid == 0)
        content.kind = read_notice(header, &content);
    else
        content.kind = read_message(header, &content);
    return content;
}

mach_port_t ws_port_take_right(mach_msg_header_t *header)
{
    if ((header->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0 || !one_right(header))
        return MACH_PORT_NULL;
    struct ws_port_surface *message = (struct ws_port_surface *)header;
    mach_port_t right = message->memory.name;
    message->memory.name = MACH_PORT_NULL;
    return right;
}

mach_msg_size_t ws_port_write(union ws_port_buffer *buffer, mach_port_t port, const void *bytes,
                              size_t length, mach_port_t memory)
{
    struct ws_port_surface *message = (struct ws_port_surface *)buffer;
    size_t before = memory != MACH_PORT_NULL ? sizeof *message : sizeof message->header;
    memset(message, 0, before);
    message->header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
    message->header.msgh_size = (mach_msg_size_t)(before + length);
    message->header.msgh_remote_port = port;
    message->header.msgh_id = WS_PORT_MESSAGE_ID;
    if (memory != MACH_PORT_NULL) {
        message->header.msgh_bits |= MACH_MSGH_BITS_COMPLEX;
        message->body.msgh_descriptor_count = 1;
        message->memory.name = memory;
        message->memory.disposition = MACH_MSG_TYPE_MOVE_SEND;
        message->memory.type = MACH_MSG_PORT_DESCRIPTOR;
    }
    memcpy(buffer->bytes + before, bytes, length);
    return message->header.msgh_size;
}

enum ws_send_result ws_port_send(mach_msg_header_t *header, mach_msg_size_t size)
{
    mach_msg_return_t result =
        mach_msg(header, MACH_SEND_MSG | MACH_SEND_TIMEOUT | MACH_SEND_NOTIFY, size, 0,
                 MACH_PORT_NULL, 0, MACH_PORT_NULL);
    if (result == MACH_MSG_SUCCESS)
        return WS_SEND_OK;
    // The low bits only say that a right could not be given back.
    return (result & ~MACH_MSG_MASK) == MACH_SEND_TIMED_OUT ? WS_SEND_FULL : WS_SEND_GONE;
}

static bool watch(mach_port_t port, mach_msg_id_t what, mach_port_t notify)
{
    mach_port_t previous = MACH_PORT_NULL;
    if (mach_port_request_notification(mach_task_self(), port, what, 0, notify,
                                       MACH_MSG_TYPE_MAKE_SEND_ONCE, &previous) != KERN_SUCCESS)
        return false;
    ws_port_release(previous);
    return true;
}

bool ws_port_watch_room(mach_port_t port, mach_port_t notify)
{
    return watch(port, MACH_NOTIFY_SEND_POSSIBLE, notify);
}

bool ws_port_watch_senders(mach_port_t port, mach_port_t notify)
{
    return watch(port, MACH_NOTIFY_NO_SENDERS, notify);
}

bool ws_port_is_queue(mach_port_t port)
{
    mach_port_type_t type = 0;
    mach_port_urefs_t rights = 0;
    natural_t object = IPC_OTYPE_NONE;
    mach_vm_address_t address = 0;
    // With the right to receive it is a port of ours; with two rights we had it before.
    return MACH_PORT_VALID(port) && mach_port_type(mach_task_self(), port, &type) == KERN_SUCCESS &&
           (type & MACH_PORT_TYPE_ALL_RIGHTS) == MACH_PORT_TYPE_SEND &&
           mach_port_get_refs(mach_task_self(), port, MACH_PORT_RIGHT_SEND, &rights) ==
               KERN_SUCCESS &&
           rights == 1 &&
           mach_port_kobject(mach_task_self(), port, &object, &address) == KERN_SUCCESS &&
           object == (natural_t)IPC_OTYPE_UNKNOWN;
}

void ws_port_release(mach_port_t port)
{
    if (MACH_PORT_VALID(port))
        mach_port_deallocate(mach_task_self(), port);
}

void ws_port_forget(mach_port_t port)
{
    if (!MACH_PORT_VALID(port))
        return;
    // With the request gone, a port that dies after this adds no reference. One that was dead
    // before is counted here with the reference of its notification, read or not.
    mach_port_urefs_t references = 0;
    watch(port, MACH_NOTIFY_SEND_POSSIBLE, MACH_PORT_NULL);
    if (mach_port_get_refs(mach_task_self(), port, MACH_PORT_RIGHT_DEAD_NAME, &references) ==
            KERN_SUCCESS &&
        references > 0)
        mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_DEAD_NAME,
                           -(mach_port_delta_t)references);
    else
        ws_port_release(port);
}

static mach_timebase_info_data_t timebase(void)
{
    static mach_timebase_info_data_t info; // the same whoever writes it
    if (info.denom == 0)
        mach_timebase_info(&info);
    return info;
}

uint64_t ws_port_now(void)
{
    mach_timebase_info_data_t info = timebase();
    return (uint64_t)((unsigned __int128)mach_absolute_time() * info.numer / info.denom);
}

// Rounded up, so that a timer never comes before its time.
uint64_t ws_port_ticks(uint64_t ns)
{
    mach_timebase_info_data_t info = timebase();
    return (uint64_t)(((unsigned __int128)ns * info.denom + info.numer - 1) / info.numer);
}
