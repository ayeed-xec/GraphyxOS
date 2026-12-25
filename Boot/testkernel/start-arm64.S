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
	mov	x29, #0
	adrp	x16, stack_top
	add	x16, x16, :lo12:stack_top
	mov	sp, x16
	bl	kmain
.Lhalt:
	wfe
	b	.Lhalt
