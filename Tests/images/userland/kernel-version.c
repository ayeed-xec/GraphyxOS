/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the kernel says it is (ADR-840). A program asks with uname(3) or sysctl(3) and gets the
 * names and the release of the Darwin that macOS 26.5 has; the long version string, which is for
 * people, says who built the kernel and from which version of Apple's source.
 */

#include <string.h>
#include <sys/sysctl.h>
#include <sys/utsname.h>

#include "check.h"

#define RELEASE "25.5.0"
#define BANNER "Darwin Kernel Version " RELEASE ": "
#define BUILD "; GRAPHYX:xnu-12377.121.6~1/"

static int read_string(const char *name, char *value, size_t size)
{
    memset(value, 0, size);
    size -= 1;
    return sysctlbyname(name, value, &size, NULL, 0) == 0;
}

int main(void)
{
    struct utsname names;
    char value[512];

    CHECK(uname(&names) == 0);
    CHECK(strcmp(names.sysname, "Darwin") == 0);
    CHECK(strcmp(names.release, RELEASE) == 0);
    CHECK(strncmp(names.version, BANNER, strlen(BANNER)) == 0);
    CHECK(strstr(names.version, BUILD) != NULL);
#if defined(__x86_64__)
    CHECK(strcmp(names.machine, "x86_64") == 0);
#else
    CHECK(strcmp(names.machine, "arm64") == 0);
#endif

    CHECK(read_string("kern.ostype", value, sizeof(value)) && strcmp(value, "Darwin") == 0);
    CHECK(read_string("kern.osrelease", value, sizeof(value)) && strcmp(value, RELEASE) == 0);
    CHECK(read_string("kern.version", value, sizeof(value)) && strcmp(value, names.version) == 0);
    printf("kernel-version: %s %s\n", names.sysname, names.release);
    return finish("kernel-version");
}
