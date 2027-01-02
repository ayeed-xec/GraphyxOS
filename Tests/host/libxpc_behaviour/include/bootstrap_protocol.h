/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What mig makes of Libraries/libxpc/src/bootstrap_protocol.defs for a client.
 * launchd.c answers the calls itself. */

#ifndef BOOTSTRAP_PROTOCOL_H
#define BOOTSTRAP_PROTOCOL_H

#include <bootstrap_protocol_types.h>
#include <mach/mach.h>

kern_return_t bootstrap_send_check_in(mach_port_t bootstrap, mach_port_t *service,
                                      service_name_t name, uint64_t flags);
kern_return_t bootstrap_send_register(mach_port_t bootstrap, mach_port_t service,
                                      service_name_t name, uint64_t flags);
kern_return_t bootstrap_send_look_up(mach_port_t bootstrap, mach_port_t *service,
                                     service_name_t name, int target, uint64_t flags);
kern_return_t bootstrap_send_parent(mach_port_t bootstrap, mach_port_t *parent);
kern_return_t bootstrap_send_swap_integer(mach_port_t bootstrap, int in_key, int out_key,
                                          int64_t in_value, int64_t *out_value);
kern_return_t bootstrap_send_switch_session(mach_port_t bootstrap, mach_port_t *session,
                                            service_name_t name);
kern_return_t bootstrap_send_look_up_bundle(mach_port_t bootstrap, mach_port_t *service,
                                            service_name_t name, bundle_path_t path);
kern_return_t bootstrap_send_activate_socket(mach_port_t bootstrap, service_name_t name,
                                             socket_ports_t sockets,
                                             mach_msg_type_number_t *socketsCnt);

#endif
