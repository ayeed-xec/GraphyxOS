/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#pragma once

#define OS_ASSUME(x) ((void)(x))
#define OS_FALLTHROUGH __attribute__((fallthrough))
#define __improbable(x) __builtin_expect(!!(x), 0)
#define __probable(x) __builtin_expect(!!(x), 1)
