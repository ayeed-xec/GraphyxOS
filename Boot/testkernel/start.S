// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
	.section	.bss.stack,"aw",@nobits
	.align	16
stack_bottom:
	.space	0x10000
stack_top:

	.text
	.globl	_start
_start:
	xorl	%ebp, %ebp
	movq	$stack_top, %rsp
	call	kmain
.Lhalt:
	cli
	hlt
	jmp	.Lhalt
