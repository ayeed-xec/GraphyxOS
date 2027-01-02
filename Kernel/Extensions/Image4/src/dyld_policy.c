/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
//
// The dyld policy decision (dyld_policy.h). No kernel header is used here: the
// host suite compiles this file as it is.

#include "../include/dyld_policy.h"

/* osfmk/kern/cs_blobs.h; the host suite checks them against that header. */
#define POLICY_CS_FORCED_LV 0x00000010u
#define POLICY_CS_RESTRICT 0x00000800u
#define POLICY_CS_REQUIRE_LV 0x00002000u
#define POLICY_CS_RUNTIME 0x00010000u

/*
 * A process whose libraries are validated finds them where its own signed
 * load commands say: @-paths and the variables embedded in the main
 * executable are part of what was signed. The environment is not.
 */
#define DYLD_ALLOW_SIGNED_PATHS (DYLD_ALLOW_AT_PATH | DYLD_ALLOW_EMBEDDED_VARS)

/*
 * What com.apple.security.cs.allow-dyld-environment-variables adds: the path
 * and print variables. A library they name is still validated when it is
 * mapped, so a failed insertion stays fatal and nothing is interposed.
 */
#define DYLD_ALLOW_ENVIRONMENT                                                                     \
    (DYLD_ALLOW_PATH_VARS | DYLD_ALLOW_PRINT_VARS | DYLD_ALLOW_FALLBACK_PATHS |                    \
     DYLD_ALLOW_DEVELOPMENT_VARS)

uint64_t dyld_policy_flags(const struct dyld_policy_process *process, uint64_t input_flags)
{
    uint64_t allowed;

    if (process == 0 || !process->valid) {
        return 0;
    }
    /* Restricted as dyld has always meant it: nothing is allowed. */
    if (process->setugid || (input_flags & DYLD_INPUT_HAS_RESTRICT_SEGMENT) != 0 ||
        (process->cs_flags & POLICY_CS_RESTRICT) != 0) {
        return 0;
    }
    /* Part of the system: its own load commands and nothing else. */
    if (process->platform) {
        return DYLD_ALLOW_AT_PATH;
    }
    if ((process->cs_flags & (POLICY_CS_REQUIRE_LV | POLICY_CS_FORCED_LV | POLICY_CS_RUNTIME)) !=
        0) {
        allowed = DYLD_ALLOW_SIGNED_PATHS;
        if (process->allow_environment) {
            allowed |= DYLD_ALLOW_ENVIRONMENT;
        }
        return allowed;
    }
    return DYLD_ALLOW_ALL;
}
