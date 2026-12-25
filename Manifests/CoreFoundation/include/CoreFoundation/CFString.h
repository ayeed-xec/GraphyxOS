/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CFString — the string object behind Foundation's `NSString *const` symbols.
 *
 * What exists:
 *   - reading the exact 32-byte `__cfstring` object clang emits for @"..."
 *     literals, in both the 8-bit (0x7c8) and UTF-16 (0x7d0) forms;
 *   - creating immutable strings from UTF-8, ASCII, MacRoman and UTF-16 bytes,
 *     with a real reference count for the created ones;
 *   - length, C-string conversion in the four encodings, comparison and the
 *     Darwin hash, so a literal and a created string of the same characters
 *     compare and hash alike.
 *
 * What does not exist yet: mutable strings, ranges beyond whole-string
 * comparison (CFStringCompareWithOptions accepts one), allocators, UTF-32,
 * locale-aware or numeric comparison, and any locking. Those are not promised
 * by this seed and their encodings fall back to kCFStringEncodingInvalidId or a
 * false return rather than pretending.
 *
 * The constant object. clang emits, on every 64-bit Darwin target:
 *
 *     %struct.__NSConstantString_tag = type { ptr, i32, ptr, i64 }
 *
 * with the isa relocation pointing at `__CFConstantStringClassReference`, flags
 * at byte 8 (0x7c8 for 8-bit bytes, 0x7d0 for UTF-16 units), the bytes pointer
 * at byte 16 and the length at byte 24. The structure is 32 bytes with 8-byte
 * alignment. Verified with:
 *
 *     clang -target arm64-graphyx-darwin -x objective-c -S -emit-llvm ...
 *     otool -s __DATA __cfstring ...
 *     nm -m ...
 *
 * (The 32-bit form has a different order — flags and length both 32-bit before
 * the bytes pointer — and is not a target of this tree.)
 */
#ifndef COREFOUNDATION_CFSTRING_H
#define COREFOUNDATION_CFSTRING_H

#include "CFBase.h"

/*
 * The encoding values match Darwin's, so a binary that hard-codes them works.
 * Only these are understood; anything else is rejected explicitly.
 */
enum {
    kCFStringEncodingMacRoman = 0x00000000,
    kCFStringEncodingUTF16 = 0x00000100,
    kCFStringEncodingASCII = 0x00000600,
    kCFStringEncodingUTF8 = 0x08000100,
    kCFStringEncodingUTF16BE = 0x10000100,
    kCFStringEncodingUTF16LE = 0x14000100
};

#define kCFStringEncodingInvalidId ((CFStringEncoding)0xffffffffU)

typedef uint32_t CFStringCompareFlags;

enum {
    kCFCompareCaseInsensitive = 1,
    kCFCompareBackwards = 4,
    kCFCompareAnchored = 8,
    kCFCompareNonliteral = 16,
    kCFCompareLocalized = 32,
    kCFCompareNumerically = 64,
    kCFCompareDiacriticInsensitive = 128,
    kCFCompareWidthInsensitive = 256,
    kCFCompareForcedOrdering = 512
};

typedef CFIndex CFComparisonResult;

enum { kCFCompareLessThan = -1, kCFCompareEqualTo = 0, kCFCompareGreaterThan = 1 };

/*
 * The layout of one entry in __DATA,__cfstring. `reserved` is the four bytes of
 * padding clang puts between the 32-bit flags and the 8-byte bytes pointer; it
 * is not a value this framework uses. The static assertions in CFString.c pin
 * every offset so a compiler change fails the build instead of the app.
 */
struct __CFConstString {
    const void *isa;
    uint32_t flags;
    uint32_t reserved;
    const void *bytes;
    int64_t length;
};

enum {
    /* 8-bit bytes; `length` is the byte count. */
    kCFConstStringFlagsEightBit = 0x7c8,
    /* UTF-16 code units; `length` is the unit count. */
    kCFConstStringFlagsUTF16 = 0x7d0,
    /* The one flags bit interpreted here: set means 8-bit bytes. */
    kCFConstStringIsEightBitMask = 0x8
};

/*
 * The Objective-C class object a literal's isa points at. It is defined weakly
 * by CoreFoundation, so a program that links only this framework still resolves
 * its literals, and strongly by Frameworks/Foundation/src/NSString.c, which is
 * the definition a linked Foundation program gets. The layout is the classic
 * objc2 class_t shape, recorded in Foundation/NSString.h; nothing dispatches
 * messages through it yet (see that header).
 */
struct objc_class;
extern struct objc_class __CFConstantStringClassReference;

/* Copies the bytes; the caller keeps ownership of its buffer. */
extern CFStringRef CFStringCreateWithCString(CFAllocatorRef allocator, const char *cString,
                                             CFStringEncoding encoding);
extern CFStringRef CFStringCreateWithBytes(CFAllocatorRef allocator, const uint8_t *bytes,
                                           CFIndex numBytes, CFStringEncoding encoding,
                                           Boolean isExternalRepresentation);

/* Length in UTF-16 code units, which is what an NSString's -length reports. */
extern CFIndex CFStringGetLength(CFStringRef string);

/*
 * CF's answer, not Unicode's worst case: 3 bytes per unit for UTF-8, one for
 * the single-byte encodings and two for the UTF-16 ones. A buffer that size is
 * checked on every use, and CFStringGetCString still refuses one that is short.
 */
extern CFIndex CFStringGetMaximumSizeForEncoding(CFIndex length, CFStringEncoding encoding);

/* Writes the string and a terminating NUL; false if it does not fit or cannot
 * be represented in the requested encoding. */
extern Boolean CFStringGetCString(CFStringRef string, char *buffer, CFIndex bufferSize,
                                  CFStringEncoding encoding);

/*
 * The stored bytes when they already are the requested encoding, otherwise
 * NULL. A 16-bit constant string therefore has no UTF-8 pointer: converting it
 * needs storage this framework does not own (CFStringGetCString copies).
 */
extern const char *CFStringGetCStringPtr(CFStringRef string, CFStringEncoding encoding);

/*
 * The default comparison is by UTF-16 code unit, which is the order CF uses for
 * ASCII and the BMP. kCFCompareCaseInsensitive folds ASCII A-Z only;
 * kCFCompareBackwards is honoured. The numerically/diacritic/width/localized
 * flags are ignored and forced ordering is not promised — callers that need
 * them get the default order, which is still a total order.
 */
extern CFComparisonResult CFStringCompare(CFStringRef string1, CFStringRef string2,
                                          CFStringCompareFlags compareOptions);
extern CFComparisonResult CFStringCompareWithOptions(CFStringRef string1, CFStringRef string2,
                                                     CFRange rangeToCompare,
                                                     CFStringCompareFlags compareOptions);

/*
 * Darwin's CFString hash, including its sampling of strings over 96 units.
 * Measured against the host's CoreFoundation, e.g. "hello" is 0x1045a366f139
 * and UTF-16 "héllo" is 0x1056daa60e3d; Tests/apps/cf-string pins both.
 */
extern CFHashCode CFStringHash(CFStringRef string);
extern CFHashCode CFHash(CFTypeRef cf);

extern CFTypeID CFStringGetTypeID(void);

/*
 * GRAPHYX extension, not an Apple API: the number of created (non-constant)
 * strings alive right now. It exists so a test can prove that a release frees
 * exactly once without interposing free(); it is not a count of references.
 */
extern CFIndex CFStringGetLiveCount(void);

#endif /* COREFOUNDATION_CFSTRING_H */
