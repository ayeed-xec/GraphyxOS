// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef MACH_MK_TIMER_H
#define MACH_MK_TIMER_H

#include <mach/mach.h>

#define MK_TIMER_CRITICAL 1
mach_port_name_t mk_timer_create(void);
kern_return_t mk_timer_destroy(mach_port_name_t name);
kern_return_t mk_timer_arm_leeway(mach_port_name_t name, uint64_t flags, uint64_t time,
                                  uint64_t leeway);

#endif
