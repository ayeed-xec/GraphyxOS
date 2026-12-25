/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room declarations libdarwin's sources rely on that the pinned header
 * trees do not provide. variant.c tests the bool _os_xbs_chrooted, which no
 * pinned header declares (libpthread declares the same extern in its prefix
 * header, ADR-122). libdarwin also builds with the libtrace crash format
 * enabled (its internal.h defines it after variant.c has already included
 * <os/stdlib.h>), so the macro is set here, before any header.
 */
#ifndef DARWIN_INTERNAL_PREFIX_H
#define DARWIN_INTERNAL_PREFIX_H

#ifndef OS_CRASH_ENABLE_EXPERIMENTAL_LIBTRACE
#define OS_CRASH_ENABLE_EXPERIMENTAL_LIBTRACE 1
#endif

/* os/assumes.h uses kern_return_t without including its header. */
#include <mach/kern_return.h>

/* True when the process is chrooted, the flag variant.c tests. */
extern _Bool _os_xbs_chrooted;

#endif
