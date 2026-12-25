// SPDX-License-Identifier: APSL-2.0
// Copyright (c) 2011 Apple Inc.  All Rights Reserved.
// Portions Copyright (c) 2026 The GRAPHYX Authors
//
// Derived from objc4 runtime/Messengers.subproj/objc-msg-arm64.s.
//
// What changed for GRAPHYX:
//   * the cache constants and the packed mask come from our objc/isa.h;
//   * pointer authentication (arm64e), tagged pointers, restartable
//     ranges, the GETIMP/LOOKUP variants and the __LD,__compact_unwind
//     records are left out of this cut -- see Docs/design/15-foundation.md;
//   * a cache miss tail-branches to objc_msgSend_uncached, the C half of
//     the slow path (method-list search, resolution, forwarding), instead
//     of carrying its own register-save and lookUpImpOrForward call;
//   * objc_msgSendSuper (one superclass hop) and objc_msgSendSuper2 (the
//     class in objc_super2 is the class whose superclass is searched) are
//     kept; there is no objc_msgSend_fpret/objc_msgSend_stret on arm64
//     because AAPCS64 returns small structs in x0/x1 and large ones through
//     x8, so one entry point serves every return type.
//
// The cache protocol is Apple's HIGH_16 layout: class+16 holds
// (mask << 48) | buckets, a bucket is {imp, sel} and lookup walks backwards
// from sel & mask, wrapping at the first bucket.  The C runtime must keep
// cache_next(i, mask) == (i ? i - 1 : mask) and store a raw IMP (no pointer
// diversity) for this code to be correct.
/*
 * @APPLE_LICENSE_HEADER_START@
 *
 * Copyright (c) 2011 Apple Inc.  All Rights Reserved.
 *
 * This file contains Original Code and/or Modifications of Original Code
 * as defined in and that are subject to the Apple Public Source License
 * Version 2.0 (the 'License'). You may not use this file except in
 * compliance with the License. Please obtain a copy of the License at
 * http://www.opensource.apple.com/apsl/ and read it before using this
 * file.
 *
 * The Original Code and all software distributed under the License are
 * distributed on an 'AS IS' basis, WITHOUT WARRANTY OF ANY KIND, EITHER
 * EXPRESS OR IMPLIED, AND APPLE HEREBY DISCLAIMS ALL SUCH WARRANTIES,
 * INCLUDING WITHOUT LIMITATION, ANY WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE, QUIET ENJOYMENT OR NON-INFRINGEMENT.
 * Please see the License for the specific language governing rights and
 * limitations under the License.
 *
 * @APPLE_LICENSE_HEADER_END@
 */

#include <objc/isa.h>

#if defined(__arm64__) && defined(__LP64__)

#define CACHE 16 /* offsetof(struct objc_class, cache) */

/********************************************************************
 * ENTRY label / END_ENTRY label
 *
 * Mach-O global symbol; the label already carries the leading underscore
 * that the C name objc_msgSend acquires on Darwin.
 ********************************************************************/
.macro ENTRY label
    .text
    .p2align 4
    .globl \label
\label:
.endmacro

.macro END_ENTRY label
.endmacro

/********************************************************************
 * CacheLookup tag
 *
 * Takes:  x1  = selector
 *         x16 = class to search
 * Kills:  x9, x10, x11, x12, x13, x14, x17
 *
 * On a hit, branches to the IMP with the argument registers untouched.
 * On a miss, tail-branches to objc_msgSend_uncached with x16 still class.
 ********************************************************************/
.macro CacheLookup tag
    ldr x11, [x16, #CACHE]              // mask << 48 | buckets
    and x10, x11, #0x0000ffffffffffff   // buckets
    lsr x9, x11, #48                    // mask
    and x12, x1, x9                     // hash = sel & mask
    add x12, x10, x12, lsl #4           // bucket = buckets + hash * 16
    add x14, x9, #1                     // slots left to probe

Lscan_\tag:
    ldp x17, x13, [x12]                 // x17 = imp, x13 = sel
    cmp x13, x1
    b.eq Lhit_\tag
    cbz x13, Lmiss_\tag                 // an empty bucket ends the probe
    subs x14, x14, #1
    b.eq Lmiss_\tag
    cmp x12, x10
    b.ne Lstep_\tag
    add x12, x10, x9, lsl #4            // wrap to the last bucket
    b Lscan_\tag

Lstep_\tag:
    sub x12, x12, #16
    b Lscan_\tag

Lhit_\tag:
    br x17

Lmiss_\tag:
    b _objc_msgSend_uncached
.endmacro

/********************************************************************
 * id objc_msgSend(id self, SEL _cmd, ...)
 ********************************************************************/
ENTRY _objc_msgSend
    cbz x0, Lnil_objc_msgSend
    ldr x13, [x0]                       // raw isa
    and x16, x13, #ISA_MASK             // class
    CacheLookup msgSend

Lnil_objc_msgSend:
    mov x0, #0
    ret
END_ENTRY _objc_msgSend

/********************************************************************
 * id objc_msgSendSuper(struct objc_super *super, SEL _cmd, ...)
 *
 * struct objc_super { id receiver; Class super_class; }
 ********************************************************************/
ENTRY _objc_msgSendSuper
    ldr x16, [x0, #8]                   // class to search
    ldr x0, [x0]                        // real receiver
    cbz x0, Lnil_objc_msgSendSuper
    CacheLookup msgSendSuper

Lnil_objc_msgSendSuper:
    mov x0, #0
    ret
END_ENTRY _objc_msgSendSuper

/********************************************************************
 * id objc_msgSendSuper2(struct objc_super2 *super, SEL _cmd, ...)
 *
 * The class in objc_super2 is the class whose superclass is searched.
 ********************************************************************/
ENTRY _objc_msgSendSuper2
    ldr x16, [x0, #8]
    ldr x16, [x16, #8]                  // superclass of the named class
    ldr x0, [x0]                        // real receiver
    cbz x0, Lnil_objc_msgSendSuper2
    CacheLookup msgSendSuper2

Lnil_objc_msgSendSuper2:
    mov x0, #0
    ret
END_ENTRY _objc_msgSendSuper2

.subsections_via_symbols

#endif /* __arm64__ && __LP64__ */
