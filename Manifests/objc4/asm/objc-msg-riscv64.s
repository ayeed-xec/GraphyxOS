/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * objc-msg-riscv64.s -- the riscv64 message-send substrate.
 *
 * This file is not derived from objc4: upstream has no riscv64 messenger.
 * It implements the same contract as objc4's arm64 and x86_64 substrates
 * against the GRAPHYX cache layout:
 *
 *   struct objc_class {
 *       uintptr_t isa;              // +0
 *       Class superclass;           // +8
 *       struct cache {              // +16
 *           bucket_t *buckets;      // +16
 *           uint32_t mask;          // +24
 *           uint16_t flags;         // +28
 *           uint16_t occupied;      // +30
 *       };
 *   };
 *   struct bucket { SEL sel; IMP imp; };   // sel +0, imp +8
 *
 * A bucket is empty when sel == 0; the IMP is stored raw (no pointer
 * diversity).  The C runtime must insert forward, cache_next(i, mask) ==
 * (i + 1) & mask, for this probe to be correct.  That is a riscv64 choice,
 * recorded here because objc-cache.mm will need the same riscv64 branch.
 *
 * ABI: RV64 LP64D.  Integer arguments a0..a7, floating-point fa0..fa7,
 * integer return a0/a1, floating-point return fa0/fa1.  The receiver is a0
 * and the selector a1 for objc_msgSend, so a plain `jr` to the IMP needs no
 * argument shuffling.
 *
 * Entry points:
 *   objc_msgSend         every method whose return value is not a large
 *                        struct.  This includes float and double returns:
 *                        the IMP leaves them in fa0/fa1 and the tail jump
 *                        preserves them, so no objc_msgSend_fpret exists.
 *                        x86_64 needs fpret only because of the x87 stack;
 *                        neither arm64 nor riscv64 has that problem.
 *   objc_msgSend_stret   returned structs too large for a0/a1.  The psABI
 *                        puts the hidden return-buffer address in a0, so
 *                        the receiver is a1 and the selector a2.
 *
 * A cache miss tail-branches to the C slow path (objc_msgSend_uncached or
 * objc_msgSend_stret_uncached), with the class still in t0.  Forwarding,
 * method lists and resolution live there.
 */

#include <objc/isa.h>

#if defined(__riscv) && defined(__riscv_xlen) && (__riscv_xlen == 64)

.text

/* ------------------------------------------------------------------ */
/* id objc_msgSend(id self, SEL _cmd, ...)                             */
/* ------------------------------------------------------------------ */
.globl objc_msgSend
.type objc_msgSend, @function
.p2align 4
objc_msgSend:
    beqz    a0, .LmsgSend_nil
    ld      t0, 0(a0)                   /* raw isa */
    li      t1, ISA_MASK
    and     t0, t0, t1                  /* class */

    ld      t2, 16(t0)                  /* buckets */
    lwu     t3, 24(t0)                  /* mask */
    and     t4, a1, t3
    slli    t4, t4, 4
    add     t2, t2, t4                  /* bucket = buckets + hash * 16 */
    addi    t5, t3, 1                   /* slots left to probe */

.LmsgSend_scan:
    ld      t6, 0(t2)                   /* sel */
    beq     t6, a1, .LmsgSend_hit
    beqz    t6, .LmsgSend_miss          /* an empty bucket ends the probe */
    addi    t2, t2, 16
    addi    t5, t5, -1
    bnez    t5, .LmsgSend_scan

.LmsgSend_miss:
    tail    objc_msgSend_uncached

.LmsgSend_hit:
    ld      t1, 8(t2)                   /* imp */
    jr      t1

.LmsgSend_nil:
    li      a0, 0
    li      a1, 0
    fcvt.d.w fa0, zero
    fcvt.d.w fa1, zero
    ret
.size objc_msgSend, .-objc_msgSend

/* ------------------------------------------------------------------ */
/* void objc_msgSend_stret(void *ret, id self, SEL _cmd, ...)          */
/* ------------------------------------------------------------------ */
.globl objc_msgSend_stret
.type objc_msgSend_stret, @function
.p2align 4
objc_msgSend_stret:
    beqz    a1, .LmsgSend_stret_nil
    ld      t0, 0(a1)                   /* raw isa */
    li      t1, ISA_MASK
    and     t0, t0, t1                  /* class */

    ld      t2, 16(t0)
    lwu     t3, 24(t0)
    and     t4, a2, t3
    slli    t4, t4, 4
    add     t2, t2, t4
    addi    t5, t3, 1

.LmsgSend_stret_scan:
    ld      t6, 0(t2)
    beq     t6, a2, .LmsgSend_stret_hit
    beqz    t6, .LmsgSend_stret_miss
    addi    t2, t2, 16
    addi    t5, t5, -1
    bnez    t5, .LmsgSend_stret_scan

.LmsgSend_stret_miss:
    tail    objc_msgSend_stret_uncached

.LmsgSend_stret_hit:
    ld      t1, 8(t2)
    jr      t1

.LmsgSend_stret_nil:
    /* The hidden return address is already in a0, which is what the psABI
     * says a nil large-struct message returns; the buffer stays untouched. */
    ret
.size objc_msgSend_stret, .-objc_msgSend_stret

#endif /* __riscv && __riscv_xlen == 64 */
