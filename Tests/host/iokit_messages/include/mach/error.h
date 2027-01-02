// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#pragma once
#include <mach/mach.h>
typedef kern_return_t mach_error_t;
#define err_system(x) ((int)((((unsigned)(x)) & 0x3f) << 26))
#define err_sub(x) (((x) & 0xfff) << 14)
