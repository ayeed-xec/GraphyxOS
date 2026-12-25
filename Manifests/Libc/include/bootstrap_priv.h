/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <bootstrap_priv.h>: the error codes, lookup flags and description
 * routine of liblaunch's bootstrap server, as printed by macOS
 * bootstrap_strerror(3). The lookup flag bits match the published liblaunch
 * bootstrap_priv.h (Apple's Apache-2.0 launchd source).
 */

#ifndef _BOOTSTRAP_PRIV_H_
#define _BOOTSTRAP_PRIV_H_

#include <mach/mach_types.h>
#include <servers/bootstrap.h>
#include <sys/cdefs.h>

#define BOOTSTRAP_PER_PID_SERVICE (1 << 0)
#define BOOTSTRAP_ALLOW_LOOKUP (1 << 1)
#define BOOTSTRAP_DENY_JOB_CREATION (1 << 2)
#define BOOTSTRAP_PRIVILEGED_SERVER (1 << 3)
#define BOOTSTRAP_FORCE_LOCAL (1 << 4)

#define BOOTSTRAP_NOT_PRIVILEGED 1100
#define BOOTSTRAP_UNKNOWN_SERVICE 1101
#define BOOTSTRAP_SERVICE_ACTIVE 1102
#define BOOTSTRAP_BAD_COUNT 1103
#define BOOTSTRAP_NO_MEMORY 1104
#define BOOTSTRAP_NO_CHILDREN 1105

__BEGIN_DECLS

char *bootstrap_strerror(kern_return_t);
kern_return_t bootstrap_register2(mach_port_t bp, name_t service_name, mach_port_t sp,
                                  uint64_t flags);

__END_DECLS

#endif /* _BOOTSTRAP_PRIV_H_ */
