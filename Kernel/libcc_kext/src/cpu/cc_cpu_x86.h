/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The x86 feature probe, header-only so that a unit which dispatches on it
 * (the SHA-NI digests, GHASH, Poly1305, ChaCha20, the vector AES modes) links
 * without src/cpu/probe.c, as the per-module host suites build it.
 *
 * CPUID and XGETBV directly, not __builtin_cpu_supports: the builtin needs
 * compiler-rt's __cpu_model, which neither XNU nor the freestanding dylib
 * links, and clang 18 rejects its "sha" and "vaes" feature strings. The AVX
 * bits are reported only when XCR0 says the OS saves the matching register
 * state (Intel SDM vol. 1, 13.3), which the builtin also checks.
 *
 * Internal to libcc_kext; not part of the corecrypto contract.
 */

#ifndef LIBCC_KEXT_SRC_CPU_CC_CPU_X86_H
#define LIBCC_KEXT_SRC_CPU_CC_CPU_X86_H

#if defined(__x86_64__) || defined(__i386__)

#include <stdbool.h>
#include <stdint.h>

#include "cc_cpu.h"

static inline void cc_cpu_x86_cpuid(uint32_t leaf, uint32_t subleaf, uint32_t r[4])
{
    __asm__ __volatile__("cpuid"
                         : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3])
                         : "a"(leaf), "c"(subleaf));
}

static inline uint64_t cc_cpu_x86_xgetbv0(void)
{
    uint32_t lo;
    uint32_t hi;

    __asm__ __volatile__("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0u));
    return ((uint64_t)hi << 32) | lo;
}

/* The CC_CPU_* word for this CPU. Pure; callers cache it. */
static inline uint32_t cc_cpu_x86_features(void)
{
    uint32_t have = 0;
    uint32_t r[4];
    uint32_t max_leaf;
    uint32_t ecx1;
    uint32_t ebx7 = 0;
    uint32_t ecx7 = 0;
    uint32_t eax7s1 = 0;
    uint64_t xcr0 = 0;
    bool ymm_ok;
    bool zmm_ok;

    cc_cpu_x86_cpuid(0, 0, r);
    max_leaf = r[0];
    cc_cpu_x86_cpuid(1, 0, r);
    ecx1 = r[2];
    if (max_leaf >= 7) {
        cc_cpu_x86_cpuid(7, 0, r);
        ebx7 = r[1];
        ecx7 = r[2];
        if (r[0] >= 1) { /* leaf 7 subleaf 1 (SHA-512 ISA) is enumerated */
            cc_cpu_x86_cpuid(7, 1, r);
            eax7s1 = r[0];
        }
    }
    /* OSXSAVE: the OS has enabled XGETBV and reports the state it saves. */
    if ((ecx1 & (1u << 27)) != 0) {
        xcr0 = cc_cpu_x86_xgetbv0();
    }
    ymm_ok = (xcr0 & 0x6u) == 0x6u;   /* xmm and ymm */
    zmm_ok = (xcr0 & 0xe6u) == 0xe6u; /* plus opmask, zmm_hi256, hi16_zmm */

    if ((ecx1 & (1u << 9)) != 0) {
        have |= CC_CPU_SSSE3;
    }
    if ((ecx1 & (1u << 25)) != 0) {
        have |= CC_CPU_AES;
    }
    if ((ecx1 & (1u << 1)) != 0) {
        have |= CC_CPU_CLMUL;
    }
    if ((ebx7 & (1u << 29)) != 0) {
        have |= CC_CPU_SHA_NI;
    }
    if (ymm_ok && (ebx7 & (1u << 5)) != 0) {
        have |= CC_CPU_AVX2;
    }
    if (zmm_ok && (ebx7 & (1u << 16)) != 0) {
        have |= CC_CPU_AVX512F;
    }
    if ((ebx7 & (1u << 8)) != 0) {
        have |= CC_CPU_BMI2;
    }
    /* The 512-bit VAES form also needs AVX-512BW (bit 30) and VL (bit 31). */
    if (zmm_ok && (ecx7 & (1u << 9)) != 0 && (ebx7 & (1u << 16)) != 0 && (ebx7 & (1u << 30)) != 0 &&
        (ebx7 & (1u << 31)) != 0) {
        have |= CC_CPU_VAES;
    }
    if (ymm_ok && (ecx7 & (1u << 10)) != 0) {
        have |= CC_CPU_VPCLMUL;
    }
    if (ymm_ok && (ecx7 & (1u << 9)) != 0 && (ebx7 & (1u << 5)) != 0) {
        have |= CC_CPU_VAES256;
    }
    if (zmm_ok && (ebx7 & (1u << 16)) != 0 && (ebx7 & (1u << 21)) != 0) {
        have |= CC_CPU_AVX512IFMA;
    }
    /* SHA-512 ISA (leaf 7 subleaf 1 EAX bit 0) is EVEX on xmm/ymm, so it also
     * needs AVX-512F, AVX-512VL (leaf 7 subleaf 0 EBX bit 31) and zmm state. */
    if (zmm_ok && (ebx7 & (1u << 16)) != 0 && (ebx7 & (1u << 31)) != 0 && (eax7s1 & 1u) != 0) {
        have |= CC_CPU_SHA512;
    }
    return have;
}

#endif /* x86 */

#endif /* LIBCC_KEXT_SRC_CPU_CC_CPU_X86_H */
