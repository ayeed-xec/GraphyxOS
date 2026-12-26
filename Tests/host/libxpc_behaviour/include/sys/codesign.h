/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef SYS_CODESIGN_H
#define SYS_CODESIGN_H

#include <sys/types.h>

#define CS_OPS_ENTITLEMENTS_BLOB 7

int csops(pid_t pid, unsigned int operation, void *address, size_t size);

#endif
