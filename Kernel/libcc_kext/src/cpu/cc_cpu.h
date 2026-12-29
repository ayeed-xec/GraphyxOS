/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The architecture feature seam (ADR-67).
 *
 * Every accelerated kernel under src/arch/ asks this seam which instructions
 * the current CPU implements. The seam is filled once, on first use, by a
 * probe selected at compile time for the target architecture; a target with no
 * probe reports no features, and the library then runs its scalar oracle.
 *
 * This header is internal to libcc_kext. It is not an exported corecrypto
 * header and no symbol declared here is part of the corecrypto contract.
 */

#ifndef LIBCC_KEXT_SRC_CPU_CC_CPU_H
#define LIBCC_KEXT_SRC_CPU_CC_CPU_H

#include <stdbool.h>
#include <stdint.h>

/* x86_64: AES-NI (AESENC/AESDEC/AESIMC/AESKEYGENASSIST). */
#define CC_CPU_AES (1u << 0)
/* x86_64: PCLMULQDQ, the carry-less multiply GHASH builds on. */
#define CC_CPU_CLMUL (1u << 1)
/* x86_64: SHA extensions (SHA1RNDS4, SHA256RNDS2, ...). */
#define CC_CPU_SHA_NI (1u << 2)
/* x86_64: AVX2. */
#define CC_CPU_AVX2 (1u << 3)

/* arm64: AESE/AESD/AESMC/AESIMC from the ARMv8 crypto extensions. */
#define CC_CPU_ARM_AES (1u << 4)
/* arm64: PMULL/PMULL2, the 64-bit carry-less multiply. */
#define CC_CPU_ARM_PMULL (1u << 5)
/* arm64: SHA256H/SHA256H2/SHA256SU0/SHA256SU1 and the SHA-1 instructions. */
#define CC_CPU_ARM_SHA2 (1u << 6)
/* arm64: SHA3 instructions (ARMv8.2-SHA3). */
#define CC_CPU_ARM_SHA3 (1u << 7)
/* arm64: Advanced SIMD (NEON), a prerequisite for the kernels above. */
#define CC_CPU_ARM_NEON (1u << 8)

/* riscv64: the scalar NIST suite, Zknd + Zkne + Zknh. */
#define CC_CPU_ZKN (1u << 9)
/* riscv64: Zknh, the scalar SHA-2 instructions. */
#define CC_CPU_ZKNH (1u << 10)
/* riscv64: the vector extension (V). */
#define CC_CPU_V (1u << 11)

/* RISC-V vector carry-less multiply (Zvbc), used by the GHASH backend. */
#define CC_CPU_ZVBC (1u << 12)

/* ARMv8 SHA1 extensions, used by the SHA-1 backend. */
#define CC_CPU_ARM_SHA1 (1u << 13)

/* VAES on the wide registers: four AES blocks per instruction in a 512-bit
 * register, two in a 256-bit one. Set only when AVX-512F with VL and BW is
 * usable, which is what the 512-bit form needs. */
#define CC_CPU_VAES (1u << 14)

/* VPCLMULQDQ: four GF(2^128) carry-less multiplies per instruction. */
#define CC_CPU_VPCLMUL (1u << 15)

/* x86_64: SSSE3 (PSHUFB), the byte shuffle the vector AES and GHASH paths use. */
#define CC_CPU_SSSE3 (1u << 16)

/* x86_64: AVX-512F with the OS saving the opmask and zmm state. */
#define CC_CPU_AVX512F (1u << 17)

/* arm64: SHA512H/SHA512H2/SHA512SU0/SHA512SU1 (ARMv8.2-SHA512). */
#define CC_CPU_ARM_SHA512 (1u << 18)

#define CC_CPU_BMI2 (1u << 19)

#define CC_CPU_VAES256 (1u << 20)

#define CC_CPU_AVX512IFMA (1u << 21)

/* x86_64: the SHA-512 instructions (VSHA512RNDS2, VSHA512MSG1/2: CPUID leaf 7
 * subleaf 1 EAX bit 0), usable only with AVX-512F, AVX-512VL and the OS
 * saving the opmask and zmm state, since the forms are EVEX-encoded. */
#define CC_CPU_SHA512 (1u << 22)

struct cc_cpu {
    uint32_t have;
};

/* The feature word for this CPU. Filled once; safe to call from any context. */
const struct cc_cpu *cc_cpu_features(void);

/* True when every bit in `feature` is present. A single bit is the usual call. */
bool cc_cpu_has(uint32_t feature);

/* The parser behind CC_CPU_DISABLE, exported so the coverage suite can test
 * the list grammar in-process instead of only through a fresh process. */
uint32_t cc_cpu_disable_bits(const char *list);

#endif /* LIBCC_KEXT_SRC_CPU_CC_CPU_H */
