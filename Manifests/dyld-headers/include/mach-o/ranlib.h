/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <mach-o/ranlib.h>: names of the archive table-of-contents
 * members dyld's mach_o Archive and ArchiveWriter recognise. Written from
 * dyld's own sources as described in Docs/spec/mach-o-ranlib.md.
 */

#ifndef _MACH_O_RANLIB_H_
#define _MACH_O_RANLIB_H_

#define SYMDEF "__.SYMDEF"
#define SYMDEF_SORTED "__.SYMDEF SORTED"
#define SYMDEF_64 "__.SYMDEF_64"
#define SYMDEF_64_SORTED "__.SYMDEF_64 SORTED"

#define RANLIBMAG "__.SYMDEF"

#endif /* _MACH_O_RANLIB_H_ */
