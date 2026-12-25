/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The two @"..." literals the check reads, compiled by the host clang as plain
 * Objective-C: no Foundation, no Apple libobjc, no message sends. The only
 * symbol this object leaves undefined is __CFConstantStringClassReference, which
 * the linked CoreFoundation/Foundation objects define.
 *
 * The functions return the addresses rather than the NSString type so the file
 * needs no interface declaration at all; the caller casts to CFStringRef.
 */
const void *cf_string_test_ascii_literal(void)
{
    return (const void *)@"hello";
}

/* "héllo→": the arrow is outside MacRoman, so clang should pick the UTF-16
 * 0x7d0 form instead of the 8-bit 0x7c8 one; main.c asserts the observed form. */
const void *cf_string_test_utf8_literal(void)
{
    return (const void *)@"héllo→";
}
