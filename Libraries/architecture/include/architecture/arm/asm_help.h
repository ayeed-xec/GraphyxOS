/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The GRAPHYX Authors
 *
 * Entry-point and stack-frame macros for arm64 assembly, written from
 * Docs/spec/architecture-arm-asm_help.md.
 */

#ifndef _ARCHITECTURE_ARM_ASM_HELP_H_
#define _ARCHITECTURE_ARM_ASM_HELP_H_

#if defined(__ASSEMBLER__) && defined(__arm64__)

/* Assembly statements separated with %%; clang-format would reflow them. */
/* clang-format off */

#ifndef ENTRY_POINT
#define ENTRY_POINT(name) \
	.globl name %% \
	.p2align 2 %% \
name:
#endif

#ifndef CALL_EXTERNAL
#define CALL_EXTERNAL(name) bl name
#endif

#ifndef ARM64_STACK_PROLOG
#if __has_feature(ptrauth_returns)
#define ARM64_STACK_PROLOG pacibsp
#else
#define ARM64_STACK_PROLOG
#endif
#endif

#ifndef ARM64_STACK_EPILOG
#if __has_feature(ptrauth_returns)
#define ARM64_STACK_EPILOG retab
#else
#define ARM64_STACK_EPILOG ret
#endif
#endif

#ifndef PUSH_FRAME
#define PUSH_FRAME \
	stp fp, lr, [sp, #-16]! %% \
	mov fp, sp
#endif

#ifndef POP_FRAME
#define POP_FRAME \
	mov sp, fp %% \
	ldp fp, lr, [sp], #16
#endif

/* clang-format on */

#endif /* __ASSEMBLER__ && __arm64__ */

#endif /* _ARCHITECTURE_ARM_ASM_HELP_H_ */
