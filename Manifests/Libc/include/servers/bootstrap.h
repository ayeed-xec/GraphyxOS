/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <servers/bootstrap.h>: the launchd bootstrap server interface as
 * documented on macOS. The functions are exported by liblaunch, not built yet
 * (Docs/spec/libsystem_c-headers.md).
 */

#ifndef _SERVERS_BOOTSTRAP_H_
#define _SERVERS_BOOTSTRAP_H_

#include <mach/kern_return.h>
#include <mach/mach_types.h>
#include <mach/port.h>
#include <sys/cdefs.h>
#include <sys/types.h>

__BEGIN_DECLS

typedef char name_t[128];

extern mach_port_t bootstrap_port;

kern_return_t bootstrap_check_in(mach_port_t, const char *, mach_port_t *);
kern_return_t bootstrap_check_in2(mach_port_t, const char *, mach_port_t *, unsigned int *);
kern_return_t bootstrap_create_server(mach_port_t, const char *, uid_t, int, mach_port_t *);
kern_return_t bootstrap_look_up(mach_port_t, const char *, mach_port_t *);
kern_return_t bootstrap_look_up2(mach_port_t, const char *, mach_port_t *, uid_t, unsigned int);
kern_return_t bootstrap_register(mach_port_t, name_t, mach_port_t);
kern_return_t bootstrap_subset(mach_port_t, mach_port_t, mach_port_t *);
kern_return_t bootstrap_parent(mach_port_t, mach_port_t *);

__END_DECLS

#endif /* _SERVERS_BOOTSTRAP_H_ */
