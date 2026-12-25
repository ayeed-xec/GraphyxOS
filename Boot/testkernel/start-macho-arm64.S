// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Entry of the arm64 Mach-O test kernel: the PC from LC_UNIXTHREAD, with the
// MMU off and x0 = boot_args PA, the state XNU's arm64 start.s is entered in.
// The loader placed the image at its physical address, so the PC-relative
// adrp/add pairs below resolve to that copy while the MMU is off.
	.section __TEXT,__text,regular,pure_instructions
	.globl _start
_start:
	mov	x29, #0
	mov	x30, #0
	adrp	x16, _stack_top@PAGE
	add	x16, x16, _stack_top@PAGEOFF
	mov	sp, x16
	bl	_kmain
.Lhalt:
	wfe
	b	.Lhalt

	.zerofill __DATA,__bss,_stack_top,0x10000,4
