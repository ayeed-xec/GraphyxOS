// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// What a processor runs when the loader tests it (ADR-572, cpu-arm64.c), copied
// to a page of its own. PSCI enters it with the MMU and the caches off, interrupts
// masked and the address of its struct mailbox in x0. It has no stack.
	.section .rdata,"dr"
	.p2align 2
	.globl	cpu_stub
	.globl	cpu_stub_end
cpu_stub:
	ldr	x9, [x0, #8]		// use_smc, before level says it is done
	mrs	x1, CurrentEL
	str	x1, [x0]
	dsb	sy			// written before the processor is off
	movz	w0, #0x8400, lsl #16	// PSCI CPU_OFF
	movk	w0, #0x0002
	cbnz	x9, 1f
	hvc	#0
	b	2f
1:	smc	#0
2:	wfi				// CPU_OFF returns only when it is refused
	b	2b
cpu_stub_end:
