/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What system_version.c needs of <sys/sysctl.h>, which the build host may not have;
 * version.c has the function. */

#ifndef SYSCTL_H
#define SYSCTL_H

#include <stddef.h>

int sysctlbyname(const char *name, void *old, size_t *old_size, void *new, size_t new_size);

#endif
