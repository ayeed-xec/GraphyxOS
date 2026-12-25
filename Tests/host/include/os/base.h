/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Why: the Apple SDK's <os/base.h> is absent on a Linux host, and the
 * CoreEntitlements headers need only its enum macros and printf annotation,
 * so host suites reach this through -idirafter and the SDK still wins on
 * macOS. Bounds attributes come from ptrcheck.h, which defines them empty
 * without -fbounds-safety. Kernel/xnu stays pristine (ADR-10).
 */
#ifndef _COMPAT_OS_BASE_H
#define _COMPAT_OS_BASE_H

#include <ptrcheck.h>
#include <stdint.h>

#ifndef __printflike
#define __printflike(_a, _b) __attribute__((__format__(__printf__, _a, _b)))
#endif

/*
 * A fixed-underlying-type enum whose name is usable without the tag, the
 * documented OS_ENUM interface; the use site's trailing semicolon closes the
 * definition.
 */
#ifndef OS_ENUM
#define OS_ENUM(_name, _type, ...)                                                                 \
    __extension__ typedef enum _name : _type { __VA_ARGS__ } _name, _name##_t
#endif

#ifndef OS_CLOSED_ENUM
#define OS_CLOSED_ENUM(_name, _type, ...) OS_ENUM(_name, _type, __VA_ARGS__)
#endif

#endif /* _COMPAT_OS_BASE_H */
