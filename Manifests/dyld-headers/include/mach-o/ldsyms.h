/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * <mach-o/ldsyms.h>: the link-editor-defined symbols for a Mach-O header.
 * Written from the published cctools header as described in
 * Docs/spec/mach-o-ldsyms.md.
 */

#ifndef _MACHO_LDSYMS_H_
#define _MACHO_LDSYMS_H_

#include <mach-o/loader.h>

#ifdef __LP64__
#define _MH_EXECUTE_SYM "__mh_execute_header"
#define MH_EXECUTE_SYM "_mh_execute_header"
extern const struct mach_header_64 _mh_execute_header;

#define _MH_BUNDLE_SYM "__mh_bundle_header"
#define MH_BUNDLE_SYM "_mh_bundle_header"
extern const struct mach_header_64 _mh_bundle_header;

#define _MH_DYLIB_SYM "__mh_dylib_header"
#define MH_DYLIB_SYM "_mh_dylib_header"
extern const struct mach_header_64 _mh_dylib_header;

#define _MH_DYLINKER_SYM "__mh_dylinker_header"
#define MH_DYLINKER_SYM "_mh_dylinker_header"
extern const struct mach_header_64 _mh_dylinker_header;
#else
#define _MH_EXECUTE_SYM "__mh_execute_header"
#define MH_EXECUTE_SYM "_mh_execute_header"
extern const struct mach_header _mh_execute_header;

#define _MH_BUNDLE_SYM "__mh_bundle_header"
#define MH_BUNDLE_SYM "_mh_bundle_header"
extern const struct mach_header _mh_bundle_header;

#define _MH_DYLIB_SYM "__mh_dylib_header"
#define MH_DYLIB_SYM "_mh_dylib_header"
extern const struct mach_header _mh_dylib_header;

#define _MH_DYLINKER_SYM "__mh_dylinker_header"
#define MH_DYLINKER_SYM "_mh_dylinker_header"
extern const struct mach_header _mh_dylinker_header;
#endif

#endif /* _MACHO_LDSYMS_H_ */
