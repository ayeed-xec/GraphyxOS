/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * amfi_check_dyld_policy_self() for GRAPHYX. What dyld may do in a process
 * depends on things only the kernel knows for certain: whether the program's
 * signature is still valid, whether it is part of the system, its
 * entitlements. So the code signing policy decides
 * (Kernel/Extensions/Image4, dyld_policy.h) and this function only asks it,
 * through __mac_syscall. Any failing query fails closed: no flag is allowed,
 * and dyld then prunes DYLD_* from the environment. Docs/spec/libamfi.md.
 */
#include <libamfi.h>

/* Kernel/Extensions/Image4/include/dyld_policy.h; the host suite compares. */
#define AMFI_POLICY_NAME "Image4"
#define AMFI_POLICY_CALL 1

struct amfi_policy_call {
    uint64_t input_flags;
    uint64_t output_flags;
};

extern int __mac_syscall(const char *policy, int call, void *arg);

int amfi_check_dyld_policy_self(uint64_t input_flags, uint64_t *output_flags)
{
    struct amfi_policy_call call = {.input_flags = input_flags, .output_flags = 0};
    int result = __mac_syscall(AMFI_POLICY_NAME, AMFI_POLICY_CALL, &call);

    if (result != 0) {
        call.output_flags = 0;
        result = -1;
    }
    if (output_flags != 0)
        *output_flags = call.output_flags;
    return result;
}
