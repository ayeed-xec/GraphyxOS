/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the programs of Tests/boot/smoke-codesign.sh share. */

#ifndef CS_H
#define CS_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* bsd/sys/codesign.h and osfmk/kern/cs_blobs.h: the system call and the flags
 * these programs ask about. */
#define CS_OPS_STATUS 0
#define CS_OPS_MARKINVALID 1
#define CS_VALID 0x00000001u
#define CS_GET_TASK_ALLOW 0x00000004u
#define CS_HARD 0x00000100u
#define CS_KILL 0x00000200u
#define CS_ENFORCEMENT 0x00001000u
#define CS_REQUIRE_LV 0x00002000u
#define CS_RUNTIME 0x00010000u
#define CS_PLATFORM_BINARY 0x04000000u
#define CS_SIGNED 0x20000000u

/* How helper.c answers. */
#define CS_ALLOWED 0
#define CS_BROKEN 2
#define CS_REFUSED 3
/* Asked to be traced and is still ended by a page or a validity it loses. */
#define CS_ENFORCED 4

/* The table of helper.c: the section and its pages. */
#define CS_TABLE_SEGMENT "__TEXT"
#define CS_TABLE_SECTION "__cs_table"
#define CS_TABLE_PAGES 8
#define CS_TABLE_PAGE 0x4000

int csops(pid_t pid, unsigned int ops, void *useraddr, size_t usersize);

#endif
