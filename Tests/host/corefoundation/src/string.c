// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// CFString and CFMutableString.
//
// CFSTR: clang writes the object at compile time on Linux as on macOS, and its class symbol is
// defined here. gcc has no such form, so there the macro calls __CFStringMakeConstantString, which
// makes each string once; a CFSTR is then not a constant initialiser.
//
// What differs from the real runtime:
// - Encodings: ASCII, UTF-8 and ISO Latin 1, and Mac Roman for its ASCII half. Others abort. Bytes
//   that are not valid UTF-8 give NULL from a Create function and abort in an append.
// - CFStringGetCStringPtr gives a pointer for an immutable string of ASCII characters only, and
// NULL
//   for every other. The real one may return NULL at any time too, so callers need the other way.
// - CFStringCompare knows no option but kCFCompareCaseInsensitive, and that for ASCII letters only.
// - Formats: d i u x X o c with hh h l ll q z t j, f F e E g G a A, s p @ and %%; flags, width and
//   precision. %s reads UTF-8. Positions (%1$@), %C, %S, %n, %L and format options abort.
// - %@ of a collection or data gives the simple description, without the contents.
#include "standin.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The class of the compiler's constant strings. Only its address counts.
extern int __CFConstantStringClassReference[];
int __CFConstantStringClassReference[24];

// The compiler's mark for a constant string in UTF-16.
#define INFO_CONSTANT_WIDE 0x10u

struct __CFString {
    // The compiler writes these three members; a constant string ends after them.
    CFRuntimeBase base;
    const void *characters; // ASCII with a NUL at the end, or UTF-16
    CFIndex length;

    bool is_wide;
    bool is_mutable; // then always wide
    CFIndex capacity;
    CFIndex limit; // the most a mutable string may hold; 0 for no limit
};

// Growing UTF-16 text.
struct text {
    UniChar *units;
    CFIndex length, capacity;
};

bool string_is_compiler_constant(const CFRuntimeBase *base)
{
    return base->_cfisa == (uintptr_t)__CFConstantStringClassReference;
}

static bool is_wide(CFStringRef string)
{
    if (string_is_compiler_constant(&string->base))
        return (string->base._cfinfoa & INFO_CONSTANT_WIDE) != 0;
    return string->is_wide;
}

static bool is_mutable(CFStringRef string)
{
    return !string_is_compiler_constant(&string->base) && string->is_mutable;
}

static UniChar unit_at(CFStringRef string, CFIndex i)
{
    return is_wide(string) ? ((const UniChar *)string->characters)[i]
                           : ((const unsigned char *)string->characters)[i];
}

// Text

static void text_reserve(struct text *text, CFIndex more)
{
    if (more > LONG_MAX / (CFIndex)sizeof(UniChar) - text->length)
        standin_die("a string of more than %ld characters", (long)text->length);
    if (text->length + more > text->capacity) {
        text->capacity = standin_grow(text->capacity, text->length + more);
        text->units = standin_realloc(text->units, (size_t)text->capacity * sizeof(UniChar));
    }
}

static void text_add(struct text *text, UniChar unit)
{
    text_reserve(text, 1);
    text->units[text->length++] = unit;
}

static void text_add_string(struct text *text, CFStringRef string)
{
    for (CFIndex i = 0; i < string->length; i++)
        text_add(text, unit_at(string, i));
}

// The code point at *bytes, which moves on, or -1 if the bytes are not valid UTF-8 (RFC 3629).
static int32_t next_code_point(const unsigned char **bytes, const unsigned char *end)
{
    unsigned char first = *(*bytes)++;
    int more = first < 0x80 ? 0 : first < 0xc2 ? -1 : first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
    int32_t point = more <= 0 ? first : first & (0x3f >> more);

    if (more < 0 || first > 0xf4 || end - *bytes < more)
        return -1;
    for (int i = 0; i < more; i++) {
        if ((**bytes & 0xc0) != 0x80)
            return -1;
        point = point << 6 | (*(*bytes)++ & 0x3f);
    }
    if ((more == 2 && point < 0x800) || (more == 3 && point < 0x10000) || point > 0x10ffff ||
        (point >= 0xd800 && point < 0xe000))
        return -1;
    return point;
}

static bool text_add_bytes(struct text *text, const char *bytes, size_t count,
                           CFStringEncoding encoding, const char *function)
{
    const unsigned char *at = (const unsigned char *)bytes, *end = at + count;

    while (at < end) {
        int32_t point;

        switch (encoding) {
        case kCFStringEncodingUTF8:
            point = next_code_point(&at, end);
            break;
        case kCFStringEncodingMacRoman:
            if (*at > 0x7f)
                standin_die("%s: Mac Roman beyond ASCII is not supported", function);
            point = *at++;
            break;
        case kCFStringEncodingASCII: // CFString.h: bytes above 0x7f are the Unicode characters
        case kCFStringEncodingISOLatin1:
            point = *at++;
            break;
        default:
            standin_die("%s: encoding 0x%x is not supported", function, encoding);
        }
        if (point < 0)
            return false;
        if (point < 0x10000) {
            text_add(text, (UniChar)point);
        }
        else {
            text_add(text, (UniChar)(0xd7c0 + (point >> 10)));
            text_add(text, (UniChar)(0xdc00 + (point & 0x3ff)));
        }
    }
    return true;
}

// The string's bytes in an encoding, without a NUL. Writes at most `size` bytes and returns the
// count needed, or -1 if a character is not in the encoding.
static CFIndex encode(CFStringRef string, char *buffer, CFIndex size, CFStringEncoding encoding,
                      const char *function)
{
    CFIndex count = 0;

    if (encoding != kCFStringEncodingUTF8 && encoding != kCFStringEncodingASCII &&
        encoding != kCFStringEncodingISOLatin1 && encoding != kCFStringEncodingMacRoman)
        standin_die("%s: encoding 0x%x is not supported", function, encoding);
    for (CFIndex i = 0; i < string->length; i++) {
        uint32_t point = unit_at(string, i);
        unsigned char bytes[4];
        int n = 0;

        if (point < 0x80 || (point < 0x100 && encoding == kCFStringEncodingISOLatin1)) {
            bytes[n++] = (unsigned char)point;
        }
        else if (encoding == kCFStringEncodingMacRoman) {
            standin_die("%s: Mac Roman beyond ASCII is not supported", function);
        }
        else if (encoding != kCFStringEncodingUTF8) {
            return -1;
        }
        else if (point < 0x800) {
            bytes[n++] = (unsigned char)(0xc0 | point >> 6);
        }
        else if (point < 0xd800 || point >= 0xe000) {
            bytes[n++] = (unsigned char)(0xe0 | point >> 12);
            bytes[n++] = (unsigned char)(0x80 | (point >> 6 & 0x3f));
        }
        else {
            uint32_t low = i + 1 < string->length ? unit_at(string, ++i) : 0;

            if (point >= 0xdc00 || low < 0xdc00 || low >= 0xe000)
                return -1;
            point = 0x10000 + ((point - 0xd800) << 10) + (low - 0xdc00);
            bytes[n++] = (unsigned char)(0xf0 | point >> 18);
            bytes[n++] = (unsigned char)(0x80 | (point >> 12 & 0x3f));
            bytes[n++] = (unsigned char)(0x80 | (point >> 6 & 0x3f));
        }
        if (point >= 0x80 && encoding == kCFStringEncodingUTF8)
            bytes[n++] = (unsigned char)(0x80 | (point & 0x3f));
        for (int b = 0; b < n; b++, count++) {
            if (count < size)
                buffer[count] = (char)bytes[b];
        }
    }
    return count;
}

char *string_copy_utf8(CFStringRef string, size_t *length)
{
    standin_check(string, TYPE_STRING, __func__);

    CFIndex count = encode(string, NULL, 0, kCFStringEncodingUTF8, __func__);

    if (count < 0)
        return NULL;

    char *bytes = standin_alloc((size_t)count + 1);

    encode(string, bytes, count, kCFStringEncodingUTF8, __func__);
    bytes[count] = '\0';
    *length = (size_t)count;
    return bytes;
}

// The class

static void string_finalize(CFTypeRef cf)
{
    free((void *)(uintptr_t)((CFStringRef)cf)->characters);
}

static Boolean string_equal(CFTypeRef cf1, CFTypeRef cf2)
{
    CFStringRef a = cf1, b = cf2;

    return a->length == b->length && CFStringCompare(a, b, 0) == kCFCompareEqualTo;
}

static CFHashCode string_hash(CFTypeRef cf)
{
    CFStringRef string = cf;
    CFHashCode hash = (CFHashCode)string->length;

    for (CFIndex i = 0; i < string->length; i++)
        hash = hash * 257 + unit_at(string, i);
    return hash;
}

static CFStringRef string_format(CFTypeRef cf, CFDictionaryRef options)
{
    (void)options;
    return CFStringCreateCopy(NULL, cf);
}

static CFStringRef string_describe(CFTypeRef cf)
{
    return CFStringCreateWithFormat(NULL, NULL, CFSTR("<CFString %p [%p]>{contents = \"%@\"}"), cf,
                                    (const void *)CFGetAllocator(cf), cf);
}

const CFRuntimeClass string_class = {.className = "CFString",
                                     .finalize = string_finalize,
                                     .equal = string_equal,
                                     .hash = string_hash,
                                     .copyFormattingDesc = string_format,
                                     .copyDebugDesc = string_describe};

CFTypeID CFStringGetTypeID(void)
{
    return TYPE_STRING;
}

// Immutable strings

// Fills in an immutable string: ASCII if every character is, else UTF-16.
static void set_characters(struct __CFString *string, const struct text *text)
{
    size_t length = (size_t)text->length;

    string->length = text->length;
    for (size_t i = 0; i < length; i++)
        string->is_wide = string->is_wide || text->units[i] > 0x7f;
    if (string->is_wide) {
        UniChar *units = standin_alloc(length * sizeof *units);

        memcpy(units, text->units, length * sizeof *units);
        string->characters = units;
    }
    else {
        char *bytes = standin_alloc(length + 1);

        for (size_t i = 0; i < length; i++)
            bytes[i] = (char)text->units[i];
        bytes[length] = '\0';
        string->characters = bytes;
    }
}

static struct __CFString *string_new(CFAllocatorRef allocator)
{
    return (struct __CFString *)(uintptr_t)_CFRuntimeCreateInstance(
        allocator, TYPE_STRING, sizeof(struct __CFString) - sizeof(CFRuntimeBase), NULL);
}

// Takes the text over.
static CFStringRef string_from_text(CFAllocatorRef allocator, struct text *text)
{
    struct __CFString *string = string_new(allocator);

    if (string != NULL)
        set_characters(string, text);
    free(text->units);
    return string;
}

CFStringRef CFStringCreateWithCString(CFAllocatorRef alloc, const char *cStr,
                                      CFStringEncoding encoding)
{
    struct text text = {NULL, 0, 0};

    if (cStr == NULL)
        standin_die("%s: called with a NULL string", __func__);
    if (!text_add_bytes(&text, cStr, strlen(cStr), encoding, __func__)) {
        free(text.units);
        return NULL;
    }
    return string_from_text(alloc, &text);
}

CFStringRef CFStringCreateCopy(CFAllocatorRef alloc, CFStringRef theString)
{
    struct text text = {NULL, 0, 0};

    standin_check(theString, TYPE_STRING, __func__);
    if (!is_mutable(theString) && alloc != kCFAllocatorNull)
        return CFRetain(theString);
    text_add_string(&text, theString);
    return string_from_text(alloc, &text);
}

// The strings that gcc's CFSTR made. They live as long as the process.
struct literal {
    struct literal *next;
    const char *key;
    struct __CFString string;
};

CFStringRef __CFStringMakeConstantString(const char *cStr)
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static struct literal *literals[256];
    unsigned int hash = 0;
    struct literal *literal;

    for (const char *c = cStr; *c != '\0'; c++)
        hash = hash * 31 + (unsigned char)*c;
    pthread_mutex_lock(&lock);
    for (literal = literals[hash % 256]; literal != NULL; literal = literal->next) {
        if (strcmp(literal->key, cStr) == 0)
            break;
    }
    if (literal == NULL) {
        struct text text = {NULL, 0, 0};
        char *key = standin_alloc(strlen(cStr) + 1);

        if (!text_add_bytes(&text, cStr, strlen(cStr), kCFStringEncodingUTF8, __func__))
            standin_die("CFSTR: \"%s\" is not valid UTF-8", cStr);
        literal = standin_alloc(sizeof *literal);
        memset(literal, 0, sizeof *literal);
        literal->key = strcpy(key, cStr);
        _CFRuntimeInitStaticInstance(&literal->string, TYPE_STRING);
        set_characters(&literal->string, &text);
        free(text.units);
        literal->next = literals[hash % 256];
        literals[hash % 256] = literal;
    }
    pthread_mutex_unlock(&lock);
    return &literal->string;
}

// Reading

CFIndex CFStringGetLength(CFStringRef theString)
{
    standin_check(theString, TYPE_STRING, __func__);
    return theString->length;
}

Boolean CFStringGetCString(CFStringRef theString, char *buffer, CFIndex bufferSize,
                           CFStringEncoding encoding)
{
    standin_check(theString, TYPE_STRING, __func__);
    if (bufferSize < 1)
        return false;

    CFIndex count = encode(theString, buffer, bufferSize - 1, encoding, __func__);
    bool fits = count >= 0 && count < bufferSize;

    buffer[fits ? count : 0] = '\0';
    return fits;
}

const char *CFStringGetCStringPtr(CFStringRef theString, CFStringEncoding encoding)
{
    standin_check(theString, TYPE_STRING, __func__);
    if (is_wide(theString) ||
        (encoding != kCFStringEncodingUTF8 && encoding != kCFStringEncodingASCII &&
         encoding != kCFStringEncodingISOLatin1 && encoding != kCFStringEncodingMacRoman))
        return NULL;
    return theString->characters;
}

CFIndex CFStringGetMaximumSizeForEncoding(CFIndex length, CFStringEncoding encoding)
{
    CFIndex most = 1;

    // A pair of UTF-16 units becomes 4 bytes of UTF-8, one unit alone at most 3.
    if (encoding == kCFStringEncodingUTF8)
        most = 3;
    else if (encoding != kCFStringEncodingASCII && encoding != kCFStringEncodingISOLatin1 &&
             encoding != kCFStringEncodingMacRoman)
        standin_die("%s: encoding 0x%x is not supported", __func__, encoding);
    return length > LONG_MAX / most ? kCFNotFound : length * most;
}

static UniChar fold(UniChar unit, CFStringCompareFlags options)
{
    bool is_upper = unit >= 'A' && unit <= 'Z';

    return is_upper && (options & kCFCompareCaseInsensitive) != 0 ? unit + 32 : unit;
}

CFComparisonResult CFStringCompare(CFStringRef theString1, CFStringRef theString2,
                                   CFStringCompareFlags compareOptions)
{
    standin_check(theString1, TYPE_STRING, __func__);
    standin_check(theString2, TYPE_STRING, __func__);
    if ((compareOptions & ~(CFOptionFlags)kCFCompareCaseInsensitive) != 0)
        standin_die("%s: options 0x%lx are not supported", __func__, (unsigned long)compareOptions);

    for (CFIndex i = 0; i < theString1->length && i < theString2->length; i++) {
        UniChar a = fold(unit_at(theString1, i), compareOptions);
        UniChar b = fold(unit_at(theString2, i), compareOptions);

        if (a != b)
            return a < b ? kCFCompareLessThan : kCFCompareGreaterThan;
    }
    if (theString1->length == theString2->length)
        return kCFCompareEqualTo;
    return theString1->length < theString2->length ? kCFCompareLessThan : kCFCompareGreaterThan;
}

// Formats

// One conversion: %[flags][width][.precision][size]letter
struct conversion {
    char flags[8];
    int width;
    int precision; // -1 if there is none
    char size;     // h l q z t j, 'H' for hh, or 0
    char letter;
};

// Adds the text from `start` on again with spaces up to the width; cuts it to the precision.
static void pad(struct text *text, CFIndex start, const struct conversion *conversion)
{
    CFIndex length, spaces;

    if (conversion->precision >= 0 && text->length - start > conversion->precision)
        text->length = start + conversion->precision;
    length = text->length - start;
    spaces = conversion->width - length;
    if (spaces <= 0)
        return;
    text_reserve(text, spaces);

    UniChar *at = text->units + start;
    bool left = strchr(conversion->flags, '-') != NULL;

    if (!left)
        memmove(at + spaces, at, (size_t)length * sizeof *at);
    for (CFIndex i = 0; i < spaces; i++)
        at[left ? length + i : i] = ' ';
    text->length += spaces;
}

// Formats one number with the C library. The specification is built here, never by the caller. The
// arguments are the width, the precision (negative: none) and the value.
static void add_number(struct text *text, const struct conversion *conversion, const char *size,
                       ...)
{
    char specification[24], *bytes;
    va_list arguments, again;
    int count;

    snprintf(specification, sizeof specification, "%%%s*.*%s%c", conversion->flags, size,
             conversion->letter);
    va_start(arguments, size);
    va_copy(again, arguments);
    count = vsnprintf(NULL, 0, specification, arguments);
    va_end(arguments);
    if (count < 0)
        standin_die("the C library refused %s", specification);
    bytes = standin_alloc((size_t)count + 1);
    vsnprintf(bytes, (size_t)count + 1, specification, again);
    va_end(again);
    text_add_bytes(text, bytes, (size_t)count, kCFStringEncodingASCII, __func__);
    free(bytes);
}

#define NUMBER(size, value)                                                                        \
    add_number(text, &conversion, size, conversion.width, conversion.precision, value)

static void add_object(struct text *text, CFTypeRef cf)
{
    CFStringRef string = NULL;

    if (cf == NULL) {
        text_add_bytes(text, "(null)", 6, kCFStringEncodingASCII, __func__);
        return;
    }

    const CFRuntimeClass *cls = _CFRuntimeGetClassWithTypeID(CFGetTypeID(cf));

    if (cls->copyFormattingDesc != NULL)
        string = cls->copyFormattingDesc(cf, NULL);
    if (string == NULL)
        string = CFCopyDescription(cf);
    text_add_string(text, string);
    CFRelease(string);
}

// Reads digits at *i.
static int read_number(CFStringRef format, CFIndex *i)
{
    int number = 0;

    for (; *i < format->length && unit_at(format, *i) >= '0' && unit_at(format, *i) <= '9'; ++*i) {
        number = number * 10 + (unit_at(format, *i) - '0');
        if (number > 1000000)
            standin_die("a width or precision in a format is too large");
    }
    return number;
}

// The ASCII character at i, or 0.
static char letter_at(CFStringRef format, CFIndex i)
{
    return i < format->length && unit_at(format, i) < 0x80 ? (char)unit_at(format, i) : '\0';
}

static char read_size(CFStringRef format, CFIndex *i)
{
    char size = letter_at(format, *i);

    if (size == '\0' || strchr("hlqztj", size) == NULL)
        return '\0';
    ++*i;
    if (size != letter_at(format, *i) || (size != 'h' && size != 'l'))
        return size;
    ++*i;
    return size == 'h' ? 'H' : 'q';
}

static void add_format(struct text *text, CFDictionaryRef options, CFStringRef format,
                       va_list arguments, const char *function)
{
    standin_check(format, TYPE_STRING, function);
    if (options != NULL)
        standin_die("%s: format options are not supported", function);

    for (CFIndex i = 0; i < format->length;) {
        struct conversion conversion = {.precision = -1};
        size_t flags = 0;
        CFIndex start = text->length;

        if (unit_at(format, i) != '%') {
            text_add(text, unit_at(format, i++));
            continue;
        }
        i++;
        for (char c; (c = letter_at(format, i)) != '\0' && strchr("-+ #0", c) != NULL; i++) {
            // A repeated flag means nothing more.
            if (strchr(conversion.flags, c) == NULL)
                conversion.flags[flags++] = c;
        }
        if (letter_at(format, i) == '*') {
            conversion.width = va_arg(arguments, int);
            i++;
            if (conversion.width < 0) {
                if (conversion.width < -1000000)
                    standin_die("a width or precision in a format is too large");
                conversion.width = -conversion.width;
                if (strchr(conversion.flags, '-') == NULL)
                    conversion.flags[flags++] = '-';
            }
        }
        else {
            conversion.width = read_number(format, &i);
        }
        if (letter_at(format, i) == '.') {
            i++;
            if (letter_at(format, i) == '*') {
                conversion.precision = va_arg(arguments, int);
                i++;
            }
            else {
                conversion.precision = read_number(format, &i);
            }
        }
        conversion.size = read_size(format, &i);
        conversion.letter = letter_at(format, i);
        i++;

        switch (conversion.letter) {
        case '%':
            text_add(text, '%');
            break;
        case 'd':
        case 'i':
            if (conversion.size == 'q')
                NUMBER("ll", va_arg(arguments, long long));
            else if (conversion.size == 'l')
                NUMBER("l", va_arg(arguments, long));
            else if (conversion.size == 'z' || conversion.size == 't')
                NUMBER("t", va_arg(arguments, ptrdiff_t));
            else if (conversion.size == 'j')
                NUMBER("j", va_arg(arguments, intmax_t));
            else
                NUMBER(conversion.size == 'H'   ? "hh"
                       : conversion.size == 'h' ? "h"
                                                : "",
                       va_arg(arguments, int));
            break;
        case 'u':
        case 'x':
        case 'X':
        case 'o':
            if (conversion.size == 'q')
                NUMBER("ll", va_arg(arguments, unsigned long long));
            else if (conversion.size == 'l')
                NUMBER("l", va_arg(arguments, unsigned long));
            else if (conversion.size == 'z' || conversion.size == 't')
                NUMBER("z", va_arg(arguments, size_t));
            else if (conversion.size == 'j')
                NUMBER("j", va_arg(arguments, uintmax_t));
            else
                NUMBER(conversion.size == 'H'   ? "hh"
                       : conversion.size == 'h' ? "h"
                                                : "",
                       va_arg(arguments, unsigned int));
            break;
        case 'f':
        case 'F':
        case 'e':
        case 'E':
        case 'g':
        case 'G':
        case 'a':
        case 'A':
            NUMBER("", va_arg(arguments, double));
            break;
        case 'c':
            text_add(text, (unsigned char)va_arg(arguments, int));
            pad(text, start, &conversion);
            break;
        case 'p': {
            // Written here because C libraries differ on NULL.
            char digits[24];
            int count = snprintf(digits, sizeof digits, "0x%llx",
                                 (unsigned long long)(uintptr_t)va_arg(arguments, void *));

            text_add_bytes(text, digits, (size_t)count, kCFStringEncodingASCII, function);
            pad(text, start, &conversion);
            break;
        }
        case 's': {
            const char *bytes = va_arg(arguments, const char *);
            size_t count = 0;

            if (bytes == NULL)
                bytes = "(null)";
            // With a precision the argument needs no NUL.
            while ((conversion.precision < 0 || count < (size_t)conversion.precision) &&
                   bytes[count] != '\0')
                count++;
            if (!text_add_bytes(text, bytes, count, kCFStringEncodingUTF8, function))
                standin_die("%s: the argument of a %%s is not valid UTF-8", function);
            pad(text, start, &conversion);
            break;
        }
        case '@':
            add_object(text, va_arg(arguments, CFTypeRef));
            pad(text, start, &conversion);
            break;
        default:
            standin_die("%s: a conversion of the format is not supported, before character %ld",
                        function, (long)i);
        }
    }
}

static CFStringRef create_with_format(CFAllocatorRef allocator, CFDictionaryRef options,
                                      CFStringRef format, va_list arguments, const char *function)
{
    struct text text = {NULL, 0, 0};

    add_format(&text, options, format, arguments, function);
    return string_from_text(allocator, &text);
}

CFStringRef CFStringCreateWithFormatAndArguments(CFAllocatorRef alloc,
                                                 CFDictionaryRef formatOptions, CFStringRef format,
                                                 va_list arguments)
{
    return create_with_format(alloc, formatOptions, format, arguments, __func__);
}

CFStringRef CFStringCreateWithFormat(CFAllocatorRef alloc, CFDictionaryRef formatOptions,
                                     CFStringRef format, ...)
{
    va_list arguments;

    va_start(arguments, format);

    CFStringRef string = create_with_format(alloc, formatOptions, format, arguments, __func__);

    va_end(arguments);
    return string;
}

// Mutable strings

CFMutableStringRef CFStringCreateMutable(CFAllocatorRef alloc, CFIndex maxLength)
{
    if (maxLength < 0)
        standin_die("%s: a length of %ld", __func__, (long)maxLength);

    struct __CFString *string = string_new(alloc);

    if (string != NULL) {
        string->is_wide = true;
        string->is_mutable = true;
        string->limit = maxLength;
    }
    return string;
}

// The characters of a mutable string, to be changed and given back with end_change.
static struct text begin_change(CFStringRef string, const char *function)
{
    standin_check(string, TYPE_STRING, function);
    if (!is_mutable(string))
        standin_die("%s: string %p is immutable", function, (const void *)string);
    return (struct text){(UniChar *)(uintptr_t)string->characters, string->length,
                         string->capacity};
}

static void end_change(CFMutableStringRef string, const struct text *text, const char *function)
{
    if (string->limit > 0 && text->length > string->limit)
        standin_die("%s: %ld characters in a string of at most %ld", function, (long)text->length,
                    (long)string->limit);
    string->characters = text->units;
    string->length = text->length;
    string->capacity = text->capacity;
}

void CFStringAppend(CFMutableStringRef theString, CFStringRef appendedString)
{
    struct text text = begin_change(theString, __func__);

    standin_check(appendedString, TYPE_STRING, __func__);
    if (appendedString == theString) {
        text_reserve(&text, text.length);
        if (text.length > 0)
            memcpy(text.units + text.length, text.units, (size_t)text.length * sizeof(UniChar));
        text.length *= 2;
    }
    else {
        text_add_string(&text, appendedString);
    }
    end_change(theString, &text, __func__);
}

CFMutableStringRef CFStringCreateMutableCopy(CFAllocatorRef alloc, CFIndex maxLength,
                                             CFStringRef theString)
{
    standin_check(theString, TYPE_STRING, __func__);

    CFMutableStringRef string = CFStringCreateMutable(alloc, maxLength);

    if (string != NULL)
        CFStringAppend(string, theString);
    return string;
}

void CFStringAppendCharacters(CFMutableStringRef theString, const UniChar *chars, CFIndex numChars)
{
    struct text text = begin_change(theString, __func__);

    if (numChars < 0)
        standin_die("%s: %ld characters", __func__, (long)numChars);
    for (CFIndex i = 0; i < numChars; i++)
        text_add(&text, chars[i]);
    end_change(theString, &text, __func__);
}

void CFStringAppendCString(CFMutableStringRef theString, const char *cStr,
                           CFStringEncoding encoding)
{
    struct text text = begin_change(theString, __func__);

    if (!text_add_bytes(&text, cStr, strlen(cStr), encoding, __func__))
        standin_die("%s: the bytes are not valid UTF-8", __func__);
    end_change(theString, &text, __func__);
}

static void append_format(CFMutableStringRef string, CFDictionaryRef options, CFStringRef format,
                          va_list arguments, const char *function)
{
    // Apart from the string, which may be an argument of its own format.
    CFStringRef added = create_with_format(NULL, options, format, arguments, function);

    CFStringAppend(string, added);
    CFRelease(added);
}

void CFStringAppendFormatAndArguments(CFMutableStringRef theString, CFDictionaryRef formatOptions,
                                      CFStringRef format, va_list arguments)
{
    append_format(theString, formatOptions, format, arguments, __func__);
}

void CFStringAppendFormat(CFMutableStringRef theString, CFDictionaryRef formatOptions,
                          CFStringRef format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    append_format(theString, formatOptions, format, arguments, __func__);
    va_end(arguments);
}
