// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The entry point, in assembler: forge links executables with -e __start.

    .text
    .globl __start
#if defined(__x86_64__)
__start:
    call _fixture_main
    ud2
#elif defined(__aarch64__)
    .p2align 2
__start:
    bl _fixture_main
    brk #1
#else
#error "toolchain fixture: no entry code for this architecture"
#endif
