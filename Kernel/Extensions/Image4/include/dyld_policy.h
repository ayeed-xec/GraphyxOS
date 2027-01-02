/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
//
// What dyld may do in a process, decided by the code signing policy
// (Docs/design/CODESIGN-ENFORCEMENT.md section 5). The decision is a pure
// function of what the kernel knows about the process, so that it is tested
// on the host with one case for each flag (Tests/host/image4). libamfi asks
// for it through __mac_syscall (DYLD_POLICY_NAME, DYLD_POLICY_CALL).

#ifndef DYLD_POLICY_H
#define DYLD_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The policy's name and call number for __mac_syscall. */
#define DYLD_POLICY_NAME "Image4"
#define DYLD_POLICY_CALL 1

/* The argument of the call: dyld's input flags in, the allowed set out. */
struct dyld_policy_call {
    uint64_t input_flags;
    uint64_t output_flags;
};

/* dyld's input flags (libamfi.h, AMFI_DYLD_INPUT_*). */
#define DYLD_INPUT_IN_SIMULATOR (1ull << 0)
#define DYLD_INPUT_HAS_RESTRICT_SEGMENT (1ull << 1)
#define DYLD_INPUT_IS_ENCRYPTED (1ull << 2)

/* dyld's output flags (dyld/DyldProcessConfig.cpp, AMFI_DYLD_OUTPUT_*). */
#define DYLD_ALLOW_AT_PATH (1ull << 0)
#define DYLD_ALLOW_PATH_VARS (1ull << 1)
#define DYLD_ALLOW_CUSTOM_SHARED_CACHE (1ull << 2)
#define DYLD_ALLOW_FALLBACK_PATHS (1ull << 3)
#define DYLD_ALLOW_PRINT_VARS (1ull << 4)
#define DYLD_ALLOW_FAILED_LIBRARY_INSERTION (1ull << 5)
#define DYLD_ALLOW_LIBRARY_INTERPOSING (1ull << 6)
#define DYLD_ALLOW_EMBEDDED_VARS (1ull << 7)
#define DYLD_ALLOW_DEVELOPMENT_VARS (1ull << 8)
#define DYLD_ALLOW_LIBSYSTEM_OVERRIDE (1ull << 9)
#define DYLD_ALLOW_ALL ((1ull << 10) - 1)

/* What the kernel knows about the process that asks. */
struct dyld_policy_process {
    uint32_t cs_flags;      /* the process's code signing flags */
    bool valid;             /* it has a signature that is still valid */
    bool setugid;           /* issetugid() */
    bool platform;          /* a platform binary */
    bool allow_environment; /* com.apple.security.cs.allow-dyld-environment-variables */
};

uint64_t dyld_policy_flags(const struct dyld_policy_process *process, uint64_t input_flags);

#ifdef __cplusplus
}
#endif

#endif /* DYLD_POLICY_H */
