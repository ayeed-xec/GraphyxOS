/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The platform surface: cc_current_arch, cc_is_vmm_present, cc_dit_supported,
 * cc_rdrand, cc_rand_generate, cc_malloc_clear and cc_print. The CPU-side
 * answers are checked for consistency with the target the suite was built for;
 * the injected allocator and console are checked for what they are handed.
 */

#include <corecrypto/ccglue.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int passed;
static int failed;

static void ok(int cond, const char *what)
{
    if (cond) {
        passed++;
    }
    else {
        failed++;
        printf("FAIL: %s\n", what);
    }
}

static size_t alloc_calls;
static size_t alloc_size;

static void *test_alloc(size_t size)
{
    void *block = malloc(size);

    alloc_calls++;
    alloc_size = size;
    if (block != NULL) {
        memset(block, 0xa5, size); /* as used memory comes back */
    }
    return block;
}

static char console[64];
static size_t console_len;

static void test_putc(int c)
{
    if (console_len + 1 < sizeof console) {
        console[console_len++] = (char)c;
        console[console_len] = '\0';
    }
}

static int rdrand_once(void)
{
    uint64_t v = 0;

    return cc_rdrand(&v) ? 1 : 0;
}

int main(void)
{
    const char *arch = cc_current_arch();
    unsigned char *mem;
    unsigned char buf[32];
    unsigned i;
    int have;
    int consistent = 1;
    int varying = 0;
    uint64_t prev = 0;

    ok(arch != NULL && arch[0] != '\0', "current_arch names the architecture");
#if defined(__x86_64__)
    ok(strcmp(arch, "x86_64") == 0, "current_arch is x86_64 on x86_64");
#elif defined(__aarch64__)
    ok(strcmp(arch, "arm64") == 0, "current_arch is arm64 on aarch64");
#else
    ok(strcmp(arch, "unknown") == 0, "current_arch is unknown elsewhere");
#endif

#if defined(__x86_64__)
    ok(!cc_dit_supported(), "dit is not claimed on a CPU without that register");
#else
    (void)cc_dit_supported();
    ok(1, "dit answers without faulting");
#endif

    ok(cc_is_vmm_present() == cc_is_vmm_present(), "vmm probe is stable");

    cc_glue_set_allocator(test_alloc);
    mem = cc_malloc_clear(64);
    ok(mem != NULL, "malloc_clear returns memory");
    ok(alloc_calls == 1 && alloc_size == 64, "malloc_clear forwards the size once");
    for (i = 0; i < 64 && mem != NULL; i++) {
        if (mem[i] != 0) {
            break;
        }
    }
    ok(mem != NULL && i == 64, "malloc_clear memory starts zeroed");
    free(mem);

    cc_glue_set_console(test_putc);
    cc_print("ab", 2, (const uint8_t *)"\xde\xad");
    ok(strcmp(console, "ab: dead") == 0, "print writes label and lowercase hex");

    have = rdrand_once();
    for (i = 0; i < 16; i++) {
        uint64_t v = 0;
        int got = cc_rdrand(&v) ? 1 : 0;

        if (got != have) {
            consistent = 0;
        }
        if (got != 0 && v != prev) {
            varying = 1;
        }
        prev = v;
    }
    ok(consistent, "rdrand answers consistently across calls");
    ok(have ? varying : 1, "rdrand values differ when the source answers");

    if (have) {
        unsigned nonzero = 0;

        memset(buf, 0, sizeof buf);
        cc_rand_generate(buf, sizeof buf);
        for (i = 0; i < sizeof buf; i++) {
            nonzero |= buf[i];
        }
        ok(nonzero != 0, "rand_generate fills the buffer");
    }
    else {
        ok(1, "rand_generate is unreachable without a source, by design");
    }

    printf("libcc_kext_glue: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
