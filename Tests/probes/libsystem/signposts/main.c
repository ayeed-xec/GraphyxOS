// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "../../probe.h"

#include <dlfcn.h>
#include <os/log.h>
#include <os/signpost.h>
#include <sys/sysctl.h>

// Declared as the Swift runtime declares it (stdlib/public/stubs/Availability.mm).
struct version {
    unsigned int major, minor, patch;
};

static void owner(const char *name)
{
    void *address = dlsym(RTLD_DEFAULT, name);
    Dl_info info;

    if (address == NULL || dladdr(address, &info) == 0)
        probe_note("owner", "name=%s found=0", name);
    else
        probe_note("owner", "name=%s found=1 library=%s", name, info.dli_fname);
}

static void system_version(void)
{
    int (*get)(struct version *) =
        (int (*)(struct version *))dlsym(RTLD_DEFAULT, "os_system_version_get_current_version");
    struct version version = {7, 7, 7};
    char text[64] = "";
    size_t size = sizeof(text);

    sysctlbyname("kern.osproductversion", text, &size, NULL, 0);
    if (get == NULL) {
        probe_note("version", "found=0 sysctl=%s", text);
        return;
    }
    int result = get(&version);
    probe_note("version", "found=1 ret=%d numbers=%u.%u.%u sysctl=%s", result, version.major,
               version.minor, version.patch, text);
}

static void identifiers(const char *name, os_log_t log)
{
    int object = 0;
    os_signpost_id_t first = os_signpost_id_generate(log);
    os_signpost_id_t second = os_signpost_id_generate(log);
    os_signpost_id_t pointer = os_signpost_id_make_with_pointer(log, &object);

    probe_note("identifiers", "log=%s enabled=%d null=%d second-minus-first=%lld pointer-is=%s",
               name, os_signpost_enabled(log), first == OS_SIGNPOST_ID_NULL,
               (long long)(second - first),
               pointer == OS_SIGNPOST_ID_NULL                    ? "null"
               : pointer == (os_signpost_id_t)(uintptr_t)&object ? "address"
                                                                 : "other");
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    owner("os_system_version_get_current_version");
    owner("os_signpost_enabled");
    owner("os_signpost_id_generate");
    owner("os_signpost_id_make_with_pointer");
    owner("_os_signpost_emit_with_name_impl");
    system_version();
    identifiers("created", os_log_create("org.graphyx.probe", "signposts"));
    identifiers("default", OS_LOG_DEFAULT);
    identifiers("disabled", OS_LOG_DISABLED);
    return 0;
}
