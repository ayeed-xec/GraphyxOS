// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
	.text
	.globl	macho_handoff
	.globl	elf_handoff
macho_handoff:
elf_handoff:
	mv	t2, a0
	mv	a0, a1
	mv	a1, t2
	fence.i
	jalr	t2
