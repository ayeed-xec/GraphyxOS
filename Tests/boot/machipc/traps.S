/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The Mach traps machipc.c makes, by their numbers in osfmk/kern/syscall_sw.c.
 * On x86_64 the class (1, Mach) is in the high byte; the fourth argument moves to
 * r10, and arguments after the sixth stay where the C call put them.
 */

	.macro mach_trap name, number
	.globl \name
\name:
	movq	%rcx, %r10
	movl	$(0x1000000 + \number), %eax
	syscall
	ret
	.endm

	mach_trap _port_allocate, 16
	mach_trap _port_deallocate, 18
	mach_trap _port_mod_refs, 19
	mach_trap _port_insert_right, 21
	mach_trap _port_construct, 24
	mach_trap _task_self, 28
	mach_trap _message_trap, 47
	mach_trap _port_request_notification, 77
