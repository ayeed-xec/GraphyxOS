/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LAUNCHD_MACH_STUB_SYS_FILEPORT_H
#define LAUNCHD_MACH_STUB_SYS_FILEPORT_H

#include <mach/mach.h>

typedef mach_port_t fileport_t;
#define FILEPORT_NULL ((fileport_t)0)

int fileport_makeport(int fd, fileport_t *port);

#endif
