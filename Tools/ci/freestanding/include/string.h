/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The declarations a kernel target sees instead of a hosted <string.h>.
 *
 * XNU resolves <string.h> to osfmk/libsa/string.h. That header cannot be used
 * by the standalone freestanding gate: it includes <sys/cdefs.h> and
 * <machine/trap.h> from the generated kernel sysroot. This file mirrors only
 * the libkern memory functions libcc_kext calls, so the gate can compile with
 * -nostdinc and no host header, and any other libc name the library starts to
 * use fails at compilation instead of leaking into the kernel archive.
 *
 * Keep this list in step with what Kernel/libcc_kext/src actually calls.
 */
#ifndef _CC_FREESTANDING_STRING_H
#define _CC_FREESTANDING_STRING_H

#include <stddef.h>

void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);

#endif /* _CC_FREESTANDING_STRING_H */
