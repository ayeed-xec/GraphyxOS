/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * memset, bzero, memcpy and memmove, from xnu's assembly for this architecture (ADR-274).
 * The files define the public names. libplatform's own names for them, which the rest of
 * libSystem calls, are here; what else the files define stays inside the library.
 */

	.globl	__platform_memset
	.globl	__platform_bzero
	.globl	__platform_memmove
	.set	__platform_memset, _memset
	.set	__platform_bzero, _bzero
	.set	__platform_memmove, _memmove

	.private_extern _secure_memset
	.private_extern _bcopy

/* The macros that the files take from the kernel's own headers. */
#if defined(__arm64__)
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

.macro PUSH_FRAME
	stp	x29, x30, [sp, #-16]!
	mov	x29, sp
.endmacro

.macro POP_FRAME
	mov	sp, x29
	ldp	x29, x30, [sp], #16
.endmacro

	.private_extern _ovbcopy
#include "xnu/arm64/bzero.h"
#include "xnu/arm64/bcopy.h"
#elif defined(__x86_64__)
	.private_extern _memset_word
	.private_extern _blkclr
	.private_extern _bcopy_no_overwrite
#include "xnu/x86_64/bzero.h"
#include "xnu/x86_64/bcopy.h"
#else
#error no memory functions for this architecture
#endif
