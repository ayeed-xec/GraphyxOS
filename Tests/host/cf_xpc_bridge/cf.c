// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The stand-in for CoreFoundation of this suite and of Tests/userland/powerd. It began as the one
// of Tests/host/iokit_serialize, which stays as it is, and knows more of CoreFoundation. See
// CoreFoundation.h beside it.
#include <CoreFoundation/CoreFoundation.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NONE, NULL_TYPE, BOOLEAN, NUMBER, STRING, DATA, ARRAY, SET, DICTIONARY, DATE, UUID };

// The string constants that the compiler makes of CFSTR() for macOS: this address, flags, the
// characters, and how many.
int __CFConstantStringClassReference[24];
struct compiled {
    const void *class;
    int flags;
    const char *characters;
    long length;
};
enum { COMPILED_UTF16 = 0x10 };

struct cf {
    CFTypeID type;
    long references; // -1: a constant
    CFNumberType number_type;
    union {
        int64_t integer;
        double real;
        CFSInt128Struct wide;
    } value;
    char *bytes; // a zero follows
    CFIndex length;
    const void **items; // keys and values in turn for a dictionary
    CFIndex count;
    bool by_address, holds_keys, holds_values;
    Boolean (*equal)(const void *, const void *); // of an array: the program's own
};

long cf_alive;
CFIndex cf_largest_capacity;
long cf_sets;
unsigned long cf_comparisons, cf_most_comparisons = ~0UL;

static const struct cf yes = {.type = BOOLEAN, .references = -1, .value.integer = 1};
static const struct cf no = {.type = BOOLEAN, .references = -1};
static const struct cf null = {.type = NULL_TYPE, .references = -1};
const CFNullRef kCFNull = &null;
const CFBooleanRef kCFBooleanTrue = &yes, kCFBooleanFalse = &no;
const CFDictionaryKeyCallBacks kCFTypeDictionaryKeyCallBacks = {0, "", "", "", "", ""};
const CFDictionaryValueCallBacks kCFTypeDictionaryValueCallBacks = {0, "", "", "", ""};
const CFArrayCallBacks kCFTypeArrayCallBacks = {0, "", "", "", ""};
const CFSetCallBacks kCFTypeSetCallBacks = {0, "", "", "", ""};

static _Noreturn void stop(const char *why)
{
    fprintf(stderr, "cf: %s\n", why);
    abort();
}

// One object for each constant.
static const struct cf *constant(const struct compiled *from)
{
    static struct {
        const struct compiled *from;
        struct cf object;
    } table[8192];
    const size_t places = sizeof(table) / sizeof(*table);
    size_t at = ((uintptr_t)from >> 3) % places;
    for (size_t i = 0; i < places; i++, at = (at + 1) % places) {
        if (table[at].from == from)
            return &table[at].object;
        if (table[at].from)
            continue;
        if (from->flags & COMPILED_UTF16)
            stop("a constant that is not ASCII");
        table[at].from = from;
        table[at].object = (struct cf){.type = STRING,
                                       .references = -1,
                                       .bytes = (char *)(uintptr_t)from->characters,
                                       .length = from->length};
        return &table[at].object;
    }
    stop("more constants than places");
}

static const struct cf *check(const void *p, CFTypeID type)
{
    const struct cf *o = p;
    if (!o)
        stop("null object");
    if (*(const void *const *)p == __CFConstantStringClassReference)
        o = constant(p);
    if (o->type == NONE || o->references == 0)
        stop("not an object");
    if (type && o->type != type)
        stop("object of another type");
    return o;
}

static struct cf *create(CFTypeID type)
{
    struct cf *o = calloc(1, sizeof(*o));
    if (!o)
        stop("no memory");
    o->type = type;
    o->references = 1;
    cf_alive++;
    return o;
}

CFTypeRef CFRetain(CFTypeRef p)
{
    const struct cf *o = check(p, 0);
    if (o->references > 0)
        ((struct cf *)(uintptr_t)p)->references++;
    return p;
}

void CFRelease(CFTypeRef p)
{
    struct cf *o = (struct cf *)(uintptr_t)check(p, 0);
    if (o->references < 0 || --o->references)
        return;
    o->references = 1; // for what looks at it on the way
    for (CFIndex i = 0; i < o->count; i++) {
        bool held = o->type == DICTIONARY && !(i & 1) ? o->holds_keys : o->holds_values;
        if (held)
            CFRelease(o->items[i]);
    }
    free(o->items);
    free(o->bytes);
    o->type = NONE;
    free(o);
    cf_alive--;
}

static const void **find(const struct cf *o, const void *key)
{
    for (CFIndex i = 0; i < o->count; i += o->type == DICTIONARY ? 2 : 1)
        if (o->items[i] == key || (!o->by_address && CFEqual(o->items[i], key)))
            return &o->items[i];
    return NULL;
}

Boolean CFEqual(CFTypeRef p, CFTypeRef q)
{
    const struct cf *a = check(p, 0), *b = check(q, 0);
    if (a == b)
        return true;
    // Objects that are used many times can take longer to compare than anyone waits.
    if (++cf_comparisons > cf_most_comparisons)
        return false;
    if (a->type != b->type || a->length != b->length || a->count != b->count)
        return false;
    switch (a->type) {
    case BOOLEAN:
        return false;
    case NUMBER: {
        // by value: the size is not part of it, whether it is real is
        double x = 0, y = 0;
        if (a->number_type == kCFNumberSInt128Type || b->number_type == kCFNumberSInt128Type)
            return a->number_type == b->number_type && a->value.wide.high == b->value.wide.high &&
                   a->value.wide.low == b->value.wide.low;
        bool real =
            a->number_type == kCFNumberFloat32Type || a->number_type == kCFNumberFloat64Type;
        if (real !=
            (b->number_type == kCFNumberFloat32Type || b->number_type == kCFNumberFloat64Type))
            return false;
        if (!real)
            return a->value.integer == b->value.integer;
        x = a->value.real, y = b->value.real;
        return x == y || (x != x && y != y);
    }
    case DATE:
        return a->value.real == b->value.real;
    case STRING:
    case DATA:
    case UUID:
        return !a->length || !memcmp(a->bytes, b->bytes, (size_t)a->length);
    case ARRAY:
        for (CFIndex i = 0; i < a->count; i++)
            if (a->by_address ? a->items[i] != b->items[i] : !CFEqual(a->items[i], b->items[i]))
                return false;
        return true;
    case SET:
        for (CFIndex i = 0; i < a->count; i++)
            if (!find(b, a->items[i]))
                return false;
        return true;
    case DICTIONARY:
        for (CFIndex i = 0; i < a->count; i += 2) {
            const void **other = find(b, a->items[i]);
            if (!other || !CFEqual(a->items[i + 1], other[1]))
                return false;
        }
        return true;
    }
    stop("no such type");
}

CFTypeID CFGetTypeID(CFTypeRef o)
{
    return check(o, 0)->type;
}
CFTypeID CFNullGetTypeID(void)
{
    return NULL_TYPE;
}
CFTypeID CFBooleanGetTypeID(void)
{
    return BOOLEAN;
}
CFTypeID CFNumberGetTypeID(void)
{
    return NUMBER;
}
CFTypeID CFStringGetTypeID(void)
{
    return STRING;
}
CFTypeID CFDataGetTypeID(void)
{
    return DATA;
}
CFTypeID CFArrayGetTypeID(void)
{
    return ARRAY;
}
CFTypeID CFSetGetTypeID(void)
{
    return SET;
}
CFTypeID CFDictionaryGetTypeID(void)
{
    return DICTIONARY;
}

CFTypeID CFDateGetTypeID(void)
{
    return DATE;
}
CFTypeID CFUUIDGetTypeID(void)
{
    return UUID;
}

Boolean CFBooleanGetValue(CFBooleanRef o)
{
    return check(o, BOOLEAN)->value.integer != 0;
}

CFNumberRef CFNumberCreate(CFAllocatorRef a, CFNumberType type, const void *value)
{
    (void)a;
    struct cf *o = create(NUMBER);
    o->number_type = type;
    switch (type) {
    case kCFNumberSInt8Type:
        o->value.integer = *(const int8_t *)value;
        break;
    case kCFNumberSInt16Type:
        o->value.integer = *(const int16_t *)value;
        break;
    case kCFNumberLongType:
    case kCFNumberLongLongType:
        o->number_type = kCFNumberSInt64Type;
        o->value.integer = *(const int64_t *)value;
        break;
    case kCFNumberIntType:
        o->number_type = kCFNumberSInt32Type; // fall through
    case kCFNumberSInt32Type:
        o->value.integer = *(const int32_t *)value;
        break;
    case kCFNumberSInt64Type:
        o->value.integer = *(const int64_t *)value;
        break;
    case kCFNumberFloat32Type:
        o->value.real = (double)*(const float *)value;
        break;
    case kCFNumberFloat64Type:
        o->value.real = *(const double *)value;
        break;
    case kCFNumberDoubleType:
        o->number_type = kCFNumberFloat64Type;
        o->value.real = *(const double *)value;
        break;
    case kCFNumberSInt128Type:
        o->value.wide = *(const CFSInt128Struct *)value;
        break;
    default:
        stop("number type not in this stand-in");
    }
    return o;
}

CFNumberType CFNumberGetType(CFNumberRef o)
{
    return check(o, NUMBER)->number_type;
}

// The whole number for a real one, and the nearest there is for what does not fit.
static int64_t whole(double real)
{
    if (real != real)
        return 0;
    return real >= 0x1p63 ? INT64_MAX : real < -0x1p63 ? INT64_MIN : (int64_t)real;
}

Boolean CFNumberGetValue(CFNumberRef p, CFNumberType type, void *value)
{
    const struct cf *o = check(p, NUMBER);
    bool real = o->number_type == kCFNumberFloat32Type || o->number_type == kCFNumberFloat64Type;
    if (type == kCFNumberSInt128Type && !real) {
        *(CFSInt128Struct *)value =
            o->number_type == type
                ? o->value.wide
                : (CFSInt128Struct){o->value.integer < 0 ? -1 : 0, (uint64_t)o->value.integer};
        return true;
    }
    // The low half, and the answer that it did not fit.
    if (o->number_type == kCFNumberSInt128Type) {
        if (type == kCFNumberDoubleType)
            *(double *)value = (double)o->value.wide.low;
        else if (type == kCFNumberIntType || type == kCFNumberSInt32Type)
            *(int *)value = (int)o->value.wide.low;
        else
            *(long long *)value = (long long)o->value.wide.low;
        return false;
    }
    switch (type) {
    case kCFNumberDoubleType:
        *(double *)value = real ? o->value.real : (double)o->value.integer;
        return true;
    case kCFNumberLongLongType:
        if (real && !(o->value.real >= -0x1p63 && o->value.real < 0x1p63))
            return false;
        *(long long *)value = real ? (long long)o->value.real : o->value.integer;
        return !real || (double)*(long long *)value == o->value.real;
    case kCFNumberIntType:
    case kCFNumberSInt32Type:
        *(int *)value =
            real ? (int)(uint32_t)(uint64_t)whole(o->value.real) : (int)o->value.integer;
        return real ? (double)*(int *)value == o->value.real : *(int *)value == o->value.integer;
    case kCFNumberLongType:
    case kCFNumberSInt64Type:
        *(long *)value = real ? (long)whole(o->value.real) : o->value.integer;
        return !real || (double)*(long *)value == o->value.real;
    }
    stop("number type not in this stand-in");
}

Boolean CFNumberIsFloatType(CFNumberRef o)
{
    const CFNumberType type = check(o, NUMBER)->number_type;
    return type == kCFNumberFloat32Type || type == kCFNumberFloat64Type;
}

CFDateRef CFDateCreate(CFAllocatorRef a, CFAbsoluteTime at)
{
    (void)a;
    struct cf *o = create(DATE);
    o->value.real = at;
    return o;
}
CFAbsoluteTime CFDateGetAbsoluteTime(CFDateRef o)
{
    return check(o, DATE)->value.real;
}

static struct cf *bytes(CFTypeID type, const void *from, CFIndex length)
{
    if (length < 0)
        stop("negative length");
    struct cf *o = create(type);
    o->bytes = calloc(1, (size_t)length + 1);
    if (!o->bytes)
        stop("no memory");
    if (length)
        memcpy(o->bytes, from, (size_t)length);
    o->length = length;
    return o;
}

static bool is_utf8(const unsigned char *s, CFIndex n)
{
    for (CFIndex i = 0; i < n;) {
        unsigned c = s[i++];
        int more = c < 0x80                ? 0
                   : c >= 0xC2 && c < 0xE0 ? 1
                   : c >= 0xE0 && c < 0xF0 ? 2
                   : c >= 0xF0 && c < 0xF5 ? 3
                                           : -1;
        if (more < 0 || more > n - i)
            return false;
        if (more > 1 && ((c == 0xE0 && s[i] < 0xA0) || (c == 0xED && s[i] > 0x9F) ||
                         (c == 0xF0 && s[i] < 0x90) || (c == 0xF4 && s[i] > 0x8F)))
            return false;
        for (; more; more--)
            if ((s[i++] & 0xC0) != 0x80)
                return false;
    }
    return true;
}

CFStringRef CFStringCreateWithBytes(CFAllocatorRef a, const UInt8 *from, CFIndex length,
                                    CFStringEncoding e, Boolean external)
{
    (void)a, (void)external;
    if (e == kCFStringEncodingUTF8)
        return is_utf8(from, length) ? bytes(STRING, from, length) : NULL;
    // Any byte is a character of MacRoman. Which one does not matter here, so each is a '?'.
    struct cf *o = bytes(STRING, from, length);
    for (CFIndex i = 0; i < length; i++)
        if (o->bytes[i] & 0x80)
            o->bytes[i] = '?';
    return o;
}

CFStringRef CFStringCreateWithCString(CFAllocatorRef a, const char *text, CFStringEncoding e)
{
    return CFStringCreateWithBytes(a, (const UInt8 *)text, (CFIndex)strlen(text), e, false);
}

CFStringRef CFStringCreateWithFormat(CFAllocatorRef a, CFDictionaryRef options, CFStringRef format,
                                     ...)
{
    (void)a, (void)options;
    char text[256];
    va_list list;
    va_start(list, format);
    int n = vsnprintf(text, sizeof(text), check(format, STRING)->bytes, list);
    va_end(list);
    return bytes(STRING, text, n < (int)sizeof(text) ? n : (int)sizeof(text) - 1);
}

CFStringRef cf_constant(const char *text)
{
    static struct {
        const char *text;
        struct cf object;
    } table[128];
    for (size_t i = 0; i < sizeof(table) / sizeof(*table); i++) {
        if (!table[i].text) {
            table[i].text = text;
            table[i].object = (struct cf){.type = STRING,
                                          .references = -1,
                                          .bytes = (char *)(uintptr_t)text,
                                          .length = (CFIndex)strlen(text)};
        }
        if (table[i].text == text)
            return &table[i].object;
    }
    stop("more constants than places");
}

CFDataRef CFStringCreateExternalRepresentation(CFAllocatorRef a, CFStringRef p, CFStringEncoding e,
                                               UInt8 loss)
{
    (void)a, (void)loss;
    if (e != kCFStringEncodingUTF8)
        stop("encoding not in this stand-in");
    const struct cf *o = check(p, STRING);
    return bytes(DATA, o->bytes, o->length);
}

// As CoreFoundation does, a pointer only where the bytes are at hand: for ASCII.
const char *CFStringGetCStringPtr(CFStringRef p, CFStringEncoding e)
{
    const struct cf *o = check(p, STRING);
    (void)e;
    for (CFIndex i = 0; i < o->length; i++)
        if (o->bytes[i] & 0x80)
            return NULL;
    return o->bytes;
}

CFIndex CFStringGetLength(CFStringRef p)
{
    CFIndex units = 0;
    const struct cf *o = check(p, STRING);
    for (CFIndex i = 0; i < o->length; i++) {
        unsigned char c = (unsigned char)o->bytes[i];
        units += (c & 0xC0) == 0x80 ? 0 : c >= 0xF0 ? 2 : 1;
    }
    return units;
}

// The whole string alone, as UTF-8.
CFIndex CFStringGetBytes(CFStringRef p, CFRange range, CFStringEncoding e, UInt8 loss,
                         Boolean external, UInt8 *buffer, CFIndex size, CFIndex *used)
{
    const struct cf *o = check(p, STRING);
    (void)loss, (void)external;
    if (range.location != 0 || range.length != CFStringGetLength(p) || e != kCFStringEncodingUTF8)
        stop("part of a string, or an encoding not in this stand-in");
    *used = o->length;
    if (buffer && size < o->length)
        stop("a buffer too small for the string");
    if (buffer && o->length)
        memcpy(buffer, o->bytes, (size_t)o->length);
    return range.length;
}

CFUUIDRef CFUUIDCreateFromUUIDBytes(CFAllocatorRef a, CFUUIDBytes from)
{
    (void)a;
    return bytes(UUID, &from, sizeof(from));
}
CFUUIDBytes CFUUIDGetUUIDBytes(CFUUIDRef o)
{
    CFUUIDBytes to;
    memcpy(&to, check(o, UUID)->bytes, sizeof(to));
    return to;
}

CFDataRef CFDataCreate(CFAllocatorRef a, const UInt8 *from, CFIndex length)
{
    (void)a;
    return bytes(DATA, from, length);
}
CFMutableDataRef CFDataCreateMutable(CFAllocatorRef a, CFIndex capacity)
{
    (void)a, (void)capacity;
    return bytes(DATA, NULL, 0);
}
CFIndex CFDataGetLength(CFDataRef o)
{
    return check(o, DATA)->length;
}
const UInt8 *CFDataGetBytePtr(CFDataRef o)
{
    return (const UInt8 *)check(o, DATA)->bytes;
}

void CFDataIncreaseLength(CFMutableDataRef o, CFIndex extra)
{
    check(o, DATA);
    if (extra < 0)
        stop("negative length");
    char *grown = realloc(o->bytes, (size_t)(o->length + extra) + 1);
    if (!grown)
        stop("no memory");
    memset(grown + o->length, 0, (size_t)extra + 1);
    o->bytes = grown;
    o->length += extra;
}

void CFDataAppendBytes(CFMutableDataRef o, const UInt8 *from, CFIndex length)
{
    CFIndex at = check(o, DATA)->length;
    CFDataIncreaseLength(o, length);
    if (length)
        memcpy(o->bytes + at, from, (size_t)length);
}

static struct cf *collection(CFTypeID type, CFIndex capacity)
{
    if (capacity < 0)
        stop("negative capacity");
    if (capacity > cf_largest_capacity)
        cf_largest_capacity = capacity;
    struct cf *o = create(type);
    o->holds_keys = o->holds_values = true;
    return o;
}

static void append(struct cf *o, const void *item)
{
    if ((o->count & (o->count - 1)) == 0) {
        o->items = realloc(o->items, (size_t)(o->count ? 2 * o->count : 1) * sizeof(*o->items));
        if (!o->items)
            stop("no memory");
    }
    o->items[o->count++] = item;
}

CFMutableArrayRef CFArrayCreateMutable(CFAllocatorRef a, CFIndex capacity,
                                       const CFArrayCallBacks *c)
{
    (void)a;
    struct cf *o = collection(ARRAY, capacity);
    if (c && c->equal && c->equal != kCFTypeArrayCallBacks.equal)
        o->equal = (Boolean(*)(const void *, const void *))(uintptr_t)c->equal;
    o->holds_values = c && c->retain;
    o->by_address = !c || !c->equal;
    return o;
}
CFIndex CFArrayGetCount(CFArrayRef o)
{
    return check(o, ARRAY)->count;
}

const void *CFArrayGetValueAtIndex(CFArrayRef o, CFIndex i)
{
    if (i < 0 || i >= check(o, ARRAY)->count)
        stop("index outside the array");
    return o->items[i];
}

void CFArrayAppendValue(CFMutableArrayRef o, const void *value)
{
    check(o, ARRAY);
    append(o, o->holds_values ? CFRetain(value) : value);
}

void CFArrayApplyFunction(CFArrayRef o, CFRange range, CFArrayApplierFunction f, void *context)
{
    for (CFIndex i = 0; i < range.length; i++)
        f(CFArrayGetValueAtIndex(o, range.location + i), context);
}

CFMutableSetRef CFSetCreateMutable(CFAllocatorRef a, CFIndex capacity, const CFSetCallBacks *c)
{
    (void)a;
    cf_sets++;
    struct cf *o = collection(SET, capacity);
    o->holds_values = c && c->retain;
    o->by_address = !c || !c->equal;
    return o;
}
CFIndex CFSetGetCount(CFSetRef o)
{
    return check(o, SET)->count;
}

void CFSetGetValues(CFSetRef o, const void **values)
{
    check(o, SET);
    if (o->count)
        memcpy(values, o->items, (size_t)o->count * sizeof(*values));
}

void CFSetAddValue(CFMutableSetRef o, const void *value)
{
    check(o, SET);
    if (!find(o, value))
        append(o, o->holds_values ? CFRetain(value) : value);
}

void CFSetApplyFunction(CFSetRef o, CFSetApplierFunction f, void *context)
{
    check(o, SET);
    for (CFIndex i = 0; i < o->count; i++)
        f(o->items[i], context);
}

CFMutableDictionaryRef CFDictionaryCreateMutable(CFAllocatorRef a, CFIndex capacity,
                                                 const CFDictionaryKeyCallBacks *k,
                                                 const CFDictionaryValueCallBacks *v)
{
    (void)a;
    struct cf *o = collection(DICTIONARY, capacity);
    o->holds_keys = k && k->retain;
    o->holds_values = v && v->retain;
    o->by_address = !k || !k->equal;
    return o;
}

CFIndex CFDictionaryGetCount(CFDictionaryRef o)
{
    return check(o, DICTIONARY)->count / 2;
}

const void *CFDictionaryGetValue(CFDictionaryRef o, const void *key)
{
    const void **at = find(check(o, DICTIONARY), key);
    return at ? at[1] : NULL;
}

void CFDictionaryGetKeysAndValues(CFDictionaryRef o, const void **keys, const void **values)
{
    check(o, DICTIONARY);
    for (CFIndex i = 0; i < o->count; i += 2) {
        if (keys)
            keys[i / 2] = o->items[i];
        if (values)
            values[i / 2] = o->items[i + 1];
    }
}

void CFDictionarySetValue(CFMutableDictionaryRef o, const void *key, const void *value)
{
    const void **at = find(check(o, DICTIONARY), key);
    if (o->holds_values)
        CFRetain(value);
    if (at) {
        const void *old = at[1];
        at[1] = value;
        if (o->holds_values)
            CFRelease(old);
        return;
    }
    append(o, o->holds_keys ? CFRetain(key) : key);
    append(o, value);
}

void CFDictionaryAddValue(CFMutableDictionaryRef o, const void *key, const void *value)
{
    if (!find(check(o, DICTIONARY), key))
        CFDictionarySetValue(o, key, value);
}

void CFDictionaryApplyFunction(CFDictionaryRef o, CFDictionaryApplierFunction f, void *context)
{
    check(o, DICTIONARY);
    for (CFIndex i = 0; i < o->count; i += 2)
        f(o->items[i], o->items[i + 1], context);
}
