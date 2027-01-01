// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R281: the identity each of macOS's dynamic libraries states about itself: the
// name, the current version and the compatibility version of its LC_ID_DYLIB
// command. A program that links a library gets these numbers in its own load
// command and can ask for them at run time, so ours must be the same
// (ADR-840, Tests/host/manifest_versions). Each library is opened by the
// name below and its header is read in memory; no file is opened or changed.

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <stdint.h>

#include "../../probe.h"

static const char *const names[] = {
    "/System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation",
    "/System/Library/Frameworks/Foundation.framework/Versions/C/Foundation",
    "/usr/lib/libSystem.B.dylib",
    "/usr/lib/libbz2.1.0.dylib",
    "/usr/lib/libc++.1.dylib",
    "/usr/lib/libc++abi.dylib",
    "/usr/lib/libedit.3.dylib",
    "/usr/lib/libicucore.A.dylib",
    "/usr/lib/liblzma.5.dylib",
    "/usr/lib/libncurses.5.4.dylib",
    "/usr/lib/libobjc-trampolines.dylib",
    "/usr/lib/libobjc.A.dylib",
    "/usr/lib/libutil.dylib",
    "/usr/lib/libxo.dylib",
    "/usr/lib/libz.1.dylib",
    "/usr/lib/system/libcache.dylib",
    "/usr/lib/system/libcommonCrypto.dylib",
    "/usr/lib/system/libcompiler_rt.dylib",
    "/usr/lib/system/libcopyfile.dylib",
    "/usr/lib/system/libcorecrypto.dylib",
    "/usr/lib/system/libdispatch.dylib",
    "/usr/lib/system/libdyld.dylib",
    "/usr/lib/system/libkeymgr.dylib",
    "/usr/lib/system/libmacho.dylib",
    "/usr/lib/system/libremovefile.dylib",
    "/usr/lib/system/libsystem_asl.dylib",
    "/usr/lib/system/libsystem_blocks.dylib",
    "/usr/lib/system/libsystem_c.dylib",
    "/usr/lib/system/libsystem_collections.dylib",
    "/usr/lib/system/libsystem_configuration.dylib",
    "/usr/lib/system/libsystem_coreservices.dylib",
    "/usr/lib/system/libsystem_darwin.dylib",
    "/usr/lib/system/libsystem_dnssd.dylib",
    "/usr/lib/system/libsystem_info.dylib",
    "/usr/lib/system/libsystem_kernel.dylib",
    "/usr/lib/system/libsystem_m.dylib",
    "/usr/lib/system/libsystem_malloc.dylib",
    "/usr/lib/system/libsystem_notify.dylib",
    "/usr/lib/system/libsystem_platform.dylib",
    "/usr/lib/system/libsystem_pthread.dylib",
    "/usr/lib/system/libsystem_sandbox.dylib",
    "/usr/lib/system/libsystem_trace.dylib",
    "/usr/lib/system/libunwind.dylib",
    "/usr/lib/system/libxpc.dylib",
};

// The LC_ID_DYLIB command of a 64-bit image, or NULL.
static const struct dylib_command *identity(const struct mach_header *header)
{
    if (header == NULL || header->magic != MH_MAGIC_64)
        return NULL;
    const struct load_command *command =
        (const struct load_command *)((const struct mach_header_64 *)header + 1);
    for (uint32_t i = 0; i < header->ncmds; i++) {
        if (command->cmd == LC_ID_DYLIB)
            return (const struct dylib_command *)command;
        command = (const struct load_command *)((const char *)command + command->cmdsize);
    }
    return NULL;
}

static const char *name_of(const struct dylib_command *command)
{
    return (const char *)command + command->dylib.name.offset;
}

static void print_version(const char *key, uint32_t version)
{
    printf(" %s=%u.%u.%u", key, version >> 16, (version >> 8) & 0xff, version & 0xff);
}

int main(void)
{
    for (size_t n = 0; n < sizeof(names) / sizeof(names[0]); n++) {
        // The handle is kept: the library stays loaded while its header is read.
        if (dlopen(names[n], RTLD_LAZY | RTLD_LOCAL) == NULL) {
            printf("link kind=id name=%s loaded=no\n", names[n]);
            continue;
        }
        const struct dylib_command *found = NULL;
        uint32_t const count = _dyld_image_count();
        for (uint32_t i = 0; i < count && found == NULL; i++) {
            const struct dylib_command *command = identity(_dyld_get_image_header(i));
            if (command != NULL && strcmp(name_of(command), names[n]) == 0)
                found = command;
        }
        if (found == NULL) {
            // It loaded, and no image states this name as its own.
            printf("link kind=id name=%s loaded=yes identity=other\n", names[n]);
            continue;
        }
        printf("link kind=id name=%s", names[n]);
        print_version("current", found->dylib.current_version);
        print_version("compatibility", found->dylib.compatibility_version);
        printf("\n");
    }
    fflush(stdout);
    return 0;
}
