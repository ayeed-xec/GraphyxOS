/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * FreeBSD's msun sources include <sys/limits.h>; Darwin spells the same
 * header <limits.h> (Docs/spec/libsystem_m-fpmath.md).
 */

#ifndef _SYS_LIMITS_H_
#define _SYS_LIMITS_H_

#include <limits.h>

#ifndef __INT_MAX
#define __INT_MAX INT_MAX
#endif

#endif /* _SYS_LIMITS_H_ */
