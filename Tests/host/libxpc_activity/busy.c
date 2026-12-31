/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Stands for the library's transaction.c, which has a suite of its own: only the count. */

#include "transaction.h"

#include "busy.h"

#include <xpc/transaction.h>

static int count;

int busy(void)
{
    return __atomic_load_n(&count, __ATOMIC_ACQUIRE);
}

void xpc_transaction_begin(void)
{
    __atomic_add_fetch(&count, 1, __ATOMIC_ACQ_REL);
}

void xpc_transaction_end(void)
{
    if (__atomic_fetch_sub(&count, 1, __ATOMIC_ACQ_REL) <= 0) {
        abort();
    }
}

void xpc_transaction_start(void) {}

void xpc_transaction_fork_child(void)
{
    __atomic_store_n(&count, 0, __ATOMIC_RELEASE);
}

mach_msg_return_t xpc_transaction_receive(mach_msg_header_t *header, mach_msg_option_t options,
                                          mach_msg_size_t size, mach_port_t port,
                                          mach_msg_timeout_t timeout, bool *held)
{
    *held = false;
    return mach_msg(header, options, 0, size, port, timeout, MACH_PORT_NULL);
}

void xpc_message_hold(xpc_object_t message)
{
    __atomic_store_n(&xpc_message_begin, xpc_transaction_begin, __ATOMIC_RELEASE);
    __atomic_store_n(&xpc_message_end, xpc_transaction_end, __ATOMIC_RELEASE);
    xpc_transaction_begin();
    ((struct _xpc_object_s *)message)->message_flags |= XPC_MESSAGE_HELD;
}
