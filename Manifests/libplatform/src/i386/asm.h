/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What xnu's bzero.s and bcopy.s take from the kernel's own <i386/asm.h>, for memory.s. */

#ifndef I386_ASM_H
#define I386_ASM_H

#define EXT(x) _##x
#define Entry(x)                                                                                   \
    .globl _##x;                                                                                   \
    .p2align 4, 0x90;                                                                              \
    _##x:
#define ENTRY(x) Entry(x)
#define ENTRY2(x, y)                                                                               \
    .globl _##x;                                                                                   \
    .globl _##y;                                                                                   \
    .p2align 4, 0x90;                                                                              \
    _##x : _##y:

#endif
