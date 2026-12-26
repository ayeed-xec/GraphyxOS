/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * _availability_version_check(): what `if (@available(...))` and
 * __builtin_available() ask at run time, through compiler-rt. Each entry names
 * a platform and the version of it the code needs; entries for platforms the
 * program does not run as do not matter.
 */

#include <Availability.h>
#include <mach-o/dyld_priv.h>
#include <stdbool.h>
#include <stdint.h>

/* This library is part of the system whose version it states: X.Y.Z in the
 * form 0xXXXXYYZZ, from the decimal XXYYZZ it is built for. */
#define DECIMAL __MAC_OS_X_VERSION_MIN_REQUIRED
#define SYSTEM_VERSION                                                                             \
    ((uint32_t)(DECIMAL / 10000) << 16 | (uint32_t)(DECIMAL / 100 % 100) << 8 |                    \
     (uint32_t)(DECIMAL % 100))

_Static_assert(DECIMAL >= 260000, "built for the system it is part of");

extern bool _availability_version_check(uint32_t count, dyld_build_version_t versions[]);

__attribute__((visibility("default"))) bool
_availability_version_check(uint32_t count, dyld_build_version_t versions[])
{
    dyld_platform_t platform = dyld_get_active_platform();

    for (uint32_t i = 0; i < count; i++) {
        if (versions[i].platform == platform) {
            return versions[i].version <= SYSTEM_VERSION;
        }
    }
    return true;
}
