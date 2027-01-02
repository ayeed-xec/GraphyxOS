/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What Foundation's plain C sources use of libSystem. Tools/ci/check-arch.sh compiles them with
 * nothing but the seam, System/surface.h, which names every function they may call; the build
 * of the framework and the host suites have the C library's own headers for the same functions.
 */

#ifndef FOUNDATION_LIBSYSTEM_H
#define FOUNDATION_LIBSYSTEM_H

#if __has_include(<System/surface.h>)
#include <System/surface.h>
#else
#include <stdlib.h>
#include <string.h>
#endif

#endif /* FOUNDATION_LIBSYSTEM_H */
