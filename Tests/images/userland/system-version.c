/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The system version that init.c gave the kernel, read as text and as numbers
 * (Docs/spec/libsystem_darwin.md). Only process 1 may set it, and only once.
 */

#include <errno.h>
#include <string.h>
#include <sys/sysctl.h>

#include "check.h"

struct os_system_version_s {
    unsigned int major;
    unsigned int minor;
    unsigned int patch;
};

int os_system_version_get_current_version(struct os_system_version_s *version);

int main(void)
{
    struct os_system_version_s version = {0, 0, 0};
    char text[48] = "";
    size_t size = sizeof(text);

    setvbuf(stdout, NULL, _IOLBF, 0);
    CHECK(sysctlbyname("kern.osproductversion", text, &size, NULL, 0) == 0);
    CHECK(strcmp(text, "26.5") == 0);
    CHECK(os_system_version_get_current_version(&version) == 0);
    CHECK(version.major == 26 && version.minor == 5 && version.patch == 0);
    CHECK(sysctlbyname("kern.osproductversion", NULL, NULL, "1.0", sizeof("1.0")) == -1 &&
          errno == EPERM);
    return finish("system-version");
}
