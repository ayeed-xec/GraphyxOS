/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * SDK <mach-o/nlist.h>: the pinned xnu nlist.h (staged as
 * <mach-o/nlist_xnu.h>) plus N_COLD_FUNC, the n_desc bit dyld's
 * mach_o/NListSymbolTable.cpp reads and its writer sets, defined by
 * newer cctools nlist.h files. Written from the published cctools
 * header as described in Docs/spec/mach-o-sdk-compat.md.
 */

#ifndef _MACHO_NLIST_OVERLAY_H_
#define _MACHO_NLIST_OVERLAY_H_

#include <mach-o/nlist_xnu.h>

#ifndef N_COLD_FUNC
#define N_COLD_FUNC 0x0400
#endif

#endif /* _MACHO_NLIST_OVERLAY_H_ */
