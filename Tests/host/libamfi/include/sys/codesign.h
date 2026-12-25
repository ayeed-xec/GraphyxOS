/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/* Host stand-in for <sys/codesign.h>: only the constants libamfi uses. */
#ifndef _TEST_SYS_CODESIGN_H_
#define _TEST_SYS_CODESIGN_H_
#include <stddef.h>
#include <sys/types.h>
#define CS_OPS_STATUS 0
#define CS_RESTRICT 0x00000800
int csops(pid_t pid, unsigned int ops, void *useraddr, size_t usersize);
#endif
