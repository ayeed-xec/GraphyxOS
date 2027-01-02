// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef MACH_DEBUG_IPC_INFO_H
#define MACH_DEBUG_IPC_INFO_H

// Of the kernel's list, those that the tests give.
#define IPC_OTYPE_NONE 0u
#define IPC_OTYPE_TASK_CONTROL 2u
#define IPC_OTYPE_TIMER 8u
#define IPC_OTYPE_CLOCK 25u
#define IPC_OTYPE_IOKIT_IDENT 27u
#define IPC_OTYPE_NAMED_ENTRY 28u
#define IPC_OTYPE_UNKNOWN (~0u) // of a plain message queue

#endif
