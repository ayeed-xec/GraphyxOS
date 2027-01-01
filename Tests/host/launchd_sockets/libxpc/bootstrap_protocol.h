/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What mig makes of the routine activate_socket of bootstrap_protocol.defs. */

#ifndef LAUNCHD_SOCKETS_BOOTSTRAP_PROTOCOL_H
#define LAUNCHD_SOCKETS_BOOTSTRAP_PROTOCOL_H

#include <bootstrap_protocol_types.h>
#include <mach/mach.h>

kern_return_t bootstrap_send_activate_socket(mach_port_t bootstrap, service_name_t name,
                                             socket_ports_t sockets,
                                             mach_msg_type_number_t *socketsCnt);

#endif
