/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The T0 program's entry and system calls. A static Mach-O has no libSystem,
 * so _start takes the stack the kernel built (argc, argv, envp, apple) and
 * the calls T0 needs are spelled out per architecture, by the raw convention
 * of Docs/spec/syscall/trap.md: the BSD call number (with its class on
 * x86_64) in the register the kernel reads, and on return the carry flag set
 * when the call failed, with the errno value where the result would be. The
 * wrappers hand C a single value: the result, or the errno value negated.
 *
 * Numbers from bsd/kern/syscalls.master: exit 1, write 4, open 5.
 */

#if defined(__x86_64__)

	.globl _start
_start:
	movq	%rsp, %rdi
	andq	$-16, %rsp
	call	_t0_main
	movq	%rax, %rdi
	movl	$0x2000001, %eax
	syscall
	hlt

	.globl _t0_write
_t0_write:
	movl	$0x2000004, %eax
	syscall
	jnc	1f
	negq	%rax
1:
	ret

	.globl _t0_open
_t0_open:
	movl	$0x2000005, %eax
	syscall
	jnc	1f
	negq	%rax
1:
	ret

#elif defined(__arm64__)

	.p2align 2
	.globl _start
_start:
	mov	x0, sp
	bl	_t0_main
	mov	x16, #1
	svc	#0x80
	brk	#0

	.p2align 2
	.globl _t0_write
_t0_write:
	mov	x16, #4
	svc	#0x80
	b.cc	1f
	neg	x0, x0
1:
	ret

	.p2align 2
	.globl _t0_open
_t0_open:
	mov	x16, #5
	svc	#0x80
	b.cc	1f
	neg	x0, x0
1:
	ret

#endif
