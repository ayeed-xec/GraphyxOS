// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// libSystem members: which member dylibs a process on macOS actually has loaded,
// and which versions NSVersionOfRunTimeLibrary reports for them.
// Spec: Docs/spec/libSystem-members.md. Uses only _dyld_image_count,
// _dyld_get_image_name and NSVersionOfRunTimeLibrary.

#include <mach-o/dyld.h>
#include <stdint.h>

#include "../../probe.h"

static const char *const members[] = {
    "libSystem.B.dylib",
    "libcompiler_rt.dylib",
    "libcorecrypto.dylib",
    "libdispatch.dylib",
    "libsystem_blocks.dylib",
    "libsystem_c.dylib",
    "libsystem_kernel.dylib",
    "libsystem_m.dylib",
    "libsystem_malloc.dylib",
    "libsystem_platform.dylib",
    "libsystem_pthread.dylib",
    "libcache.dylib",
    "libcommonCrypto.dylib",
    "libcopyfile.dylib",
    "libdyld.dylib",
    "libmacho.dylib",
    "libremovefile.dylib",
    "libsystem_asl.dylib",
    "libsystem_collections.dylib",
    "libsystem_configuration.dylib",
    "libsystem_coreservices.dylib",
    "libsystem_darwin.dylib",
    "libsystem_dnssd.dylib",
    "libsystem_info.dylib",
    "libsystem_notify.dylib",
    "libsystem_sandbox.dylib",
    "libsystem_trace.dylib",
    "libunwind.dylib",
    "libxpc.dylib",
    "libkeymgr.dylib",
    "libquarantine.dylib",
    "libsystem_containermanager.dylib",
    "libsystem_darwindirectory.dylib",
    "libsystem_eligibility.dylib",
    "libsystem_featureflags.dylib",
    "libsystem_networkextension.dylib",
    "libsystem_sanitizers.dylib",
    "libsystem_secinit.dylib",
    "libsystem_symptoms.dylib",
    "libsystem_trial.dylib",
};

static const char *leaf(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    uint32_t count = _dyld_image_count();
    probe_note("image-count", "count=%u", count);

    for (uint32_t i = 0; i < count; i++) {
        const char *name = _dyld_get_image_name(i);
        probe_note("image", "index=%u path=%s", i, name != NULL ? name : "(null)");
    }

    for (size_t m = 0; m < sizeof(members) / sizeof(members[0]); m++) {
        int loaded = 0;
        for (uint32_t i = 0; i < count; i++) {
            const char *name = _dyld_get_image_name(i);
            if (name != NULL && strcmp(leaf(name), members[m]) == 0) {
                loaded = 1;
                break;
            }
        }
        uint32_t version = NSVersionOfRunTimeLibrary(members[m]);
        probe_note("member-loaded", "name=%s loaded=%d", members[m], loaded);
        probe_note("member-version", "name=%s version=0x%08x", members[m], (unsigned)version);
    }

    return 0;
}
