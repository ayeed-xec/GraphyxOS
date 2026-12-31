/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <os/transaction_private.h>: transactions as objects, for the calls that Apple's
 * published sources make (libsystem_asl, Security). libxpc implements them.
 */

#ifndef __OS_TRANSACTION_PRIVATE__
#define __OS_TRANSACTION_PRIVATE__

#include <os/object.h>

__BEGIN_DECLS

OS_OBJECT_DECL_CLASS(os_transaction);

/*
 * The process is busy until the last reference is released, with os_release() or by ARC. The
 * description is copied and tells a reader what it is for.
 */
OS_EXPORT OS_OBJECT_RETURNS_RETAINED os_transaction_t
os_transaction_create(const char *description);

/* For free(); NULL without memory. */
OS_EXPORT char *
os_transaction_copy_description(os_transaction_t transaction);

__END_DECLS

#endif
