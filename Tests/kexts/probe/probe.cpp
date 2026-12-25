// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// The P3 probe kext (design-platform-kexts P3): logs one line in start and
// stops. It proves a kext compiles against the installed Kernel.framework
// with KERNEL_PRIVATE, links with Apple ld64 -kext against the exported KPI
// only, and carries only the 2.7 undefined symbols.

#include <libkern/c++/OSObject.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>

extern "C" kern_return_t probe_start(struct kmod_info *ki, void *data);
extern "C" kern_return_t probe_stop(struct kmod_info *ki, void *data);

kern_return_t probe_start(struct kmod_info *ki, void *data)
{
    (void)data;
    kprintf("probe-kext: start %s %s\n", ki->name, ki->version);
    return KMOD_RETURN_SUCCESS;
}

kern_return_t probe_stop(struct kmod_info *ki, void *data)
{
    (void)ki;
    (void)data;
    kprintf("probe-kext: stop\n");
    return KMOD_RETURN_SUCCESS;
}
