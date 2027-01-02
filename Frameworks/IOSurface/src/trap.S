/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The trap is IOKit.framework's to call, so libsyscall has no function for it. */
#include <mach/machine/syscall_sw.h>

.private_extern _iokit_user_client_trap
kernel_trap(iokit_user_client_trap, -100, 8)
