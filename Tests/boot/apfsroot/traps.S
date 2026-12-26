/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * long trap(long number, long a, long b, long c, long d, long e, long f)
 *
 * Any BSD system call, by the convention Tests/boot/t0/start.S describes: the
 * result, or the errno value negated.
 */

#if defined(__x86_64__)

	.globl _trap
_trap:
	leaq	0x2000000(%rdi), %rax
	movq	%rsi, %rdi
	movq	%rdx, %rsi
	movq	%rcx, %rdx
	movq	%r8, %r10
	movq	%r9, %r8
	movq	8(%rsp), %r9
	syscall
	jnc	1f
	negq	%rax
1:
	ret

#elif defined(__arm64__)

	.p2align 2
	.globl _trap
_trap:
	mov	x16, x0
	mov	x0, x1
	mov	x1, x2
	mov	x2, x3
	mov	x3, x4
	mov	x4, x5
	mov	x5, x6
	svc	#0x80
	b.cc	1f
	neg	x0, x0
1:
	ret

#endif
