// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Transactions: a process says when it is busy, so that the system ends it only when it is not
 * (Docs/spec/launchd.md, "Transactions"). <xpc/xpc.h> includes this.
 *
 * There is one count for the process. While it is above zero the process is busy. The library
 * counts a message from the time it is received: one that expects no answer until its last
 * reference is released, one that got a reply object until that is sent or released.
 */

#ifndef XPC_TRANSACTION_H
#define XPC_TRANSACTION_H

#include <xpc/base.h>

XPC_BEGIN_DECLS

/*
 * When this returns, the system does not end the process before the matching
 * xpc_transaction_end(). In a clean process that it is ending already, this waits for the end.
 */
XPC_EXPORT void xpc_transaction_begin(void);
/* May not return: a process that was asked to end meanwhile ends with its last transaction. */
XPC_EXPORT void xpc_transaction_end(void);

/*
 * Not public on macOS. Ends the process with status 0 as soon as it has no transaction, which
 * can be now. Works without launchd too.
 */
XPC_EXPORT void xpc_transaction_exit_clean(void);

XPC_END_DECLS

#endif
