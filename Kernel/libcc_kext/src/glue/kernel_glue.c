/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The platform surface Apple's libcc_kext used to supply inside the kernel:
 * the hardware random source, the CPU feature probes, the cleared allocator
 * and the console. See <corecrypto/ccglue.h> for the contract.
 *
 * Everything here is written so the same translation unit builds for the host
 * suites and for the kernel: the only host-specific parts are the CPU probes,
 * which are selected by the target architecture and report "not present"
 * rather than guessing on an architecture that does not have them.
 */

#include <corecrypto/ccglue.h>

#include <corecrypto/ccmem.h>

#if defined(__APPLE__)
/*
 * The one host call in this file, declared here rather than included: the
 * contract gate builds this unit freestanding with no host header, and that is
 * the contract the kernel build relies on too.
 */
extern int sysctlbyname(const char *name, void *oldp, size_t *oldlenp, void *newp, size_t newlen);
#endif

static void *(*glue_alloc)(size_t size);
static void (*glue_putc)(int c);

void cc_glue_set_allocator(void *(*alloc)(size_t size))
{
    glue_alloc = alloc;
}

void cc_glue_set_console(void (*putc_fn)(int c))
{
    glue_putc = putc_fn;
}

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))

static bool rdrand64(uint64_t *out)
{
    unsigned char ok = 0;

    __asm__ __volatile__("rdrand %0; setc %1" : "=r"(*out), "=qm"(ok) : : "cc");
    return ok != 0;
}

static bool cpuid_hypervisor(void)
{
    uint32_t eax = 1, ebx = 0, ecx = 0, edx = 0;

    __asm__ __volatile__("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
    return ((ecx >> 31) & 1u) != 0;
}

#elif defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))

/* Linux user space reads auxv; a kernel and the freestanding dylib have no
 * auxv and no getauxval, so they fall through to the MRS paths below. */
#if defined(__linux__) && !defined(__KERNEL__) && !defined(CCGLUE_FREESTANDING)
#include <sys/auxv.h>
#endif

#if defined(__APPLE__) && !defined(KERNEL) && !defined(__KERNEL__) && !defined(CCGLUE_FREESTANDING)
/*
 * Hosted Darwin runs at EL0, where a read of an ID register traps as an illegal
 * instruction, and it publishes the same fields as hw.optional.arm.*.
 */
static bool apple_feature(const char *name)
{
    int value = 0;
    size_t len = sizeof(value);

    return sysctlbyname(name, &value, &len, NULL, 0) == 0 && value != 0;
}
#endif

/* FEAT_RNG is HWCAP2_RNG, AT_HWCAP2 bit 16; AT_HWCAP bit 16 is DCPOP. */
#define CC_HWCAP_RNG (1ul << 16)

static bool rdrand64(uint64_t *out)
{
    uint64_t v = 0;
    uint64_t ok = 0;

#if defined(__linux__) && !defined(__KERNEL__) && !defined(CCGLUE_FREESTANDING)
    if ((getauxval(AT_HWCAP2) & CC_HWCAP_RNG) == 0) {
        return false;
    }
#elif defined(__APPLE__)
    /*
     * Apple Silicon does not implement FEAT_RNG and macOS has no sysctl for it,
     * so there is nothing to probe: report the instruction absent instead of
     * executing one that faults.
     */
    (void)out;
    return false;
#else
    uint64_t isar0 = 0;

    __asm__ __volatile__("mrs %0, s3_0_c0_c6_0" : "=r"(isar0));
    if (((isar0 >> 28) & 0xfu) == 0) {
        /* RNDR is optional on ARMv8.5; report "absent" rather than emulate it. */
        return false;
    }
#endif

    __asm__ __volatile__("mrs %0, s3_3_c2_c4_0\n\tcset %1, ne" : "=r"(v), "=r"(ok));
    *out = v;

    return ok != 0;
}

static bool cpuid_hypervisor(void)
{
    return false;
}

#elif defined(__riscv) && (__riscv_xlen == 64) && (defined(__GNUC__) || defined(__clang__))

/*
 * Zkr's entropy source: `csrrw rd, seed, x0` polls; bits 31:30 are the status,
 * and only ES16 carries 16 bits of entropy in 15:0 (RISC-V scalar crypto 1.0.1,
 * §31.1.4.1). WAIT and BIST are retried; DEAD is a hardware fault, so this
 * reports failure and lets the caller fail closed.
 */
static bool zkr_seed16(uint16_t *out)
{
    for (unsigned tries = 0; tries < 64; tries++) {
        uint64_t word = 0;

        __asm__ __volatile__("csrrw %0, 0x015, x0" : "=r"(word));

        switch (word >> 30) {
        case 0: /* BIST */
        case 1: /* WAIT */
            continue;
        case 2: /* ES16 */
            *out = (uint16_t)word;
            return true;
        default: /* DEAD */
            return false;
        }
    }

    return false;
}

static bool rdrand64(uint64_t *out)
{
    uint64_t v = 0;

    for (unsigned i = 0; i < 4; i++) {
        uint16_t word = 0;

        if (!zkr_seed16(&word)) {
            return false;
        }
        v = (v << 16) | word;
    }

    *out = v;

    return true;
}

#endif

bool cc_rdrand(uint64_t *rand)
{
#if defined(__x86_64__) || defined(__aarch64__) || (defined(__riscv) && __riscv_xlen == 64)
    return rdrand64(rand);
#else
    (void)rand;
    return false;
#endif
}

#if !defined(KERNEL) && !defined(__KERNEL__)
void cc_rand_generate(void *out, size_t len)
{
    uint8_t *p = (uint8_t *)out;

    while (len != 0) {
        uint64_t v = 0;
        size_t n = len < sizeof v ? len : sizeof v;

        if (!cc_rdrand(&v)) {
            /* Fail closed: an empty fill would hand out predictable keys. */
            cc_abort("cc_rand_generate: no hardware random source");
        }
        memcpy(p, &v, n);
        cc_clear(sizeof v, &v);
        p += n;
        len -= n;
    }
}
#endif

const char *cc_current_arch(void)
{
#if defined(__x86_64__)
    return "x86_64";
#elif defined(__aarch64__)
    return "arm64";
#elif defined(__riscv) && (__riscv_xlen == 64)
    return "riscv64";
#else
    return "unknown";
#endif
}

bool cc_is_vmm_present(void)
{
#if defined(__x86_64__) || defined(__aarch64__)
    return cpuid_hypervisor();
#else
    /* riscv64 has no hypervisor-presence bit this code can read at EL1. */
    return false;
#endif
}

bool cc_dit_supported(void)
{
#if defined(__aarch64__) && defined(__APPLE__) && !defined(KERNEL) && !defined(__KERNEL__) &&      \
    !defined(CCGLUE_FREESTANDING)
    /* EL0 cannot read the ID registers on Darwin; FEAT_DIT is published. A
     * kext and the freestanding dylib have no sysctlbyname to ask. */
    return apple_feature("hw.optional.arm.FEAT_DIT");
#elif defined(__aarch64__) && defined(__linux__) && !defined(__KERNEL__) &&                        \
    !defined(CCGLUE_FREESTANDING) && (defined(__GNUC__) || defined(__clang__))
    unsigned long hwcap;

    /* HWCAP_DIT, AT_HWCAP bit 24: PSTATE.DIT traps on a CPU without the
     * feature, and EL0 on Linux cannot read ID_AA64PFR1_EL1. */
    hwcap = getauxval(AT_HWCAP);
    return (hwcap & (1ul << 24)) != 0;
#elif defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
    uint64_t pfr1;

    /* ID_AA64PFR1_EL1.BITS[27:24]; readable at EL0, and PSTATE.DIT traps on a
     * CPU without the feature, so the ID register is the only safe probe. */
    __asm__ __volatile__("mrs %0, s3_0_c0_c4_1" : "=r"(pfr1));
    return ((pfr1 >> 24) & 0xfu) != 0;
#else
    return false;
#endif
}

void *cc_malloc_clear(size_t size)
{
    if (glue_alloc == NULL) {
        cc_abort("cc_malloc_clear: no allocator installed");
    }
    return glue_alloc(size);
}

void cc_print(const char *label, size_t count, const uint8_t *s)
{
    static const char hex[] = "0123456789abcdef";
    size_t i;

    if (glue_putc == NULL) {
        return;
    }
    while (*label != '\0') {
        glue_putc((unsigned char)*label++);
    }
    glue_putc(':');
    glue_putc(' ');
    for (i = 0; i < count; i++) {
        glue_putc((unsigned char)hex[s[i] >> 4]);
        glue_putc((unsigned char)hex[s[i] & 0xfu]);
    }
}

#if !defined(__STDC_HOSTED__) || !__STDC_HOSTED__
/*
 * cc_abort's message sink, for the freestanding kernel build. A hosted build
 * has stdio and no console to install, so it leaves the weak hook undefined.
 */
bool cc_glue_puts(const char *s)
{
    if (glue_putc == NULL || s == NULL) {
        return false;
    }
    while (*s != '\0') {
        glue_putc((unsigned char)*s++);
    }
    return true;
}

void cc_platform_log(const char *msg)
{
    (void)cc_glue_puts(msg);
}
#endif
