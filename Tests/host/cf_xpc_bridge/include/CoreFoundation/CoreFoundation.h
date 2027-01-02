// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The part of CoreFoundation that IOKit's readers and writers of property lists
// use, for Linux. cf.c implements it strictly: a wrong type, a null or a freed
// object stops the test.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CF_RETURNS_RETAINED

typedef unsigned char Boolean;
typedef unsigned char UInt8;
typedef signed char SInt8;
typedef int16_t SInt16;
typedef int32_t SInt32;
typedef int64_t SInt64;
typedef long CFIndex;
typedef unsigned long CFTypeID, CFOptionFlags, CFHashCode;
typedef uint32_t CFStringEncoding;
typedef CFIndex CFNumberType;
typedef double CFAbsoluteTime, CFTimeInterval;
typedef struct {
    CFIndex location, length;
} CFRange;

// CoreFoundation's own types let one pointer stand for another in the same way.
typedef const void *CFTypeRef;
typedef const struct cf *CFAllocatorRef, *CFBooleanRef, *CFNumberRef, *CFStringRef;
typedef const struct cf *CFDateRef, *CFUUIDRef, *CFNullRef;
typedef const struct cf *CFDataRef, *CFArrayRef, *CFSetRef, *CFDictionaryRef;
typedef struct cf *CFMutableDataRef, *CFMutableArrayRef, *CFMutableSetRef, *CFMutableDictionaryRef;

typedef struct {
    CFIndex version;
    const void *retain, *release, *copy, *equal, *hash;
} CFDictionaryKeyCallBacks;
typedef struct {
    CFIndex version;
    const void *retain, *release, *copy, *equal;
} CFDictionaryValueCallBacks;
typedef CFDictionaryValueCallBacks CFArrayCallBacks, CFSetCallBacks;
typedef void (*CFDictionaryApplierFunction)(const void *, const void *, void *);
typedef void (*CFArrayApplierFunction)(const void *, void *);
typedef CFArrayApplierFunction CFSetApplierFunction;

enum {
    kCFNumberSInt8Type = 1,
    kCFNumberSInt16Type,
    kCFNumberSInt32Type,
    kCFNumberSInt64Type,
    kCFNumberFloat32Type,
    kCFNumberFloat64Type,
    kCFNumberCharType,
    kCFNumberShortType,
    kCFNumberIntType,
    kCFNumberLongType,
    kCFNumberLongLongType,
    kCFNumberFloatType,
    kCFNumberDoubleType,
    kCFNumberCFIndexType,
    kCFNumberNSIntegerType,
    kCFNumberCGFloatType,
    kCFNumberSInt128Type, // private in CoreFoundation
};
typedef struct {
    int64_t high;
    uint64_t low;
} CFSInt128Struct;
typedef struct {
    UInt8 byte[16];
} CFUUIDBytes;
enum { kCFStringEncodingMacRoman = 0, kCFStringEncodingUTF8 = 0x08000100 };

#define kCFAllocatorDefault ((CFAllocatorRef)0)
#define kCFAbsoluteTimeIntervalSince1970 978307200.0
extern const CFNullRef kCFNull;
extern const CFBooleanRef kCFBooleanTrue, kCFBooleanFalse;
extern const CFDictionaryKeyCallBacks kCFTypeDictionaryKeyCallBacks;
extern const CFDictionaryValueCallBacks kCFTypeDictionaryValueCallBacks;
extern const CFArrayCallBacks kCFTypeArrayCallBacks, kCFTypeSetCallBacks;

CFStringRef cf_constant(const char *text);
#define CFSTR(text) cf_constant(text)

CFTypeRef CFRetain(CFTypeRef o);
void CFRelease(CFTypeRef o);
Boolean CFEqual(CFTypeRef a, CFTypeRef b);
CFTypeID CFGetTypeID(CFTypeRef o);
CFTypeID CFNullGetTypeID(void), CFBooleanGetTypeID(void), CFNumberGetTypeID(void);
CFTypeID CFStringGetTypeID(void), CFDataGetTypeID(void), CFArrayGetTypeID(void);
CFTypeID CFSetGetTypeID(void), CFDictionaryGetTypeID(void);
CFTypeID CFDateGetTypeID(void), CFUUIDGetTypeID(void);

Boolean CFBooleanGetValue(CFBooleanRef o);
CFNumberRef CFNumberCreate(CFAllocatorRef a, CFNumberType type, const void *value);
CFNumberType CFNumberGetType(CFNumberRef o);
Boolean CFNumberGetValue(CFNumberRef o, CFNumberType type, void *value);
Boolean CFNumberIsFloatType(CFNumberRef o);

CFDateRef CFDateCreate(CFAllocatorRef a, CFAbsoluteTime at);
CFAbsoluteTime CFDateGetAbsoluteTime(CFDateRef o);
CFUUIDRef CFUUIDCreateFromUUIDBytes(CFAllocatorRef a, CFUUIDBytes bytes);
CFUUIDBytes CFUUIDGetUUIDBytes(CFUUIDRef o);

CFStringRef CFStringCreateWithBytes(CFAllocatorRef a, const UInt8 *bytes, CFIndex length,
                                    CFStringEncoding e, Boolean external);
CFStringRef CFStringCreateWithCString(CFAllocatorRef a, const char *text, CFStringEncoding e);
CFStringRef CFStringCreateWithFormat(CFAllocatorRef a, CFDictionaryRef options, CFStringRef format,
                                     ...);
CFDataRef CFStringCreateExternalRepresentation(CFAllocatorRef a, CFStringRef o, CFStringEncoding e,
                                               UInt8 loss);
const char *CFStringGetCStringPtr(CFStringRef o, CFStringEncoding e);
CFIndex CFStringGetLength(CFStringRef o);
CFIndex CFStringGetBytes(CFStringRef o, CFRange range, CFStringEncoding e, UInt8 loss,
                         Boolean external, UInt8 *buffer, CFIndex size, CFIndex *used);

CFDataRef CFDataCreate(CFAllocatorRef a, const UInt8 *bytes, CFIndex length);
CFMutableDataRef CFDataCreateMutable(CFAllocatorRef a, CFIndex capacity);
CFIndex CFDataGetLength(CFDataRef o);
const UInt8 *CFDataGetBytePtr(CFDataRef o);
void CFDataAppendBytes(CFMutableDataRef o, const UInt8 *bytes, CFIndex length);
void CFDataIncreaseLength(CFMutableDataRef o, CFIndex extra);

static inline CFRange CFRangeMake(CFIndex location, CFIndex length)
{
    return (CFRange){location, length};
}
CFMutableArrayRef CFArrayCreateMutable(CFAllocatorRef a, CFIndex capacity,
                                       const CFArrayCallBacks *c);
CFIndex CFArrayGetCount(CFArrayRef o);
const void *CFArrayGetValueAtIndex(CFArrayRef o, CFIndex i);
void CFArrayAppendValue(CFMutableArrayRef o, const void *value);
void CFArrayApplyFunction(CFArrayRef o, CFRange range, CFArrayApplierFunction f, void *context);

CFMutableSetRef CFSetCreateMutable(CFAllocatorRef a, CFIndex capacity, const CFSetCallBacks *c);
CFIndex CFSetGetCount(CFSetRef o);
void CFSetGetValues(CFSetRef o, const void **values);
void CFSetAddValue(CFMutableSetRef o, const void *value);
void CFSetApplyFunction(CFSetRef o, CFSetApplierFunction f, void *context);

CFMutableDictionaryRef CFDictionaryCreateMutable(CFAllocatorRef a, CFIndex capacity,
                                                 const CFDictionaryKeyCallBacks *k,
                                                 const CFDictionaryValueCallBacks *v);
CFIndex CFDictionaryGetCount(CFDictionaryRef o);
const void *CFDictionaryGetValue(CFDictionaryRef o, const void *key);
void CFDictionaryGetKeysAndValues(CFDictionaryRef o, const void **keys, const void **values);
void CFDictionaryAddValue(CFMutableDictionaryRef o, const void *key, const void *value);
void CFDictionarySetValue(CFMutableDictionaryRef o, const void *key, const void *value);
void CFDictionaryApplyFunction(CFDictionaryRef o, CFDictionaryApplierFunction f, void *context);

// For the tests: objects that are alive, and the largest capacity asked for since it was last 0.
extern long cf_alive;
extern CFIndex cf_largest_capacity;
// Sets that were made.
extern long cf_sets;
// Comparisons so far, and after how many two objects simply count as different.
extern unsigned long cf_comparisons, cf_most_comparisons;
