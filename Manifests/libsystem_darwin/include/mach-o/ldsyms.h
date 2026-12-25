/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room mach-o/ldsyms.h. The pinned trees ship no copy (it comes from
 * cctools, which is not vendored); os/linker_set.h includes it for the one
 * symbol cctools declares there, the executable's Mach-O header.
 */

#ifndef _MACHO_LDSYMS_H_
#define _MACHO_LDSYMS_H_

#include <mach-o/loader.h>

extern const struct mach_header _mh_execute_header;

#endif
