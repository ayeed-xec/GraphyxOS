/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
#include <dyld_policy.h>
#include <libamfi.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int test_mac_syscall(const char *policy, int call, void *arg);

static int call_result;
static uint64_t call_answer;
static int calls;
static char seen_policy[32];
static int seen_call;
static uint64_t seen_input;
static uint64_t seen_output;

/* The kernel's side of the call: the layout is dyld_policy.h's. */
int test_mac_syscall(const char *policy, int call, void *arg)
{
    struct dyld_policy_call *request = arg;

    calls++;
    snprintf(seen_policy, sizeof(seen_policy), "%s", policy);
    seen_call = call;
    seen_input = request->input_flags;
    seen_output = request->output_flags;
    if (call_result != 0)
        return call_result;
    request->output_flags = call_answer;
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

static void reset(void)
{
    call_result = 0;
    call_answer = 0;
    calls = 0;
    seen_policy[0] = 0;
    seen_call = -1;
    seen_input = ~0ull;
    seen_output = ~0ull;
}

int main(void)
{
    uint64_t out;
    uint64_t bit;

    /* The flag values dyld tests are the ones the policy computes with. */
    CHECK(AMFI_DYLD_INPUT_PROC_IN_SIMULATOR == DYLD_INPUT_IN_SIMULATOR);
    CHECK(AMFI_DYLD_INPUT_PROC_HAS_RESTRICT_SEG == DYLD_INPUT_HAS_RESTRICT_SEGMENT);
    CHECK(AMFI_DYLD_INPUT_PROC_IS_ENCRYPTED == DYLD_INPUT_IS_ENCRYPTED);
    CHECK(AMFI_DYLD_OUTPUT_ALLOW_AT_PATH == DYLD_ALLOW_AT_PATH);
    CHECK(AMFI_DYLD_OUTPUT_ALLOW_PATH_VARS == DYLD_ALLOW_PATH_VARS);
    CHECK(AMFI_DYLD_OUTPUT_ALLOW_CUSTOM_SHARED_CACHE == DYLD_ALLOW_CUSTOM_SHARED_CACHE);
    CHECK(AMFI_DYLD_OUTPUT_ALLOW_FALLBACK_PATHS == DYLD_ALLOW_FALLBACK_PATHS);
    CHECK(AMFI_DYLD_OUTPUT_ALLOW_PRINT_VARS == DYLD_ALLOW_PRINT_VARS);
    CHECK(AMFI_DYLD_OUTPUT_ALLOW_FAILED_LIBRARY_INSERTION == DYLD_ALLOW_FAILED_LIBRARY_INSERTION);
    CHECK(AMFI_DYLD_OUTPUT_ALLOW_LIBRARY_INTERPOSING == DYLD_ALLOW_LIBRARY_INTERPOSING);
    CHECK(AMFI_DYLD_OUTPUT_ALLOW_EMBEDDED_VARS == DYLD_ALLOW_EMBEDDED_VARS);
    CHECK(AMFI_DYLD_OUTPUT_ALLOW_DEVELOPMENT_VARS == DYLD_ALLOW_DEVELOPMENT_VARS);
    CHECK(AMFI_DYLD_OUTPUT_ALLOW_LIBSYSTEM_OVERRIDE == DYLD_ALLOW_LIBSYSTEM_OVERRIDE);

    /* The query reaches the policy by name and call, with dyld's input. */
    reset();
    call_answer = DYLD_ALLOW_ALL;
    out = 0;
    CHECK(amfi_check_dyld_policy_self(AMFI_DYLD_INPUT_PROC_HAS_RESTRICT_SEG, &out) == 0);
    CHECK(calls == 1);
    CHECK(strcmp(seen_policy, DYLD_POLICY_NAME) == 0);
    CHECK(seen_call == DYLD_POLICY_CALL);
    CHECK(seen_input == AMFI_DYLD_INPUT_PROC_HAS_RESTRICT_SEG);
    CHECK(seen_output == 0);
    CHECK(out == DYLD_ALLOW_ALL);

    /* Each flag comes back as the policy gave it, alone. */
    for (bit = 1; bit <= DYLD_ALLOW_LIBSYSTEM_OVERRIDE; bit <<= 1) {
        reset();
        call_answer = bit;
        out = ~0ull;
        CHECK(amfi_check_dyld_policy_self(0, &out) == 0 && out == bit);
    }

    /* A policy that allows nothing. */
    reset();
    out = ~0ull;
    CHECK(amfi_check_dyld_policy_self(0, &out) == 0);
    CHECK(out == 0);

    /* A failing call allows nothing, whatever it left in the argument. */
    reset();
    call_result = -1;
    call_answer = DYLD_ALLOW_ALL;
    out = DYLD_ALLOW_ALL;
    CHECK(amfi_check_dyld_policy_self(0, &out) == -1);
    CHECK(out == 0);
    reset();
    call_result = 78;
    out = DYLD_ALLOW_ALL;
    CHECK(amfi_check_dyld_policy_self(0, &out) == -1);
    CHECK(out == 0);

    /* No place for the answer: the call is still made, nothing is written. */
    reset();
    CHECK(amfi_check_dyld_policy_self(0, NULL) == 0);
    CHECK(calls == 1);

    if (failed != 0) {
        fprintf(stderr, "libamfi: %d failed\n", failed);
        return 1;
    }
    printf("libamfi: %d passed, 0 failed\n", checks - failed);
    return 0;
}
