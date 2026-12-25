// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// S04: enter the kernel at EL1 with the MMU and caches off, x0 = boot_args PA.
// The caller (Boot/loader/main.c, arm64_flush) has already cleaned the data
// cache to the point of coherency over every loaded range and invalidated the
// I-cache, so nothing here touches memory.
//
// When the firmware runs at EL2 (QEMU virt with virtualization=on), the eret
// below is the whole hand-off to EL1, so every register EL1 depends on is set
// here, to a value the Arm ARM for ARMv8.0 gives, rather than inherited from
// firmware. Exceptions stay masked throughout (DAIF set here, and DAIF masked
// in the SPSR), so no interrupt can arrive in the middle of the sequence.
	.text
	.globl	macho_handoff
	.globl	elf_handoff
macho_handoff:
elf_handoff:
	mov	x3, x0			// x3 = entry PA
	mov	x0, x1			// x0 = boot_args PA
	msr	daifset, #0xf

	// Firmware may run us at EL2; the kernel starts at EL1.
	mrs	x9, CurrentEL
	cmp	x9, #(2 << 2)
	b.ne	2f

	// HCR_EL2: write the whole register, never an OR into the firmware's
	// value. RW (bit 31) = 1: EL1 is AArch64. Every other field is zero:
	// E2H (bit 34) = 0 and TGE (bit 27) = 0, so the eret lands in a plain
	// non-VHE EL1 and the *_EL1 registers below are the real EL1 ones (with
	// either set, an OR keeps VHE on and the eret does not reach a plain
	// EL1); VM (bit 0) = 0 leaves stage 2 off; IMO (4), FMO (3) and AMO (5)
	// = 0 route physical IRQ, FIQ and SError to EL1; TWI (13), TWE (14),
	// TSC (19) and the TID0-3 traps are off, so EL1 touches no trapped
	// register before the kernel installs its own handlers.
	mov	x10, #0x80000000
	msr	hcr_el2, x10
	isb				// the non-VHE view of *_EL1 starts here

	// SCTLR_EL1 has no known value before the eret: firmware was at EL2, so
	// it never wrote one, and a set M bit faults on the first instruction
	// EL1 fetches. Write the RES1-only value: bits 11 (EOS), 20 (TSCXT),
	// 22 (EIS), 23 (SPAN), 28 (nTLSMD) and 29 (LSMAOE) are RES1 in ARMv8.0.
	// M (0), A (1), C (2), SA (3) and I (12) stay clear: MMU and caches off,
	// no alignment checking.
	mov	x10, #0x30d00000
	movk	x10, #0x0800
	msr	sctlr_el1, x10
	isb

	// CNTHCTL_EL2: EL1PCTEN (bit 0) lets EL1 read CNTPCT_EL0, EL1PCEN (bit 1)
	// lets EL1 use the physical timer, CNTPCT_EL0, CNTP_CTL_EL0, CNTP_CVAL_EL0
	// and CNTP_TVAL_EL0 without trapping to EL2. CNTVOFF_EL2 = 0 keeps the
	// virtual counter equal to the physical one, as XNU and Linux expect.
	mov	x10, #0x3
	msr	cnthctl_el2, x10
	msr	cntvoff_el2, xzr

	// CPTR_EL2: the RES1 bits (13:12 and 9:0) with TFP (bit 10) = 0, so EL1
	// FP/SIMD access is not trapped to EL2. That alone is not enough: the
	// trap decision also consults CPACR_EL1.FPEN (bits 21:20), which is set
	// to 0b11 in the common tail below, because it is also needed when the
	// firmware already runs at EL1.
	mov	x10, #0x33ff
	msr	cptr_el2, x10

	// SP_EL1: EL1h (SPSR 0x3c5 below) stacks on SP_EL1, and the first
	// instruction after the eret may use it before the kernel has a stack of
	// its own. Start it on the stack this code is running on, aligned down
	// to 16 bytes as the ABI requires.
	mov	x10, sp
	bic	x10, x10, #0xf
	msr	sp_el1, x10

	mov	x10, #0x3c5		// EL1h, DAIF masked
	msr	spsr_el2, x10
	adr	x10, 1f
	msr	elr_el2, x10
	isb
	eret
1:
2:
	// Reached at EL1, either from the eret above or directly from firmware at
	// EL1. Belt and braces for the second case: the SCTLR_EL1 write above
	// only happens on the EL2 path, so clear M (0), C (2) and I (12) here too.
	mrs	x10, sctlr_el1
	mov	x11, #0x1005		// M(0) | C(2) | I(12)
	bic	x10, x10, x11
	msr	sctlr_el1, x10

	// CPACR_EL1.FPEN = 0b11: FP/SIMD at EL0 and EL1 is not trapped. This is
	// the EL1-side half of the trap decision; QEMU's firmware happens to
	// leave FPEN set, but the loader must not depend on that.
	mov	x10, #0x300000
	msr	cpacr_el1, x10
	isb
	br	x3
