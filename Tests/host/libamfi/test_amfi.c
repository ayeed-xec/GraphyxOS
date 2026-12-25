/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
#include <libamfi.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/codesign.h>
#include <sys/types.h>

int test_issetugid(void);
int test_csops(pid_t pid, unsigned int ops, void *useraddr, size_t usersize);

static int ugid;
static int csops_result;
static uint32_t csops_status;
static unsigned csops_ops;
static pid_t csops_pid;
static size_t csops_size;

int test_issetugid(void)
{
    return ugid;
}

int test_csops(pid_t pid, unsigned int ops, void *useraddr, size_t usersize)
{
    csops_pid = pid;
    csops_ops = ops;
    csops_size = usersize;
    if (csops_result != 0)
        return csops_result;
    *(uint32_t *)useraddr = csops_status;
    return 0;
}

static int failed;
static int checks;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond);                                \
            failed++;                                                                              \
        }                                                                                          \
    } while (0)

#define ALL                                                                                        \
    (AMFI_DYLD_OUTPUT_ALLOW_AT_PATH | AMFI_DYLD_OUTPUT_ALLOW_PATH_VARS |                           \
     AMFI_DYLD_OUTPUT_ALLOW_CUSTOM_SHARED_CACHE | AMFI_DYLD_OUTPUT_ALLOW_FALLBACK_PATHS |          \
     AMFI_DYLD_OUTPUT_ALLOW_PRINT_VARS | AMFI_DYLD_OUTPUT_ALLOW_FAILED_LIBRARY_INSERTION |         \
     AMFI_DYLD_OUTPUT_ALLOW_LIBRARY_INTERPOSING | AMFI_DYLD_OUTPUT_ALLOW_EMBEDDED_VARS |           \
     AMFI_DYLD_OUTPUT_ALLOW_DEVELOPMENT_VARS | AMFI_DYLD_OUTPUT_ALLOW_LIBSYSTEM_OVERRIDE)

#define RESTRICTED 0

static void reset(void)
{
    ugid = 0;
    csops_result = 0;
    csops_status = 0;
    csops_ops = 99;
    csops_pid = -1;
    csops_size = 0;
}

int main(void)
{
    uint64_t out;

    reset();
    out = 0;
    CHECK(amfi_check_dyld_policy_self(0, &out) == 0);
    CHECK(out == ALL);
    CHECK(csops_ops == CS_OPS_STATUS);
    CHECK(csops_pid > 0);
    CHECK(csops_size == sizeof(uint32_t));

    reset();
    ugid = 1;
    out = 0;
    CHECK(amfi_check_dyld_policy_self(0, &out) == 0);
    CHECK(out == RESTRICTED);
    CHECK((out & AMFI_DYLD_OUTPUT_ALLOW_PATH_VARS) == 0);

    reset();
    out = 0;
    CHECK(amfi_check_dyld_policy_self(AMFI_DYLD_INPUT_PROC_HAS_RESTRICT_SEG, &out) == 0);
    CHECK(out == RESTRICTED);

    reset();
    csops_status = CS_RESTRICT;
    out = 0;
    CHECK(amfi_check_dyld_policy_self(0, &out) == 0);
    CHECK(out == RESTRICTED);

    reset();
    csops_result = -1;
    out = ALL;
    CHECK(amfi_check_dyld_policy_self(0, &out) != 0);
    CHECK(out == 0);

    reset();
    CHECK(amfi_check_dyld_policy_self(0, NULL) == 0);

    if (failed != 0) {
        fprintf(stderr, "libamfi: %d failed\n", failed);
        return 1;
    }
    printf("libamfi: %d passed, 0 failed\n", checks - failed);
    return 0;
}
