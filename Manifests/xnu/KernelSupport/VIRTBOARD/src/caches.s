/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Forced data-cache cleans to the point of coherency for VIRTBOARD, declared in
 * osfmk/arm/pmap/pmap.h and called by osfmk/arm64/caches_asm.s
 * (CleanPoC_DcacheRegion_Force, with preemption disabled) and the classic
 * pmap (pmap_force_dcache_clean). Apple's board archive defines them; on an
 * Apple SoC "_nohid" skips an implementation-register dance that a generic
 * ARMv8 CPU does not have, so both entry points are the architectural loop:
 *
 *   void CleanPoC_DcacheRegion_Force_nopreempt(vm_offset_t va, size_t length)
 *   void CleanPoC_DcacheRegion_Force_nopreempt_nohid(vm_offset_t va, size_t length)
 *
 * Every line overlapping [va, va + length) is cleaned with DC CVAC, using the
 * smallest data-cache line size CTR_EL0.DminLine reports, between two DSBs.
 * Both are called indirectly as well as directly, so they start with BTI c.
 */

	.text
	.align 2
	.globl _CleanPoC_DcacheRegion_Force_nopreempt
	.globl _CleanPoC_DcacheRegion_Force_nopreempt_nohid
_CleanPoC_DcacheRegion_Force_nopreempt:
_CleanPoC_DcacheRegion_Force_nopreempt_nohid:
	bti	c
	dsb	sy
	cbz	x1, 2f
	mrs	x3, CTR_EL0
	ubfx	x3, x3, #16, #4		// DminLine: log2(words per line)
	mov	x4, #4
	lsl	x3, x4, x3		// line size in bytes
	sub	x4, x3, #1
	add	x1, x0, x1		// end
	bic	x0, x0, x4		// first line
1:
	dc	cvac, x0
	add	x0, x0, x3
	cmp	x0, x1
	b.lo	1b
2:
	dsb	sy
	ret
