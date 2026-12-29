/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef HOST_MACH_TASK_SPECIAL_PORTS_H
#define HOST_MACH_TASK_SPECIAL_PORTS_H

#include <mach/mach.h>

#define TASK_BOOTSTRAP_PORT 4

kern_return_t task_get_special_port(mach_port_t task, int which, mach_port_t *port);

#endif
