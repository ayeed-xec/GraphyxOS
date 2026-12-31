/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What launch.c needs of Darwin's header. */

#ifndef LAUNCHD_SOCKETS_SYS_FILEPORT_H
#define LAUNCHD_SOCKETS_SYS_FILEPORT_H

#include <mach/mach.h>

typedef mach_port_t fileport_t;

int fileport_makefd(fileport_t port);

#endif
