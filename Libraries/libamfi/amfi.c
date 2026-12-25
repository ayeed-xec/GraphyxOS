/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * amfi_check_dyld_policy_self() for GRAPHYX, which has no AMFI policy
 * service. A restricted process (setuid or setgid, __RESTRICT segment, or
 * CS_RESTRICT code-signing flag) gets no ALLOW flags: dyld then prunes
 * DYLD_* from the environment, ignores load-path and insertion variables,
 * disables interposing, the custom shared cache, embedded load commands,
 * development variables and libSystem overrides, and uses restricted
 * fallback paths. Any failing query fails closed. Docs/spec/libamfi.md.
 */
#include <libamfi.h>
#include <sys/codesign.h>
#include <sys/types.h>
#include <unistd.h>

/*
 * dyld prunes DYLD_* only when PRINT_VARS, PATH_VARS and CUSTOM_SHARED_CACHE
 * are all clear (DyldProcessConfig.cpp:950-955), and classic fallback paths
 * include writable locations, so a restricted process gets zero flags.
 */
#define AMFI_ALLOW_RESTRICTED 0

#define AMFI_ALLOW_ALL                                                                             \
    (AMFI_DYLD_OUTPUT_ALLOW_AT_PATH | AMFI_DYLD_OUTPUT_ALLOW_PATH_VARS |                           \
     AMFI_DYLD_OUTPUT_ALLOW_CUSTOM_SHARED_CACHE | AMFI_DYLD_OUTPUT_ALLOW_FALLBACK_PATHS |          \
     AMFI_DYLD_OUTPUT_ALLOW_PRINT_VARS | AMFI_DYLD_OUTPUT_ALLOW_FAILED_LIBRARY_INSERTION |         \
     AMFI_DYLD_OUTPUT_ALLOW_LIBRARY_INTERPOSING | AMFI_DYLD_OUTPUT_ALLOW_EMBEDDED_VARS |           \
     AMFI_DYLD_OUTPUT_ALLOW_DEVELOPMENT_VARS | AMFI_DYLD_OUTPUT_ALLOW_LIBSYSTEM_OVERRIDE)

int amfi_check_dyld_policy_self(uint64_t input_flags, uint64_t *output_flags)
{
    uint32_t csflags = 0;
    int restricted;

    if (csops(getpid(), CS_OPS_STATUS, &csflags, sizeof(csflags)) != 0) {
        if (output_flags != 0)
            *output_flags = 0;
        return -1;
    }

    restricted = (input_flags & AMFI_DYLD_INPUT_PROC_HAS_RESTRICT_SEG) != 0 || issetugid() != 0 ||
                 (csflags & CS_RESTRICT) != 0;

    if (output_flags != 0)
        *output_flags = restricted ? AMFI_ALLOW_RESTRICTED : AMFI_ALLOW_ALL;
    return 0;
}
