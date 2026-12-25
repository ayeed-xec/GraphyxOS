// SPDX-License-Identifier: APSL-2.0
// Copyright (c) 1999-2007 Apple Inc.  All Rights Reserved.
// Portions Copyright (c) 2026 The GRAPHYX Authors
//
// Derived from objc4 runtime/Messengers.subproj/objc-msg-x86_64.s.
//
// What changed for GRAPHYX:
//   * the isa and cache constants come from our objc/isa.h;
//   * pointer authentication, restartable ranges and the compact-unwind
//     records are left out of this cut;
//   * the probe uses the capacity counter from class->cache.mask instead
//     of a sentinel bucket, so the runtime needs neither a CACHE_END_MARKER
//     write nor the double-wrap trampoline; an empty sel still ends a scan;
//   * a cache miss tail-branches to objc_msgSend_uncached (normal, fpret,
//     super) or objc_msgSend_stret_uncached (struct return), the C half of
//     the slow path;
//   * objc_msgSend_fpret (x87 long double) and objc_msgSend_stret (struct
//     larger than 16 bytes) are kept because the x86_64 ABI needs both;
//     the *_stret variants of Super and Super2 are not in this cut.
//
// The cache layout is Apple's OUTLINED one: class+16 is the bucket array
// pointer, class+24 is the 32-bit mask, and a bucket is {sel, imp} with the
// IMP stored XORed with the isa.  The C runtime must keep that encoding and
// insert forward (cache_next(i, mask) == (i + 1) & mask) for this code to be
// correct.
/*
 * @APPLE_LICENSE_HEADER_START@
 *
 * Copyright (c) 1999-2007 Apple Inc.  All Rights Reserved.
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

#if defined(__x86_64__)

#define CACHE_BUCKETS 16 /* class->cache.buckets */
#define CACHE_MASK 24    /* class->cache.mask */

/********************************************************************
 * CacheLookup insn
 *
 * Takes:  %r10 = class to search
 *         the selector argument of the entry point
 * Kills:  %rax, %r11
 *
 * On a hit, jumps to the IMP with every argument register untouched.
 * The IMP is expected in the second word of the bucket, XORed with %r10.
 * On a miss, jumps to the C slow path named by the caller.
 ********************************************************************/
.macro CacheLookup sel32, sel64, miss
    movl    CACHE_MASK(%r10), %eax
    andl    \sel32, %eax
    shlq    $4, %rax
    addq    CACHE_BUCKETS(%r10), %rax
    movl    CACHE_MASK(%r10), %r11d
    incl    %r11d

Lscan\@:
    cmpq    \sel64, (%rax)
    je      Lhit\@
    cmpq    $0, (%rax)
    je      Lmiss\@
    addq    $16, %rax
    decl    %r11d
    jnz     Lscan\@

Lmiss\@:
    jmp     \miss

Lhit\@:
    movq    8(%rax), %r11
    xorq    %r10, %r11
    jmp     *%r11
.endmacro

/********************************************************************
 * id objc_msgSend(id self, SEL _cmd, ...)
 ********************************************************************/
.globl _objc_msgSend
.p2align 4
_objc_msgSend:
    testq   %rdi, %rdi
    jz      Lnil_msgSend
    movq    (%rdi), %r10
    movq    $ISA_MASK, %r11
    andq    %r11, %r10
    CacheLookup %esi, %rsi, _objc_msgSend_uncached

Lnil_msgSend:
    xorl    %eax, %eax
    xorps   %xmm0, %xmm0
    ret

/********************************************************************
 * long double objc_msgSend_fpret(id self, SEL _cmd, ...)
 *
 * x86_64 returns long double in st(0); the IMP still receives the
 * ordinary argument registers.
 ********************************************************************/
.globl _objc_msgSend_fpret
.p2align 4
_objc_msgSend_fpret:
    testq   %rdi, %rdi
    jz      Lnil_msgSend_fpret
    movq    (%rdi), %r10
    movq    $ISA_MASK, %r11
    andq    %r11, %r10
    CacheLookup %esi, %rsi, _objc_msgSend_uncached

Lnil_msgSend_fpret:
    fldz
    ret

/********************************************************************
 * void objc_msgSend_stret(void *ret, id self, SEL _cmd, ...)
 *
 * The hidden struct-return address is in %rdi, the receiver in %rsi and
 * the selector in %rdx.
 ********************************************************************/
.globl _objc_msgSend_stret
.p2align 4
_objc_msgSend_stret:
    testq   %rsi, %rsi
    jz      Lnil_msgSend_stret
    movq    (%rsi), %r10
    movq    $ISA_MASK, %r11
    andq    %r11, %r10
    CacheLookup %edx, %rdx, _objc_msgSend_stret_uncached

Lnil_msgSend_stret:
    movq    %rdi, %rax
    ret

/********************************************************************
 * id objc_msgSendSuper(struct objc_super *super, SEL _cmd, ...)
 *
 * struct objc_super { id receiver; Class super_class; }
 ********************************************************************/
.globl _objc_msgSendSuper
.p2align 4
_objc_msgSendSuper:
    movq    8(%rdi), %r10               /* class to search */
    movq    (%rdi), %rdi                /* real receiver */
    testq   %rdi, %rdi
    jz      Lnil_msgSendSuper
    CacheLookup %esi, %rsi, _objc_msgSend_uncached

Lnil_msgSendSuper:
    xorl    %eax, %eax
    xorps   %xmm0, %xmm0
    ret

/********************************************************************
 * id objc_msgSendSuper2(struct objc_super *super, SEL _cmd, ...)
 *
 * The class in objc_super is the class whose superclass is searched.
 ********************************************************************/
.globl _objc_msgSendSuper2
.p2align 4
_objc_msgSendSuper2:
    movq    8(%rdi), %r10
    movq    8(%r10), %r10               /* superclass of the named class */
    movq    (%rdi), %rdi                /* real receiver */
    testq   %rdi, %rdi
    jz      Lnil_msgSendSuper2
    CacheLookup %esi, %rsi, _objc_msgSend_uncached

Lnil_msgSendSuper2:
    xorl    %eax, %eax
    xorps   %xmm0, %xmm0
    ret

.subsections_via_symbols

#endif /* __x86_64__ */
