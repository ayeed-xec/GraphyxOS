/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What CommonCrypto uses of dyld: which system a program was built for. */
#pragma once

#include <stdbool.h>

#define dyld_fall_2017_os_versions 0

static inline bool dyld_program_sdk_at_least(int version)
{
    (void)version;
    return true;
}
