/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * objc/isa.h -- the packed isa word, for the three architectures GRAPHYX
 * builds (arm64, x86_64, riscv64).
 *
 * The arm64 and x86_64 layouts are the ones Apple's objc4 uses (runtime/isa.h)
 * so that the message-send substrates in Manifests/objc4/asm are ABI-compatible
 * with the reference runtime.  The riscv64 block does not exist upstream and is
 * ours: a 36-bit shiftcls covers Sv39 user addresses (below 2^39), leaving a
 * 6-bit magic, three flag bits and 16 bits of extra_rc.
 *
 * This header is read by the assembler too.  The scalar constants are therefore
 * written without a C suffix; the bitfield union is hidden from the assembler.
 */

#ifndef OBJC_ISA_OVERLAY_H
#define OBJC_ISA_OVERLAY_H

#if defined(__arm64__) || defined(__aarch64__)

#define ISA_MASK 0x0000000ffffffff8
#define ISA_MAGIC_MASK 0x000003f000000001
#define ISA_MAGIC_VALUE 0x000001a000000001

#define ISA_SHIFTCLS_BITS 33
#define ISA_EXTRA_RC_BITS 19

#elif defined(__x86_64__)

#define ISA_MASK 0x00007ffffffffff8
#define ISA_MAGIC_MASK 0x001f800000000001
#define ISA_MAGIC_VALUE 0x001d800000000001

#define ISA_SHIFTCLS_BITS 44
#define ISA_EXTRA_RC_BITS 8

#elif defined(__riscv) && defined(__riscv_xlen) && (__riscv_xlen == 64)

#define ISA_MASK 0x0000007ffffffff8
#define ISA_MAGIC_MASK 0x00001f8000000000
#define ISA_MAGIC_VALUE 0x00000d0000000000

#define ISA_SHIFTCLS_BITS 36
#define ISA_EXTRA_RC_BITS 16

#else
#error "GRAPHYX objc: unknown architecture for the packed isa"
#endif

/* The cache lives at this offset in every class; a bucket is two words. */
#define OBJC_CACHE_OFFSET 16
#define OBJC_BUCKET_SIZE 16

#ifndef __ASSEMBLER__

#include <stdint.h>

/* Bits 0..2 are the class pointer's low bits, so every table starts at bit 3. */
typedef union {
    uintptr_t bits;
    struct {
        uintptr_t nonpointer : 1;
        uintptr_t has_assoc : 1;
        uintptr_t has_cxx_dtor : 1;
        uintptr_t shiftcls : ISA_SHIFTCLS_BITS;
        uintptr_t magic : 6;
        uintptr_t weakly_referenced : 1;
        uintptr_t deallocating : 1;
        uintptr_t has_sidetable_rc : 1;
        uintptr_t extra_rc : ISA_EXTRA_RC_BITS;
    };
} isa_t;

#endif /* !__ASSEMBLER__ */

#endif /* OBJC_ISA_OVERLAY_H */
