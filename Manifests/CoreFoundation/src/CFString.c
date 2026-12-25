/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CFString — Darwin's constant-string ABI plus an immutable string we own.
 *
 * THE CONSTANT FORM. No object is created for @"...": clang emits a 32-byte
 * struct into __DATA,__cfstring whose isa relocation names
 * __CFConstantStringClassReference. The layout, verified against clang's IR
 * (`type { ptr, i32, ptr, i64 }`) and against a linked macOS binary, is:
 *
 *     offset  0  const void *isa
 *     offset  8  uint32_t flags        0x7c8 eight-bit, 0x7d0 UTF-16
 *     offset 12  uint32_t reserved     compiler padding
 *     offset 16  const void *bytes     bytes or UTF-16 code units
 *     offset 24  int64_t length        byte count or unit count
 *
 * The static assertions below fail the build if a compiler ever moves a field,
 * which is the point: reading the wrong offset turns an app's key comparison
 * into garbage instead of a link error.
 *
 * THE CREATED FORM. CFStringCreateWith* allocates one malloc block holding the
 * header, a NUL-terminated UTF-8 copy and a NUL-terminated UTF-16 copy. Both
 * copies are kept so -UTF8String (the Foundation bridge) can return a stable
 * pointer and length/hash/compare never have to decode twice. A 32-bit
 * reference count lives in the header; constant strings are never counted and
 * never freed.
 *
 * Reference counting is not atomic. This substrate is not thread-safe.
 */
#include "../include/CoreFoundation/CFString.h"

#include <System/surface.h>

/*
 * The classic objc2 class_t shape. Kept byte-for-byte identical to
 * Foundation/NSString.h (which documents the same struct for the runtime);
 * CoreFoundation duplicates it rather than including a Foundation header,
 * because the dependency runs the other way. Nothing dispatches through a
 * method table yet — that is B-A's objc4 job.
 */
struct objc_class {
    const struct objc_class *isa;
    const struct objc_class *superclass;
    const char *name;
    long version;
    unsigned long info;
    long instance_size;
    void *ivars;
    const void *methods;
    void *cache;
    void *protocols;
};

/* The created-object header. Only this file defines its contents. */
struct __CFString {
    const void *isa;
    uint32_t flags;
    uint32_t refcount;
    CFIndex length;
    const char *utf8;
    size_t utf8_length;
    const uint16_t *chars;
};

_Static_assert(sizeof(void *) == 8, "the documented __cfstring layout is 64-bit");
_Static_assert(offsetof(struct __CFConstString, isa) == 0, "isa must be first");
_Static_assert(offsetof(struct __CFConstString, flags) == 8, "flags at byte 8");
_Static_assert(offsetof(struct __CFConstString, bytes) == 16, "bytes at byte 16");
_Static_assert(offsetof(struct __CFConstString, length) == 24, "length at byte 24");
_Static_assert(sizeof(struct __CFConstString) == 32, "a literal entry is 32 bytes");
_Static_assert(offsetof(struct objc_class, superclass) == 8, "class superclass second");
_Static_assert(offsetof(struct objc_class, name) == 16, "class name third");
_Static_assert(offsetof(struct objc_class, methods) == 56, "class methods eighth");

#define CF_STRING_TYPE_ID 1u

static CFIndex live_created;

/*
 * The weak fallback class object. Frameworks/Foundation/src/NSString.c defines
 * this symbol strongly with the NSString hierarchy and the real method list;
 * the linker keeps that one whenever Foundation is linked, which is every app.
 * A program that links CoreFoundation alone (the arch gate compiles it that way)
 * still gets a defined data symbol for the literal's isa relocation.
 */
static struct objc_class cf_constant_metaclass = {
    &cf_constant_metaclass,
    NULL,
    "NSConstantString",
    0,
    0x2u,
    (long)sizeof(struct objc_class),
    NULL,
    NULL,
    NULL,
    NULL,
};

__attribute__((weak)) struct objc_class __CFConstantStringClassReference = {
    &cf_constant_metaclass, NULL, "NSConstantString", 0, 0x1u, 32, NULL, NULL, NULL, NULL,
};

static struct objc_class cf_string_metaclass = {
    &cf_string_metaclass,
    NULL,
    "__NSCFString",
    0,
    0x2u,
    (long)sizeof(struct objc_class),
    NULL,
    NULL,
    NULL,
    NULL,
};

static struct objc_class cf_string_class = {
    &cf_string_metaclass,
    NULL,
    "__NSCFString",
    0,
    0x1u,
    (long)sizeof(struct __CFString),
    NULL,
    NULL,
    NULL,
    NULL,
};

/* MacRoman 0x80..0xFF to Unicode, the table CF's 8-bit storage implies. */
static const uint16_t macroman_high[128] = {
    0x00C4, 0x00C5, 0x00C7, 0x00C9, 0x00D1, 0x00D6, 0x00DC, 0x00E1, 0x00E0, 0x00E2, 0x00E4, 0x00E3,
    0x00E5, 0x00E7, 0x00E9, 0x00E8, 0x00EA, 0x00EB, 0x00ED, 0x00EC, 0x00EE, 0x00EF, 0x00F1, 0x00F3,
    0x00F2, 0x00F4, 0x00F6, 0x00F5, 0x00FA, 0x00F9, 0x00FB, 0x00FC, 0x2020, 0x00B0, 0x00A2, 0x00A3,
    0x00A7, 0x2022, 0x00B6, 0x00DF, 0x00AE, 0x00A9, 0x2122, 0x00B4, 0x00A8, 0x2260, 0x00C6, 0x00D8,
    0x221E, 0x00B1, 0x2264, 0x2265, 0x00A5, 0x00B5, 0x2202, 0x2211, 0x220F, 0x03C0, 0x222B, 0x00AA,
    0x00BA, 0x03A9, 0x00E6, 0x00F8, 0x00BF, 0x00A1, 0x00AC, 0x221A, 0x0192, 0x2248, 0x2206, 0x00AB,
    0x00BB, 0x2026, 0x00A0, 0x00C0, 0x00C3, 0x00D5, 0x0152, 0x0153, 0x2013, 0x2014, 0x201C, 0x201D,
    0x2018, 0x2019, 0x00F7, 0x25CA, 0x00FF, 0x0178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02,
    0x2021, 0x00B7, 0x201A, 0x201E, 0x2030, 0x00C2, 0x00CA, 0x00C1, 0x00CB, 0x00C8, 0x00CD, 0x00CE,
    0x00CF, 0x00CC, 0x00D3, 0x00D4, 0xF8FF, 0x00D2, 0x00DA, 0x00DB, 0x00D9, 0x0131, 0x02C6, 0x02DC,
    0x00AF, 0x02D8, 0x02D9, 0x02DA, 0x00B8, 0x02DD, 0x02DB, 0x02C7,
};

static uint16_t macroman_to_unicode(uint8_t byte)
{
    return byte < 0x80 ? (uint16_t)byte : macroman_high[byte - 0x80];
}

static int unicode_to_macroman(uint32_t scalar)
{
    int i;

    if (scalar < 0x80) {
        return (int)scalar;
    }
    for (i = 0; i < 128; i++) {
        if (macroman_high[i] == scalar) {
            return i + 0x80;
        }
    }
    return -1;
}

static bool is_constant(CFStringRef string)
{
    return ((const struct __CFConstString *)(const void *)string)->isa ==
           (const void *)&__CFConstantStringClassReference;
}

static struct __CFString *mutable_string(CFStringRef string)
{
    return (struct __CFString *)(uintptr_t)string;
}

static uint16_t string_unit(CFStringRef string, CFIndex index)
{
    const struct __CFConstString *constant = (const struct __CFConstString *)(const void *)string;

    if (is_constant(string)) {
        if ((constant->flags & kCFConstStringIsEightBitMask) != 0) {
            return macroman_to_unicode(((const uint8_t *)constant->bytes)[index]);
        }
        return ((const uint16_t *)constant->bytes)[index];
    }
    return mutable_string(string)->chars[index];
}

/*
 * UTF-8 -> UTF-16 code units. `units` may be NULL to count only. Rejects
 * overlong forms, surrogate code points and anything above U+10FFFF rather
 * than substituting U+FFFD: the caller (CFStringCreateWithBytes) reports the
 * bad input instead of silently changing it.
 */
static bool utf8_decode(const uint8_t *bytes, size_t count, uint16_t *units, size_t *unit_count)
{
    size_t i = 0;
    size_t n = 0;

    while (i < count) {
        uint32_t scalar;
        uint8_t lead = bytes[i++];

        if (lead < 0x80) {
            scalar = lead;
        }
        else if ((lead & 0xE0) == 0xC0) {
            uint8_t b1;

            if (i + 1 > count) {
                return false;
            }
            b1 = bytes[i++];
            if ((b1 & 0xC0) != 0x80) {
                return false;
            }
            scalar = ((uint32_t)(lead & 0x1F) << 6) | (uint32_t)(b1 & 0x3F);
            if (scalar < 0x80) {
                return false;
            }
        }
        else if ((lead & 0xF0) == 0xE0) {
            uint8_t b1;
            uint8_t b2;

            if (count - i < 2) {
                return false;
            }
            b1 = bytes[i++];
            b2 = bytes[i++];
            if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80) {
                return false;
            }
            scalar = ((uint32_t)(lead & 0x0F) << 12) | ((uint32_t)(b1 & 0x3F) << 6) |
                     (uint32_t)(b2 & 0x3F);
            if (scalar < 0x800 || (scalar >= 0xD800 && scalar <= 0xDFFF)) {
                return false;
            }
        }
        else if ((lead & 0xF8) == 0xF0) {
            uint8_t b1;
            uint8_t b2;
            uint8_t b3;

            if (count - i < 3) {
                return false;
            }
            b1 = bytes[i++];
            b2 = bytes[i++];
            b3 = bytes[i++];
            if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80) {
                return false;
            }
            scalar = ((uint32_t)(lead & 0x07) << 18) | ((uint32_t)(b1 & 0x3F) << 12) |
                     ((uint32_t)(b2 & 0x3F) << 6) | (uint32_t)(b3 & 0x3F);
            if (scalar < 0x10000 || scalar > 0x10FFFF) {
                return false;
            }
        }
        else {
            return false;
        }

        if (scalar >= 0x10000) {
            scalar -= 0x10000;
            if (units != NULL) {
                units[n] = (uint16_t)(0xD800 + (scalar >> 10));
                units[n + 1] = (uint16_t)(0xDC00 + (scalar & 0x3FF));
            }
            n += 2;
        }
        else {
            if (units != NULL) {
                units[n] = (uint16_t)scalar;
            }
            n += 1;
        }
    }
    if (unit_count != NULL) {
        *unit_count = n;
    }
    return true;
}

/* Bytes in the requested UTF-16 byte order to code units; rejects an odd
 * length and a surrogate that is not part of a pair. */
static bool utf16_decode(const uint8_t *bytes, size_t count, CFStringEncoding encoding,
                         uint16_t *units, size_t *unit_count)
{
    size_t i;
    size_t n;

    if ((count & 1u) != 0) {
        return false;
    }
    n = count / 2;
    for (i = 0; i < n; i++) {
        uint16_t unit;

        if (encoding == kCFStringEncodingUTF16BE) {
            unit = (uint16_t)(((uint16_t)bytes[2 * i] << 8) | bytes[2 * i + 1]);
        }
        else if (encoding == kCFStringEncodingUTF16LE) {
            unit = (uint16_t)(bytes[2 * i] | ((uint16_t)bytes[2 * i + 1] << 8));
        }
        else {
            memcpy(&unit, bytes + 2 * i, sizeof unit);
        }
        units[i] = unit;
    }
    for (i = 0; i < n; i++) {
        if (units[i] >= 0xD800 && units[i] <= 0xDBFF) {
            if (i + 1 >= n || units[i + 1] < 0xDC00 || units[i + 1] > 0xDFFF) {
                return false;
            }
            i++;
        }
        else if (units[i] >= 0xDC00 && units[i] <= 0xDFFF) {
            return false;
        }
    }
    if (unit_count != NULL) {
        *unit_count = n;
    }
    return true;
}

/* UTF-16 code units -> NUL-terminated UTF-8. The caller sizes the buffer at
 * three bytes per unit; a surrogate pair needs four bytes for two units. */
static size_t utf16_encode_utf8(const uint16_t *units, CFIndex length, char *out)
{
    CFIndex i;
    size_t o = 0;

    for (i = 0; i < length; i++) {
        uint32_t scalar = units[i];

        if (scalar >= 0xD800 && scalar <= 0xDBFF && i + 1 < length && units[i + 1] >= 0xDC00 &&
            units[i + 1] <= 0xDFFF) {
            scalar = 0x10000 + (((scalar - 0xD800) << 10) | (uint32_t)(units[i + 1] - 0xDC00));
            i++;
        }
        if (scalar < 0x80) {
            out[o++] = (char)scalar;
        }
        else if (scalar < 0x800) {
            out[o++] = (char)(0xC0 | (scalar >> 6));
            out[o++] = (char)(0x80 | (scalar & 0x3F));
        }
        else if (scalar < 0x10000) {
            out[o++] = (char)(0xE0 | (scalar >> 12));
            out[o++] = (char)(0x80 | ((scalar >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (scalar & 0x3F));
        }
        else {
            out[o++] = (char)(0xF0 | (scalar >> 18));
            out[o++] = (char)(0x80 | ((scalar >> 12) & 0x3F));
            out[o++] = (char)(0x80 | ((scalar >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (scalar & 0x3F));
        }
    }
    out[o] = '\0';
    return o;
}

static uint16_t *units_alloc(size_t count)
{
    if (count > (SIZE_MAX / sizeof(uint16_t)) - 1) {
        return NULL;
    }
    return malloc((count + 1) * sizeof(uint16_t));
}

/*
 * One malloc block: header, UTF-8 copy, then the 2-byte aligned UTF-16 copy.
 * `units` may be NULL when length is zero.
 */
static CFStringRef string_create(const uint16_t *units, CFIndex length)
{
    struct __CFString *string;
    size_t header;
    size_t chars_offset;
    size_t total;
    size_t n;
    size_t utf8_length;

    if (length < 0) {
        return NULL;
    }
    n = (size_t)length;
    header = sizeof(struct __CFString);
    if (n > (SIZE_MAX - header - 2) / 3) {
        return NULL;
    }
    chars_offset = header + n * 3 + 1;
    chars_offset = (chars_offset + 1) & ~(size_t)1;
    if (n > (SIZE_MAX - chars_offset) / sizeof(uint16_t) - 1) {
        return NULL;
    }
    total = chars_offset + (n + 1) * sizeof(uint16_t);
    string = malloc(total);
    if (string == NULL) {
        return NULL;
    }
    string->isa = &cf_string_class;
    string->flags = 0;
    string->refcount = 1;
    string->length = length;
    string->utf8 = (const char *)string + header;
    string->chars = (const uint16_t *)((const char *)string + chars_offset);
    utf8_length = utf16_encode_utf8(units, length, (char *)(uintptr_t)string->utf8);
    if (n > 0) {
        memcpy((void *)(uintptr_t)string->chars, units, n * sizeof(uint16_t));
    }
    ((uint16_t *)(uintptr_t)string->chars)[n] = 0;
    string->utf8_length = utf8_length;
    live_created += 1;
    return string;
}

CFStringRef CFStringCreateWithBytes(CFAllocatorRef allocator, const uint8_t *bytes,
                                    CFIndex numBytes, CFStringEncoding encoding,
                                    Boolean isExternalRepresentation)
{
    uint16_t *units = NULL;
    size_t count = 0;
    size_t needed = 0;
    CFStringRef string;

    (void)allocator;
    (void)isExternalRepresentation;
    if (bytes == NULL || numBytes < 0) {
        return NULL;
    }
    count = (size_t)numBytes;

    switch (encoding) {
    case kCFStringEncodingUTF8: {
        if (!utf8_decode(bytes, count, NULL, &needed)) {
            return NULL;
        }
        break;
    }
    case kCFStringEncodingASCII:
        needed = count;
        for (size_t i = 0; i < count; i++) {
            if (bytes[i] >= 0x80) {
                return NULL;
            }
        }
        break;
    case kCFStringEncodingMacRoman:
        needed = count;
        break;
    case kCFStringEncodingUTF16:
    case kCFStringEncodingUTF16BE:
    case kCFStringEncodingUTF16LE:
        if ((count & 1u) != 0) {
            return NULL;
        }
        needed = count / 2;
        break;
    default:
        return NULL;
    }

    if (needed > 0) {
        units = units_alloc(needed);
        if (units == NULL) {
            return NULL;
        }
    }
    switch (encoding) {
    case kCFStringEncodingUTF8:
        (void)utf8_decode(bytes, count, units, NULL);
        break;
    case kCFStringEncodingASCII:
        for (size_t i = 0; i < count; i++) {
            units[i] = bytes[i];
        }
        break;
    case kCFStringEncodingMacRoman:
        for (size_t i = 0; i < count; i++) {
            units[i] = macroman_to_unicode(bytes[i]);
        }
        break;
    default:
        if (!utf16_decode(bytes, count, encoding, units, NULL)) {
            free(units);
            return NULL;
        }
        break;
    }
    string = string_create(units, (CFIndex)needed);
    free(units);
    return string;
}

CFStringRef CFStringCreateWithCString(CFAllocatorRef allocator, const char *cString,
                                      CFStringEncoding encoding)
{
    size_t length;

    if (cString == NULL) {
        return NULL;
    }
    length = strlen(cString);
    if (length > (size_t)0x7FFFFFFFFFFFFFFF) {
        return NULL;
    }
    return CFStringCreateWithBytes(allocator, (const uint8_t *)cString, (CFIndex)length, encoding,
                                   false);
}

CFIndex CFStringGetLength(CFStringRef string)
{
    if (string == NULL) {
        return 0;
    }
    if (is_constant(string)) {
        return (CFIndex)((const struct __CFConstString *)(const void *)string)->length;
    }
    return mutable_string(string)->length;
}

CFIndex CFStringGetMaximumSizeForEncoding(CFIndex length, CFStringEncoding encoding)
{
    if (length < 0) {
        return -1;
    }
    switch (encoding) {
    case kCFStringEncodingUTF8:
        if (length > 0x7FFFFFFFFFFFFFFF / 3) {
            return -1;
        }
        return length * 3;
    case kCFStringEncodingASCII:
    case kCFStringEncodingMacRoman:
        return length;
    case kCFStringEncodingUTF16:
    case kCFStringEncodingUTF16BE:
    case kCFStringEncodingUTF16LE:
        if (length > 0x7FFFFFFFFFFFFFFF / 2) {
            return -1;
        }
        return length * 2;
    default:
        return -1;
    }
}

static Boolean write_utf8(CFStringRef string, char *buffer, size_t capacity)
{
    CFIndex length = CFStringGetLength(string);
    CFIndex i;
    size_t o = 0;

    for (i = 0; i < length; i++) {
        uint32_t scalar = string_unit(string, i);
        char encoded[4];
        size_t n;

        if (scalar >= 0xD800 && scalar <= 0xDBFF && i + 1 < length) {
            uint16_t low = string_unit(string, i + 1);

            if (low >= 0xDC00 && low <= 0xDFFF) {
                scalar = 0x10000 + (((scalar - 0xD800) << 10) | (uint32_t)(low - 0xDC00));
                i++;
            }
        }
        if (scalar < 0x80) {
            encoded[0] = (char)scalar;
            n = 1;
        }
        else if (scalar < 0x800) {
            encoded[0] = (char)(0xC0 | (scalar >> 6));
            encoded[1] = (char)(0x80 | (scalar & 0x3F));
            n = 2;
        }
        else if (scalar < 0x10000) {
            encoded[0] = (char)(0xE0 | (scalar >> 12));
            encoded[1] = (char)(0x80 | ((scalar >> 6) & 0x3F));
            encoded[2] = (char)(0x80 | (scalar & 0x3F));
            n = 3;
        }
        else {
            encoded[0] = (char)(0xF0 | (scalar >> 18));
            encoded[1] = (char)(0x80 | ((scalar >> 12) & 0x3F));
            encoded[2] = (char)(0x80 | ((scalar >> 6) & 0x3F));
            encoded[3] = (char)(0x80 | (scalar & 0x3F));
            n = 4;
        }
        if (o + n + 1 > capacity) {
            return false;
        }
        memcpy(buffer + o, encoded, n);
        o += n;
    }
    if (o + 1 > capacity) {
        return false;
    }
    buffer[o] = '\0';
    return true;
}

static Boolean write_single_byte(CFStringRef string, char *buffer, size_t capacity, bool macroman)
{
    CFIndex length = CFStringGetLength(string);
    CFIndex i;

    if ((size_t)length + 1 > capacity) {
        return false;
    }
    for (i = 0; i < length; i++) {
        uint32_t scalar = string_unit(string, i);
        int byte;

        if (!macroman && scalar >= 0x80) {
            return false;
        }
        byte = macroman ? unicode_to_macroman(scalar) : (int)scalar;
        if (byte < 0) {
            return false;
        }
        buffer[i] = (char)(unsigned char)byte;
    }
    buffer[length] = '\0';
    return true;
}

static Boolean write_utf16(CFStringRef string, char *buffer, size_t capacity,
                           CFStringEncoding encoding)
{
    CFIndex length = CFStringGetLength(string);
    CFIndex i;

    if ((size_t)length > SIZE_MAX / 2 - 1 || ((size_t)length + 1) * 2 > capacity) {
        return false;
    }
    for (i = 0; i < length; i++) {
        uint16_t unit = string_unit(string, i);

        if (encoding == kCFStringEncodingUTF16BE) {
            buffer[2 * i] = (char)(unit >> 8);
            buffer[2 * i + 1] = (char)(unit & 0xFF);
        }
        else if (encoding == kCFStringEncodingUTF16LE) {
            buffer[2 * i] = (char)(unit & 0xFF);
            buffer[2 * i + 1] = (char)(unit >> 8);
        }
        else {
            memcpy(buffer + 2 * i, &unit, sizeof unit);
        }
    }
    buffer[2 * length] = '\0';
    buffer[2 * length + 1] = '\0';
    return true;
}

Boolean CFStringGetCString(CFStringRef string, char *buffer, CFIndex bufferSize,
                           CFStringEncoding encoding)
{
    size_t capacity;

    if (string == NULL || buffer == NULL || bufferSize <= 0) {
        return false;
    }
    capacity = (size_t)bufferSize;
    switch (encoding) {
    case kCFStringEncodingUTF8:
        return write_utf8(string, buffer, capacity);
    case kCFStringEncodingASCII:
        return write_single_byte(string, buffer, capacity, false);
    case kCFStringEncodingMacRoman:
        return write_single_byte(string, buffer, capacity, true);
    case kCFStringEncodingUTF16:
    case kCFStringEncodingUTF16BE:
    case kCFStringEncodingUTF16LE:
        return write_utf16(string, buffer, capacity, encoding);
    default:
        return false;
    }
}

const char *CFStringGetCStringPtr(CFStringRef string, CFStringEncoding encoding)
{
    if (string == NULL) {
        return NULL;
    }
    if (!is_constant(string)) {
        const struct __CFString *created = mutable_string(string);
        size_t i;

        if (encoding == kCFStringEncodingUTF8) {
            return created->utf8;
        }
        if (encoding != kCFStringEncodingASCII && encoding != kCFStringEncodingMacRoman) {
            return NULL;
        }
        for (i = 0; i < created->utf8_length; i++) {
            if ((unsigned char)created->utf8[i] >= 0x80) {
                return NULL;
            }
        }
        return created->utf8;
    }

    {
        const struct __CFConstString *constant =
            (const struct __CFConstString *)(const void *)string;
        const uint8_t *bytes;

        if ((constant->flags & kCFConstStringIsEightBitMask) == 0) {
            /* UTF-16 storage is not a C string in any 8-bit encoding. */
            return NULL;
        }
        bytes = constant->bytes;
        if (encoding == kCFStringEncodingMacRoman) {
            return (const char *)bytes;
        }
        if (encoding != kCFStringEncodingUTF8 && encoding != kCFStringEncodingASCII) {
            return NULL;
        }
        for (CFIndex i = 0; i < (CFIndex)constant->length; i++) {
            if (bytes[i] >= 0x80) {
                return NULL;
            }
        }
        return (const char *)bytes;
    }
}

static uint16_t fold_case(uint16_t unit)
{
    return unit >= 'A' && unit <= 'Z' ? (uint16_t)(unit + ('a' - 'A')) : unit;
}

CFComparisonResult CFStringCompareWithOptions(CFStringRef string1, CFStringRef string2,
                                              CFRange rangeToCompare,
                                              CFStringCompareFlags compareOptions)
{
    CFIndex length1;
    CFIndex length2;
    CFIndex count;
    bool backwards;
    bool fold;

    if (string1 == NULL || string2 == NULL) {
        return kCFCompareLessThan;
    }
    length1 = CFStringGetLength(string1);
    length2 = CFStringGetLength(string2);
    if (rangeToCompare.location < 0 || rangeToCompare.length < 0 ||
        rangeToCompare.location > length1 ||
        rangeToCompare.length > length1 - rangeToCompare.location) {
        return kCFCompareLessThan;
    }
    backwards = (compareOptions & kCFCompareBackwards) != 0;
    fold = (compareOptions & kCFCompareCaseInsensitive) != 0;
    count = rangeToCompare.length < length2 ? rangeToCompare.length : length2;
    for (CFIndex i = 0; i < count; i++) {
        CFIndex index1 = backwards ? rangeToCompare.location + rangeToCompare.length - 1 - i
                                   : rangeToCompare.location + i;
        CFIndex index2 = backwards ? length2 - 1 - i : i;
        uint16_t unit1 = string_unit(string1, index1);
        uint16_t unit2 = string_unit(string2, index2);

        if (fold) {
            unit1 = fold_case(unit1);
            unit2 = fold_case(unit2);
        }
        if (unit1 != unit2) {
            return unit1 < unit2 ? kCFCompareLessThan : kCFCompareGreaterThan;
        }
    }
    if (rangeToCompare.length == length2) {
        return kCFCompareEqualTo;
    }
    return rangeToCompare.length < length2 ? kCFCompareLessThan : kCFCompareGreaterThan;
}

CFComparisonResult CFStringCompare(CFStringRef string1, CFStringRef string2,
                                   CFStringCompareFlags compareOptions)
{
    return CFStringCompareWithOptions(string1, string2, CFRangeMake(0, CFStringGetLength(string1)),
                                      compareOptions);
}

/* The four-unit step of Darwin's hash; doing it per unit in two shifts would
 * need unsafe signed arithmetic, so the constants are used as written. */
static uint64_t hash_four(uint64_t hash, uint16_t a, uint16_t b, uint16_t c, uint16_t d)
{
    return hash * 67503105u + (uint64_t)a * 16974593u + (uint64_t)b * 66049u + (uint64_t)c * 257u +
           (uint64_t)d;
}

/*
 * Darwin's __CFStrHashCharacters: the length, then every unit through
 * hash = hash * 257 + unit, then hash + (hash << (length & 31)). Strings longer
 * than 96 units hash only the first 32, the middle 32 and the last 32. Measured
 * against macOS CFHash: "hello" 0x1045a366f139, "héllo" 0x1056daa60e3d.
 */
CFHashCode CFStringHash(CFStringRef string)
{
    CFIndex length;
    uint64_t hash;
    CFIndex i;

    if (string == NULL) {
        return 0;
    }
    length = CFStringGetLength(string);
    hash = (uint64_t)length;
    if (length > 96) {
        CFIndex start;

        for (i = 0; i < 32; i += 4) {
            hash = hash_four(hash, string_unit(string, i), string_unit(string, i + 1),
                             string_unit(string, i + 2), string_unit(string, i + 3));
        }
        start = (length >> 1) - 16;
        for (i = 0; i < 32; i += 4) {
            hash =
                hash_four(hash, string_unit(string, start + i), string_unit(string, start + i + 1),
                          string_unit(string, start + i + 2), string_unit(string, start + i + 3));
        }
        start = length - 32;
        for (i = 0; i < 32; i += 4) {
            hash =
                hash_four(hash, string_unit(string, start + i), string_unit(string, start + i + 1),
                          string_unit(string, start + i + 2), string_unit(string, start + i + 3));
        }
    }
    else {
        i = 0;
        for (; i + 3 < length; i += 4) {
            hash = hash_four(hash, string_unit(string, i), string_unit(string, i + 1),
                             string_unit(string, i + 2), string_unit(string, i + 3));
        }
        for (; i < length; i++) {
            hash = hash * 257u + string_unit(string, i);
        }
    }
    return (CFHashCode)(hash + (hash << (length & 31)));
}

CFHashCode CFHash(CFTypeRef cf)
{
    if (cf == NULL || CFGetTypeID(cf) != CFStringGetTypeID()) {
        return 0;
    }
    return CFStringHash((CFStringRef)cf);
}

CFTypeID CFStringGetTypeID(void)
{
    return CF_STRING_TYPE_ID;
}

CFTypeID CFGetTypeID(CFTypeRef cf)
{
    const void *isa;

    if (cf == NULL) {
        return 0;
    }
    isa = *(const void *const *)cf;
    if (isa == (const void *)&__CFConstantStringClassReference ||
        isa == (const void *)&cf_string_class) {
        return CFStringGetTypeID();
    }
    return 0;
}

CFTypeRef CFRetain(CFTypeRef cf)
{
    if (cf != NULL && !is_constant((CFStringRef)cf)) {
        mutable_string((CFStringRef)cf)->refcount += 1;
    }
    return cf;
}

void CFRelease(CFTypeRef cf)
{
    struct __CFString *string;

    if (cf == NULL || is_constant((CFStringRef)cf)) {
        return;
    }
    string = mutable_string((CFStringRef)cf);
    if (string->refcount == 0) {
        return;
    }
    string->refcount -= 1;
    if (string->refcount == 0) {
        live_created -= 1;
        free(string);
    }
}

CFIndex CFStringGetLiveCount(void)
{
    return live_created;
}
