<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# architecture/arm/asm_help.h

`<architecture/arm/asm_help.h>` gives assembly sources for arm64 a few macros for
function entry points and stack frames. In the macOS SDK it is installed into
`usr/include` by Apple's `architecture` project, which is not published; xnu's
`EXTERNAL_HEADERS/architecture/arm` holds only its Makefile. This spec covers the
header `Libraries/architecture` installs as `usr/include/architecture/arm/asm_help.h`.

## Sources

| Id | Source |
|---|---|
| S1 | The trees pinned in `VENDORS`, searched on 2026-12-17 with `grep -rln 'architecture/arm/asm_help.h'` over `Libraries`, `Frameworks` and `Kernel/xnu`: only libplatform's `src/setjmp/arm64/setjmp.s` and `src/setjmp/arm/*.s` include it, and libplatform's arm64 assembly uses `ENTRY_POINT`, `CALL_EXTERNAL`, `PUSH_FRAME`, `POP_FRAME`, `ARM64_STACK_PROLOG` and `ARM64_STACK_EPILOG` |
| S2 | The Arm A64 instruction set and the AAPCS64 frame record: `fp` (x29) and `lr` (x30) are pushed as a pair, and `fp` then points at it |
| S3 | Pointer authentication on arm64e: `pacibsp` signs `lr` with the B key and `sp`, `retab` authenticates and returns; clang reports it as `__has_feature(ptrauth_returns)` |

## What it defines

| Macro | Expands to | Why |
|---|---|---|
| `ENTRY_POINT(name)` | `.globl name`, `.p2align 2`, `name:` | S1: used as a statement before each function body; A64 instructions are 4 bytes (S2) |
| `CALL_EXTERNAL(name)` | `bl name` | S1: calls a function in another image; the linker routes `bl` through a stub when the symbol is in a dylib |
| `ARM64_STACK_PROLOG` | `pacibsp` when `__has_feature(ptrauth_returns)`, else nothing | S1, S3: first statement of a function that pushes `lr` |
| `ARM64_STACK_EPILOG` | `retab` when `__has_feature(ptrauth_returns)`, else `ret` | S1, S3: ends such a function and returns |
| `PUSH_FRAME` | `stp fp, lr, [sp, #-16]!` then `mov fp, sp` | S2 |
| `POP_FRAME` | `mov sp, fp` then `ldp fp, lr, [sp], #16` | S2: undoes `PUSH_FRAME` |

The statements are separated with `%%`, the statement separator of LLVM's Darwin
AArch64 assembler, so each macro is one line for the C preprocessor. Every name is
guarded with `#ifndef` so a source that defines one first keeps its own.

The header is empty unless `__arm64__` or `__arm__` is defined, and empty for C:
it is only for `.s` files run through the preprocessor (`__ASSEMBLER__`).
32-bit arm is not a GRAPHYX target and gets no macros.

## Test

`forge build -t arm64-graphyx libplatform` assembles libplatform's arm64 `.s` files
with it.
