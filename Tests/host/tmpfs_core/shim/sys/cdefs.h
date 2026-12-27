/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What xnu's headers and vfs_unicode.c take from the kernel's own <sys/cdefs.h>. */

#pragma once

#include_next <sys/cdefs.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define __single
#define __unsafe_forge_single(type, value) ((type)(value))
#define __unsafe_indexable
#define __counted_by(n)
#define __sized_by(n)
#define __unused __attribute__((unused))
#ifndef __BEGIN_DECLS
#define __BEGIN_DECLS
#define __END_DECLS
#endif
