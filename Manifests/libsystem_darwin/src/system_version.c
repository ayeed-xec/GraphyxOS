/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The version of the running system, as numbers (Docs/spec/libsystem_darwin.md).
 * It is the kernel's kern.osproductversion, which launchd sets once at boot, so a
 * process that the kernel gives another version to sees that one.
 */

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <sys/sysctl.h>
#include <sys/types.h>

struct os_system_version_s {
    unsigned int major;
    unsigned int minor;
    unsigned int patch;
};

extern int os_system_version_get_current_version(struct os_system_version_s *version);

/* One to three decimal numbers with a dot between them, and nothing else. */
static bool parse_version(const char *text, struct os_system_version_s *version)
{
    unsigned int numbers[3] = {0, 0, 0};

    for (size_t i = 0; i < 3; i++) {
        if (*text < '0' || *text > '9') {
            return false;
        }
        while (*text >= '0' && *text <= '9') {
            unsigned int digit = (unsigned int)(*text++ - '0');

            if (numbers[i] > (UINT_MAX - digit) / 10) {
                return false;
            }
            numbers[i] = numbers[i] * 10 + digit;
        }
        if (*text == '\0') {
            *version = (struct os_system_version_s){numbers[0], numbers[1], numbers[2]};
            return true;
        }
        if (*text++ != '.') {
            return false;
        }
    }
    return false;
}

__attribute__((visibility("default"))) int
os_system_version_get_current_version(struct os_system_version_s *version)
{
    char text[48]; /* the size of the kernel's own buffer */
    size_t size = sizeof(text);

    if (sysctlbyname("kern.osproductversion", text, &size, NULL, 0) != 0) {
        return -1;
    }
    /* The string is empty until launchd has set it. */
    if (size == 0 || text[size - 1] != '\0' || !parse_version(text, version)) {
        errno = ENOENT;
        return -1;
    }
    return 0;
}
