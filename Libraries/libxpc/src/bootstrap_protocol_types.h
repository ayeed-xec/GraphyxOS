// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef BOOTSTRAP_PROTOCOL_TYPES_H
#define BOOTSTRAP_PROTOCOL_TYPES_H

#include <mach/mach_types.h>

/* A service's name with its NUL (bootstrap_protocol.defs). */
typedef char service_name_t[128];

/* The absolute path of an XPC service's bundle with its NUL. */
typedef char bundle_path_t[1024];

/* The sockets of a job under one name, as fileports. */
#define SOCKET_PORTS_MAX 64
typedef mach_port_t socket_ports_t[SOCKET_PORTS_MAX];

#endif
