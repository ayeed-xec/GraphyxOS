/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room forward of the few libplatform private macros the Libc
 * collections sources include. The tree ships no os/base_private.h and the
 * collections code uses none of its assertions; the branch hints below are
 * our own definitions.
 */

#ifndef __OS_BASE_PRIVATE__
#define __OS_BASE_PRIVATE__

#ifndef os_likely
#define os_likely(x) __builtin_expect(!!(x), 1)
#endif
#ifndef os_unlikely
#define os_unlikely(x) __builtin_expect(!!(x), 0)
#endif

#endif
