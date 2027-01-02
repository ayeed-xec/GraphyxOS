/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef _bootstrap_protocol_types_
#define _bootstrap_protocol_types_

typedef char service_name_t[128];
typedef char bundle_path_t[1024];
#define SOCKET_PORTS_MAX 64
typedef unsigned int socket_ports_t[SOCKET_PORTS_MAX];

#endif
