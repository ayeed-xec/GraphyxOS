/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What xnu's bzero.s and bcopy.s take from the kernel's own <arm64/asm.h>, for memory.s. */

#ifndef ASM_H
#define ASM_H

.macro ARM64_PROLOG
    .endmacro

    .macro ARM64_STACK_PROLOG
#if __has_feature(ptrauth_returns)
        pacibsp
#endif
    .endmacro

    /* The operand names the function, for the reader. */
    .macro ARM64_STACK_EPILOG function
#if __has_feature(ptrauth_returns)
        retab
#else
        ret
#endif
    .endmacro

    .macro PUSH_FRAME stp x29,
    x30, [ sp, # - 16 ] !mov x29,
    sp.endmacro

        .macro POP_FRAME mov sp,
    x29 ldp x29, x30, [sp], #16 .endmacro

#endif
