// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef TRANSACTION_H
#define TRANSACTION_H

#include "internal.h"

/*
 * Ours: xpcproxy sets it to "<pid>:<flags>:<seconds>", three decimal numbers: the process it is
 * for, PROC_DIRTY_* for proc_track_dirty(), and after how many seconds without a transaction
 * the process ends (0: never). The pid keeps the children of a job out of it.
 */
#define XPC_TRANSACTIONS_VARIABLE "XPC_TRANSACTIONS"

/* From the library's initializer, before the program can begin a transaction. */
void xpc_transaction_start(void);
/* From the fork hook, in the child: it has no transactions and is not tracked. */
void xpc_transaction_fork_child(void);

/*
 * Receives from a service's port like mach_msg(). The message stays in the port until the
 * process counts as busy, so one that comes while the process ends is left for the next.
 * With *held the caller owes an xpc_transaction_end().
 */
mach_msg_return_t xpc_transaction_receive(mach_msg_header_t *header, mach_msg_option_t options,
                                          mach_msg_size_t size, mach_port_t port,
                                          mach_msg_timeout_t timeout, bool *held);

/* In message_flags, above those of the wire: the dictionary has a transaction. */
#define XPC_MESSAGE_HELD 0x10000u

/* Begins one for a message that was received. */
void xpc_message_hold(xpc_object_t message);
/* Ends the one it has, if any. In object.c. */
void xpc_message_let_go(struct _xpc_object_s *message);
/*
 * Begin and end one; set before the first message has a transaction. Pointers, so that object.c
 * and container.c link without connections and what they need.
 */
extern void (*xpc_message_begin)(void);
extern void (*xpc_message_end)(void);

#endif
