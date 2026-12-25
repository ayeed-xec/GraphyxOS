// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "rng.h"

#include "util.h"

#if defined(__x86_64__)
// Intel SDM vol. 1, 7.3.17: both instructions report a transient failure in
// CF and may be retried; RDSEED can stay empty for longer than RDRAND.
#define RDRAND_RETRIES 10
#define RDSEED_RETRIES 128

static void read_cpuid(uint32_t leaf, uint32_t subleaf, uint32_t regs[4])
{
    __asm__ volatile("cpuid"
                     : "=a"(regs[0]), "=b"(regs[1]), "=c"(regs[2]), "=d"(regs[3])
                     : "a"(leaf), "c"(subleaf));
}

static int read_rdrand64(uint64_t *out)
{
    for (int i = 0; i < RDRAND_RETRIES; i++) {
        uint8_t ok;
        __asm__ volatile("rdrand %0; setc %1" : "=r"(*out), "=qm"(ok) : : "cc");
        if (ok)
            return 1;
    }
    return 0;
}

static int rdseed64(uint64_t *out)
{
    for (int i = 0; i < RDSEED_RETRIES; i++) {
        uint8_t ok;
        __asm__ volatile("rdseed %0; setc %1" : "=r"(*out), "=qm"(ok) : : "cc");
        if (ok)
            return 1;
        __asm__ volatile("pause");
    }
    return 0;
}

static int cpu_has_rdrand(void)
{
    uint32_t regs[4];
    read_cpuid(1, 0, regs);
    return (regs[2] >> 30) & 1;
}

static int cpu_has_rdseed(void)
{
    uint32_t regs[4];
    read_cpuid(0, 0, regs);
    if (regs[0] < 7)
        return 0;
    read_cpuid(7, 0, regs);
    return (regs[1] >> 18) & 1;
}
#elif defined(__aarch64__)
// Arm ARM D19.2.61: ID_AA64ISAR0_EL1.RNDR, bits [63:60], is nonzero when RNDR
// and RNDRRS exist. A read sets NZCV to 0b0100 when it failed.
static int cpu_has_rndr(void)
{
    uint64_t isar0;
    __asm__ volatile("mrs %0, id_aa64isar0_el1" : "=r"(isar0));
    return ((isar0 >> 60) & 0xf) != 0;
}

static int rndr64(uint64_t *out, int reseeded)
{
    for (int i = 0; i < 16; i++) {
        uint64_t value, nzcv;
        if (reseeded)
            __asm__ volatile("mrs %0, s3_3_c2_c4_1; mrs %1, nzcv"
                             : "=r"(value), "=r"(nzcv)
                             :
                             : "cc");
        else
            __asm__ volatile("mrs %0, s3_3_c2_c4_0; mrs %1, nzcv"
                             : "=r"(value), "=r"(nzcv)
                             :
                             : "cc");
        if ((nzcv & (1u << 30)) == 0) {
            *out = value;
            return 1;
        }
    }
    return 0;
}
#endif

// One source: fills all of out or reports failure, never a partial result.
typedef int (*word_source)(uint64_t *out);

static int fill_words(word_source source, uint8_t *out)
{
    for (uint32_t i = 0; i < RANDOM_SEED_LENGTH; i += 8) {
        uint64_t word = 0;
        if (!source(&word))
            return 0;
        for (uint32_t b = 0; b < 8; b++)
            out[i + b] = (uint8_t)(word >> (8 * b));
    }
    return 1;
}

static void mix(uint8_t *seed, uint8_t *part)
{
    for (uint32_t i = 0; i < RANDOM_SEED_LENGTH; i++) {
        seed[i] ^= part[i];
        part[i] = 0;
    }
}

#if defined(__aarch64__)
static int rndrrs_word(uint64_t *out)
{
    return rndr64(out, 1);
}

static int rndr_word(uint64_t *out)
{
    return rndr64(out, 0);
}
#endif

uint32_t random_seed(struct efi_boot_services *bs, uint8_t *seed)
{
    uint8_t part[RANDOM_SEED_LENGTH];
    uint32_t sources = 0;

    fill_bytes(seed, 0, RANDOM_SEED_LENGTH);
    fill_bytes(part, 0, sizeof(part));

    struct efi_rng_protocol *rng = 0;
    if (bs != 0 && bs->locate_protocol(EFI_RNG_PROTOCOL_GUID, 0, (void **)&rng) == EFI_SUCCESS &&
        rng != 0 && rng->get_rng(rng, 0, RANDOM_SEED_LENGTH, part) == EFI_SUCCESS) {
        mix(seed, part);
        sources |= RNG_SOURCE_PROTOCOL;
    }
#if defined(__x86_64__)
    if (cpu_has_rdseed() && fill_words(rdseed64, part)) {
        mix(seed, part);
        sources |= RNG_SOURCE_CPU_SEED;
    }
    if (cpu_has_rdrand() && fill_words(read_rdrand64, part)) {
        mix(seed, part);
        sources |= RNG_SOURCE_CPU_RAND;
    }
#elif defined(__aarch64__)
    if (cpu_has_rndr()) {
        if (fill_words(rndrrs_word, part)) {
            mix(seed, part);
            sources |= RNG_SOURCE_CPU_SEED;
        }
        if (fill_words(rndr_word, part)) {
            mix(seed, part);
            sources |= RNG_SOURCE_CPU_RAND;
        }
    }
#endif
    fill_bytes(part, 0, sizeof(part));
    if (sources == 0)
        fill_bytes(seed, 0, RANDOM_SEED_LENGTH);
    return sources;
}
