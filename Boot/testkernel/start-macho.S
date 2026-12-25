// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Entry of the x86_64 Mach-O test kernel, in the state XNU's start.s is
// entered in (S04): 32-bit protected mode, paging off, %eax = boot_args.
// ld64.lld links the image at 0 and Boot/mkkernel moves it to KERNEL_IMAGE_BASE,
// so a 32-bit absolute reference here holds the symbol's offset in the image,
// and IMAGE_PA turns it into the physical address the loader copied it to.
	.set	STACK_SIZE, 0x10000
	.set	KERNEL_LINK_BASE, 0xffffff8000000000
	.set	SEL_CODE64, 0x08
	.set	SEL_DATA, 0x10

	.text
	.code32
	.globl	_start
_start:
	cli
	movl	%eax, %edi

	// Keep the state the loader entered in for kmain to check (S04: paging
	// off, EFER.LME, CR4.PAE and CR4.PCIDE clear, flat data selectors in
	// the loader's GDT); the code below changes all of it.
	movw	%ds, _entry_ds + IMAGE_PA
	movw	%es, _entry_es + IMAGE_PA
	movw	%fs, _entry_fs + IMAGE_PA
	movw	%gs, _entry_gs + IMAGE_PA
	movw	%ss, _entry_ss + IMAGE_PA
	sgdt	_entry_gdtr + IMAGE_PA
	movl	%cr0, %eax
	movl	%eax, _entry_cr0 + IMAGE_PA
	movl	%cr4, %eax
	movl	%eax, _entry_cr4 + IMAGE_PA
	movl	$0xc0000080, %ecx
	rdmsr
	movl	%eax, _entry_efer + IMAGE_PA

	movl	$(gdt + IMAGE_PA), %eax
	movl	%eax, gdtr + 2 + IMAGE_PA
	lgdt	gdtr + IMAGE_PA

	// The low 4 GiB, where the loader puts the kernel and boot_args, are
	// mapped twice: at 0 for the instructions that turn paging on and for
	// boot_args, and at KERNEL_LINK_BASE, where the kernel runs.
	movl	$(boot_pdpt + IMAGE_PA + 3), %eax
	movl	%eax, boot_pml4 + IMAGE_PA
	movl	%eax, boot_pml4 + 511 * 8 + IMAGE_PA
	movl	$(boot_pd + IMAGE_PA + 3), %eax
	movl	$(boot_pdpt + IMAGE_PA), %ebx
	movl	$4, %ecx
1:
	movl	%eax, (%ebx)
	addl	$0x1000, %eax
	addl	$8, %ebx
	loop	1b

	movl	$(boot_pml4 + IMAGE_PA), %eax
	movl	%eax, %cr3

	movl	%cr4, %eax
	orl	$0x20, %eax
	movl	%eax, %cr4

	movl	$0xc0000080, %ecx
	rdmsr
	orl	$0x100, %eax
	wrmsr

	movl	%cr0, %eax
	orl	$0x80010000, %eax
	movl	%eax, %cr0

	ljmp	$SEL_CODE64, $(.Llong + IMAGE_PA)

	.code64
.Llong:
	// The upper halves of the registers are undefined after the mode switch.
	movl	%edi, %edi
	movl	$SEL_DATA, %eax
	movl	%eax, %ds
	movl	%eax, %es
	movl	%eax, %ss
	leaq	.Lhigh(%rip), %rax
	movabsq	$KERNEL_LINK_BASE, %rcx
	addq	%rcx, %rax
	jmp	*%rax
.Lhigh:
	leaq	stack_top+STACK_SIZE(%rip), %rsp
	call	_kmain
1:
	cli
	hlt
	jmp	1b

	.data
	.p2align 2
	.globl	_entry_cr0
	.globl	_entry_cr4
	.globl	_entry_efer
	.private_extern	_entry_cr0
	.private_extern	_entry_cr4
	.private_extern	_entry_efer
_entry_cr0:
	.long	0
_entry_cr4:
	.long	0
_entry_efer:
	.long	0

	.globl	_entry_ds
	.globl	_entry_es
	.globl	_entry_fs
	.globl	_entry_gs
	.globl	_entry_ss
	.globl	_entry_gdtr
	.private_extern	_entry_ds
	.private_extern	_entry_es
	.private_extern	_entry_fs
	.private_extern	_entry_gs
	.private_extern	_entry_ss
	.private_extern	_entry_gdtr
_entry_ds:
	.short	0
_entry_es:
	.short	0
_entry_fs:
	.short	0
_entry_gs:
	.short	0
_entry_ss:
	.short	0
	// sgdt in 32-bit mode stores a 16-bit limit and a 32-bit base.
_entry_gdtr:
	.short	0
	.long	0

	.p2align 3
gdt:
	.quad	0
	.quad	0x00af9b000000ffff
	.quad	0x00cf93000000ffff
gdt_end:
gdtr:
	.short	gdt_end - gdt - 1
	.quad	0

	.p2align 12
boot_pml4:
	.space	4096
boot_pdpt:
	.space	4096
boot_pd:
	i = 0
	.rept	4 * 512
	.quad	i * 0x200000 + 0x83
	i = i + 1
	.endr

	.zerofill __DATA,__stack,stack_top,STACK_SIZE,3
