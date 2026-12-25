/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Fill the architecture feature word once, from the probe that matches the
 * target this translation unit was compiled for. See src/cpu/cc_cpu.h.
 *
 * The seam is idempotent and lock-free, the same pattern as ccaes_impl(): a
 * racing thread computes the same word and writes the same pointer.
 */

#include "cc_cpu.h"
#include "cc_cpu_x86.h"

#if defined(__aarch64__) && defined(__linux__) && !defined(__KERNEL__)
#include <sys/auxv.h>
#endif

/* Hosted macOS user space: the kernel publishes the ARM features as sysctls. */
#if defined(__aarch64__) && defined(__APPLE__) && !defined(KERNEL) && !defined(CCGLUE_FREESTANDING)
#define CC_CPU_HAVE_APPLE_SYSCTL 1
#include <stddef.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#endif

/* Hosted builds read CC_NO_ACCEL; a kernel has no environment to read. */
#if defined(__linux__) && !defined(__KERNEL__)
#define CC_CPU_HAVE_GETENV 1
#include <stdlib.h>
#elif defined(CC_CPU_HAVE_APPLE_SYSCTL)
#define CC_CPU_HAVE_GETENV 1
#include <stdlib.h>
#endif

#if defined(__riscv) && __riscv_xlen == 64 && defined(__linux__) && !defined(__KERNEL__)
#if defined(__has_include)
#if __has_include(<sys/hwprobe.h>)
#define CC_CPU_HAVE_HWPROBE 1
#include <sys/hwprobe.h>
#endif
#endif
#endif

#if defined(CC_CPU_HAVE_GETENV)
#include <stddef.h>
/*
 * Hosted-only kill switches, one per accelerated feature. CC_NO_ACCEL stops
 * every fast path; CC_CPU_DISABLE names a subset, so one accelerator can be
 * taken out of the picture on its own (the per-feature sweep). A name no bit
 * answers to is a typo, and a typo must not leave a fast path on by accident,
 * so it clears everything.
 */
struct cc_cpu_kill {
    const char *name;
    uint32_t bit;
};

static const struct cc_cpu_kill cc_cpu_kills[] = {
#if defined(__aarch64__)
    {"aes", CC_CPU_ARM_AES},
    {"pmull", CC_CPU_ARM_PMULL},
    {"sha1", CC_CPU_ARM_SHA1},
    {"sha2", CC_CPU_ARM_SHA2},
    {"sha3", CC_CPU_ARM_SHA3},
    {"sha512", CC_CPU_ARM_SHA512},
    {"neon", CC_CPU_ARM_NEON},
#elif defined(__x86_64__) || defined(__i386__)
    {"aes", CC_CPU_AES},
    {"clmul", CC_CPU_CLMUL},
    {"sha-ni", CC_CPU_SHA_NI},
    {"avx2", CC_CPU_AVX2},
    {"vaes", CC_CPU_VAES},
    {"vpclmul", CC_CPU_VPCLMUL},
    {"ssse3", CC_CPU_SSSE3},
    {"avx512f", CC_CPU_AVX512F},
    {"bmi2", CC_CPU_BMI2},
    {"vaes256", CC_CPU_VAES256},
    {"avx512ifma", CC_CPU_AVX512IFMA},
#elif defined(__riscv) && __riscv_xlen == 64
    {"v", CC_CPU_V}, {"zkn", CC_CPU_ZKN}, {"zknh", CC_CPU_ZKNH}, {"zvbc", CC_CPU_ZVBC},
#endif
    {NULL, 0},
};

static bool cc_cpu_name_is(const char *start, size_t len, const char *name)
{
    size_t i = 0;

    while (i < len && name[i] != '\0' && name[i] == start[i]) {
        i++;
    }
    return i == len && name[i] == '\0';
}

/* The feature bits a comma- or space-separated CC_CPU_DISABLE list names. */
uint32_t cc_cpu_disable_bits(const char *list)
{
    uint32_t bits = 0;

    while (*list != '\0') {
        const char *start;
        size_t len;
        const struct cc_cpu_kill *kill;
        bool matched = false;

        while (*list == ',' || *list == ' ' || *list == '\t') {
            list++;
        }
        start = list;
        while (*list != '\0' && *list != ',' && *list != ' ' && *list != '\t') {
            list++;
        }
        len = (size_t)(list - start);
        if (len == 0) {
            break;
        }
        if (cc_cpu_name_is(start, len, "all")) {
            return ~(uint32_t)0;
        }
        for (kill = cc_cpu_kills; kill->name != NULL; kill++) {
            if (cc_cpu_name_is(start, len, kill->name)) {
                bits |= kill->bit;
                matched = true;
                break;
            }
        }
        if (!matched) {
            return ~(uint32_t)0;
        }
    }
    return bits;
}
#endif

#if defined(__x86_64__) || defined(__i386__)
static uint32_t probe_x86(void)
{
    return cc_cpu_x86_features();
}
#endif

#if defined(CC_CPU_HAVE_APPLE_SYSCTL)
/* 1 when the named hw.optional sysctl exists and is non-zero. */
static bool apple_feature(const char *name)
{
    int value = 0;
    size_t size = sizeof(value);

    return sysctlbyname(name, &value, &size, NULL, 0) == 0 && value != 0;
}
#endif

#if defined(__aarch64__)
static uint32_t probe_arm64(void)
{
    uint32_t have = 0;

#if defined(__linux__) && !defined(__KERNEL__)
    unsigned long hwcap = getauxval(AT_HWCAP);

#ifdef HWCAP_AES
    if ((hwcap & HWCAP_AES) != 0) {
        have |= CC_CPU_ARM_AES;
    }
#endif
#ifdef HWCAP_PMULL
    if ((hwcap & HWCAP_PMULL) != 0) {
        have |= CC_CPU_ARM_PMULL;
    }
#endif
#ifdef HWCAP_SHA2
    if ((hwcap & HWCAP_SHA2) != 0) {
        have |= CC_CPU_ARM_SHA2;
    }
#endif
#ifdef HWCAP_SHA1
    if ((hwcap & HWCAP_SHA1) != 0) {
        have |= CC_CPU_ARM_SHA1;
    }
#endif
#ifdef HWCAP_SHA3
    if ((hwcap & HWCAP_SHA3) != 0) {
        have |= CC_CPU_ARM_SHA3;
    }
#endif
#ifdef HWCAP_SHA512
    if ((hwcap & HWCAP_SHA512) != 0) {
        have |= CC_CPU_ARM_SHA512;
    }
#endif
#ifdef HWCAP_ASIMD
    if ((hwcap & HWCAP_ASIMD) != 0) {
        have |= CC_CPU_ARM_NEON;
    }
#endif
#elif defined(CC_CPU_HAVE_APPLE_SYSCTL)
    /*
     * macOS traps MRS of the ID registers at EL0, so the kernel path below
     * cannot run here; Apple publishes the same fields as hw.optional.arm.*.
     */
    if (apple_feature("hw.optional.arm.FEAT_AES")) {
        have |= CC_CPU_ARM_AES;
    }
    if (apple_feature("hw.optional.arm.FEAT_PMULL")) {
        have |= CC_CPU_ARM_PMULL;
    }
    if (apple_feature("hw.optional.arm.FEAT_SHA256")) {
        have |= CC_CPU_ARM_SHA2;
    }
    if (apple_feature("hw.optional.arm.FEAT_SHA1")) {
        have |= CC_CPU_ARM_SHA1;
    }
    if (apple_feature("hw.optional.arm.FEAT_SHA3")) {
        have |= CC_CPU_ARM_SHA3;
    }
    if (apple_feature("hw.optional.arm.FEAT_SHA512")) {
        have |= CC_CPU_ARM_SHA512;
    }
    if (apple_feature("hw.optional.AdvSIMD") || apple_feature("hw.optional.neon")) {
        have |= CC_CPU_ARM_NEON;
    }
#elif (defined(__KERNEL__) || (defined(__STDC_HOSTED__) && !__STDC_HOSTED__))
    /*
     * Kernel or freestanding build: read the ID registers directly. EL0 on a
     * hosted non-Linux target may not, so that case reports nothing instead.
     */
    uint64_t isar0;
    uint64_t pfr0;
    uint64_t aes;

    __asm__ __volatile__("mrs %0, s3_0_c0_c6_0" : "=r"(isar0));
    __asm__ __volatile__("mrs %0, s3_0_c0_c4_0" : "=r"(pfr0));

    aes = (isar0 >> 4) & 0xfu;
    if (aes != 0) {
        have |= CC_CPU_ARM_AES;
    }
    if (aes >= 2) {
        have |= CC_CPU_ARM_PMULL;
    }
    if (((isar0 >> 12) & 0xfu) != 0) {
        have |= CC_CPU_ARM_SHA2;
    }
    if (((isar0 >> 8) & 0xfu) != 0) {
        have |= CC_CPU_ARM_SHA1;
    }
    if (((isar0 >> 32) & 0xfu) != 0) {
        have |= CC_CPU_ARM_SHA3;
    }
    if (((isar0 >> 12) & 0xfu) >= 2) {
        have |= CC_CPU_ARM_SHA512;
    }
    if (((pfr0 >> 20) & 0xfu) != 0xfu) {
        have |= CC_CPU_ARM_NEON;
    }
#endif

    return have;
}
#endif

#if defined(__riscv) && __riscv_xlen == 64
static uint32_t probe_riscv64(void)
{
    uint32_t have = 0;
    int probed = 0;

#if defined(CC_CPU_HAVE_HWPROBE)
    struct riscv_hwprobe pair;

    pair.key = RISCV_HWPROBE_KEY_IMA_EXT_0;
    pair.value = 0;
    probed = __riscv_hwprobe(&pair, 1, 0, NULL, 0) == 0 && pair.key == RISCV_HWPROBE_KEY_IMA_EXT_0;
    if (probed) {
        if ((pair.value & RISCV_HWPROBE_IMA_V) != 0) {
            have |= CC_CPU_V;
        }
        if ((pair.value & RISCV_HWPROBE_EXT_ZKNH) != 0) {
            have |= CC_CPU_ZKNH;
        }
        if ((pair.value &
             (RISCV_HWPROBE_EXT_ZKND | RISCV_HWPROBE_EXT_ZKNE | RISCV_HWPROBE_EXT_ZKNH)) ==
            (RISCV_HWPROBE_EXT_ZKND | RISCV_HWPROBE_EXT_ZKNE | RISCV_HWPROBE_EXT_ZKNH)) {
            have |= CC_CPU_ZKN;
        }
    }
#endif

    if (!probed) {
        /*
         * No riscv_hwprobe, or a kernel that predates it: fall back to what the
         * compiler was told to target, the best answer available at runtime.
         */
#if defined(__riscv_vector) || defined(__riscv_v)
        have |= CC_CPU_V;
#endif
#if defined(__riscv_zknh)
        have |= CC_CPU_ZKNH;
#endif
#if defined(__riscv_zknd) && defined(__riscv_zkne) && defined(__riscv_zknh)
        have |= CC_CPU_ZKN;
#endif
#if defined(__riscv_zvbc)
        have |= CC_CPU_ZVBC;
#endif
    }

    return have;
}
#endif

#if defined(KERNEL) || defined(__KERNEL__)
#define CC_CPU_ALLOWED 0u
#else
#define CC_CPU_ALLOWED (~(uint32_t)0)
#endif

static uint32_t probe_arch(void)
{
#if defined(__x86_64__) || defined(__i386__)
    return probe_x86();
#elif defined(__aarch64__)
    return probe_arm64();
#elif defined(__riscv) && __riscv_xlen == 64
    return probe_riscv64();
#else
    return 0;
#endif
}

const struct cc_cpu *cc_cpu_features(void)
{
    static const struct cc_cpu *selected;
    static struct cc_cpu features;
    const struct cc_cpu *current = __atomic_load_n(&selected, __ATOMIC_ACQUIRE);

    if (current == 0) {
        uint32_t have = probe_arch();

#if defined(CC_CPU_HAVE_GETENV)
        /*
         * Hosted-only escape hatches: CC_NO_ACCEL=1 forces the scalar oracles,
         * and CC_CPU_DISABLE=<name>[,<name>] clears just those features, so one
         * accelerator can be bisected at runtime and the rest stay exercised.
         */
        const char *force = getenv("CC_NO_ACCEL");

        if (force != NULL && force[0] != '\0' && !(force[0] == '0' && force[1] == '\0')) {
            have = 0;
        }
        else {
            const char *list = getenv("CC_CPU_DISABLE");

            if (list != NULL && list[0] != '\0') {
                have &= ~cc_cpu_disable_bits(list);
            }
        }
#endif

        __atomic_store_n(&features.have, have & CC_CPU_ALLOWED, __ATOMIC_RELAXED);
        current = &features;
        __atomic_store_n(&selected, current, __ATOMIC_RELEASE);
    }
    return current;
}

bool cc_cpu_has(uint32_t feature)
{
    return (__atomic_load_n(&cc_cpu_features()->have, __ATOMIC_RELAXED) & feature) != 0;
}
