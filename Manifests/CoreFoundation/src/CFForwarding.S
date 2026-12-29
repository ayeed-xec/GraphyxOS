/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Where a message goes that no method answers. libobjc jumps here with the registers of
 * the call. They are kept while ___forwarding___ (NSObject.m) finds another receiver, and
 * the message then goes to that one as the caller sent it. A nil receiver answers 0.
 */

	.text

#if defined(__arm64__)

	.private_extern __CF_forwarding_prep_0
	.globl	__CF_forwarding_prep_0
	.p2align 2
__CF_forwarding_prep_0:
	.cfi_startproc
	stp	x29, x30, [sp, #-16]!
	mov	x29, sp
	.cfi_def_cfa w29, 16
	.cfi_offset w30, -8
	.cfi_offset w29, -16
	sub	sp, sp, #208
	stp	q0, q1, [sp]
	stp	q2, q3, [sp, #32]
	stp	q4, q5, [sp, #64]
	stp	q6, q7, [sp, #96]
	stp	x0, x1, [sp, #128]
	stp	x2, x3, [sp, #144]
	stp	x4, x5, [sp, #160]
	stp	x6, x7, [sp, #176]
	str	x8, [sp, #192]
	bl	____forwarding___
	ldp	q0, q1, [sp]
	ldp	q2, q3, [sp, #32]
	ldp	q4, q5, [sp, #64]
	ldp	q6, q7, [sp, #96]
	ldr	x1, [sp, #136]
	ldp	x2, x3, [sp, #144]
	ldp	x4, x5, [sp, #160]
	ldp	x6, x7, [sp, #176]
	ldr	x8, [sp, #192]
	mov	sp, x29
	ldp	x29, x30, [sp], #16
	b	_objc_msgSend
	.cfi_endproc

#elif defined(__x86_64__)

/* The receiver and the selector are the first two arguments, or the second and third when
 * the first is the address of a structure to return. %rax has the number of vector
 * registers of a call with variable arguments. */
.macro FORWARD name, receiver, selector, send
	.private_extern \name
	.globl	\name
	.p2align 4
\name:
	.cfi_startproc
	pushq	%rbp
	.cfi_def_cfa_offset 16
	.cfi_offset %rbp, -16
	movq	%rsp, %rbp
	.cfi_def_cfa_register %rbp
	subq	$192, %rsp
	movaps	%xmm0, (%rsp)
	movaps	%xmm1, 16(%rsp)
	movaps	%xmm2, 32(%rsp)
	movaps	%xmm3, 48(%rsp)
	movaps	%xmm4, 64(%rsp)
	movaps	%xmm5, 80(%rsp)
	movaps	%xmm6, 96(%rsp)
	movaps	%xmm7, 112(%rsp)
	movq	%rdi, 128(%rsp)
	movq	%rsi, 136(%rsp)
	movq	%rdx, 144(%rsp)
	movq	%rcx, 152(%rsp)
	movq	%r8, 160(%rsp)
	movq	%r9, 168(%rsp)
	movq	%rax, 176(%rsp)
	movq	\receiver(%rsp), %rdi
	movq	\selector(%rsp), %rsi
	callq	____forwarding___
	movq	%rax, \receiver(%rsp)
	movaps	(%rsp), %xmm0
	movaps	16(%rsp), %xmm1
	movaps	32(%rsp), %xmm2
	movaps	48(%rsp), %xmm3
	movaps	64(%rsp), %xmm4
	movaps	80(%rsp), %xmm5
	movaps	96(%rsp), %xmm6
	movaps	112(%rsp), %xmm7
	movq	128(%rsp), %rdi
	movq	136(%rsp), %rsi
	movq	144(%rsp), %rdx
	movq	152(%rsp), %rcx
	movq	160(%rsp), %r8
	movq	168(%rsp), %r9
	movq	176(%rsp), %rax
	movq	%rbp, %rsp
	popq	%rbp
	jmp	\send
	.cfi_endproc
.endmacro

	FORWARD __CF_forwarding_prep_0, 128, 136, _objc_msgSend
	FORWARD __CF_forwarding_prep_1, 136, 144, _objc_msgSend_stret

#else
#error no message forwarding for this architecture
#endif

	.subsections_via_symbols
