/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The bridge between CoreFoundation and XPC objects; CFXPCBridge.h says what it
 * does.
 *
 * An XPC object often comes from another program, so the way back takes nothing
 * for granted: a string has to be UTF-8, and a list can only be so deep. Both
 * ways answer NULL for the whole rather than leave something out.
 */

#include "CFXPCBridge.h"
#include "CFInternal.h"
#include <CoreFoundation/CFNumber_Private.h>
#include <CoreFoundation/CoreFoundation.h>

#include <math.h>
#include <string.h>

enum { kDeepest = 64 }; /* as deep as libxpc reads a message */

/* The functions, and not the macros that send a message in Objective-C. */
#define DROP(object) (xpc_release)(object)

static xpc_object_t copyXPC(CFTypeRef object, int depth);
static CFTypeRef copyCF(xpc_object_t object, int depth);

/* The characters as UTF-8 with a zero at the end, in a block the caller frees.
   NULL if the string has a zero inside, which an XPC string would end at. */
static char *copyUTF8(CFStringRef string)
{
    const CFRange all = CFRangeMake(0, CFStringGetLength(string));
    CFIndex size = 0;
    char *bytes;

    if (CFStringGetBytes(string, all, kCFStringEncodingUTF8, 0, false, NULL, 0, &size) !=
        all.length)
        return NULL;
    bytes = malloc((size_t)size + 1);
    if (bytes == NULL)
        return NULL;
    (void)CFStringGetBytes(string, all, kCFStringEncodingUTF8, 0, false, (UInt8 *)bytes, size,
                           &size);
    bytes[size] = 0;
    if (strlen(bytes) != (size_t)size) {
        free(bytes);
        return NULL;
    }
    return bytes;
}

static xpc_object_t copyNumber(CFNumberRef number)
{
    CFSInt128Struct wide;
    int64_t value;
    double real;

    if (CFNumberIsFloatType(number))
        return CFNumberGetValue(number, kCFNumberDoubleType, &real) ? xpc_double_create(real)
                                                                    : NULL;
    /* Ask for the whole: a narrower type gets the low half of a wide number. */
    if (!CFNumberGetValue(number, kCFNumberSInt128Type, &wide))
        return NULL;
    value = (int64_t)wide.low;
    if (wide.high == (value < 0 ? -1 : 0))
        return xpc_int64_create(value);
    /* What only an unsigned number of 64 bits holds. */
    if (wide.high == 0)
        return xpc_uint64_create(wide.low);
    return NULL;
}

/* An XPC date counts nanoseconds from 1970 in 64 bits. */
static xpc_object_t copyDate(CFDateRef date)
{
    const double since1970 = CFDateGetAbsoluteTime(date) + kCFAbsoluteTimeIntervalSince1970;
    const double nanoseconds = rint(since1970 * 1e9);

    if (!(nanoseconds >= -0x1p63 && nanoseconds < 0x1p63))
        return NULL;
    return xpc_date_create((int64_t)nanoseconds);
}

static xpc_object_t copyArray(CFArrayRef array, int depth)
{
    const CFIndex count = CFArrayGetCount(array);
    xpc_object_t result = xpc_array_create(NULL, 0);

    for (CFIndex i = 0; i < count; i++) {
        xpc_object_t value = copyXPC(CFArrayGetValueAtIndex(array, i), depth + 1);
        if (value == NULL) {
            DROP(result);
            return NULL;
        }
        xpc_array_append_value(result, value);
        DROP(value);
    }
    return result;
}

struct entries {
    xpc_object_t result;
    int depth;
    bool good;
};

static void addEntry(const void *key, const void *value, void *context)
{
    struct entries *entries = context;
    xpc_object_t converted;
    char *name;

    if (!entries->good)
        return;
    name = CFGetTypeID(key) == CFStringGetTypeID() ? copyUTF8(key) : NULL;
    converted = name != NULL ? copyXPC(value, entries->depth + 1) : NULL;
    if (converted != NULL) {
        xpc_dictionary_set_value(entries->result, name, converted);
        DROP(converted);
    }
    else {
        entries->good = false;
    }
    free(name);
}

static xpc_object_t copyDictionary(CFDictionaryRef dictionary, int depth)
{
    struct entries entries = {xpc_dictionary_create(NULL, NULL, 0), depth, true};

    CFDictionaryApplyFunction(dictionary, addEntry, &entries);
    if (entries.good)
        return entries.result;
    DROP(entries.result);
    return NULL;
}

static xpc_object_t copyXPC(CFTypeRef object, int depth)
{
    CFTypeID type;

    if (object == NULL || depth > kDeepest)
        return NULL;
    type = CFGetTypeID(object);
    if (type == CFStringGetTypeID()) {
        char *bytes = copyUTF8(object);
        xpc_object_t string = bytes != NULL ? xpc_string_create(bytes) : NULL;
        free(bytes);
        return string;
    }
    if (type == CFNumberGetTypeID())
        return copyNumber(object);
    if (type == CFBooleanGetTypeID())
        return xpc_bool_create(CFBooleanGetValue(object));
    if (type == CFDictionaryGetTypeID())
        return copyDictionary(object, depth);
    if (type == CFArrayGetTypeID())
        return copyArray(object, depth);
    if (type == CFDataGetTypeID())
        return xpc_data_create(CFDataGetBytePtr(object), (size_t)CFDataGetLength(object));
    if (type == CFDateGetTypeID())
        return copyDate(object);
    if (type == CFUUIDGetTypeID()) {
        const CFUUIDBytes bytes = CFUUIDGetUUIDBytes(object);
        return xpc_uuid_create((const uint8_t *)&bytes);
    }
    if (type == CFNullGetTypeID())
        return xpc_null_create();
    return NULL;
}

static CFTypeRef copyUnsigned(uint64_t value)
{
    const CFSInt128Struct wide = {0, value};

    if (value <= INT64_MAX)
        return CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &value);
    return CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt128Type, &wide);
}

static CFTypeRef copyCFArray(xpc_object_t array, int depth)
{
    const size_t count = xpc_array_get_count(array);
    CFMutableArrayRef result = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);

    for (size_t i = 0; i < count; i++) {
        CFTypeRef value = copyCF(xpc_array_get_value(array, i), depth + 1);
        if (value == NULL) {
            CFRelease(result);
            return NULL;
        }
        CFArrayAppendValue(result, value);
        CFRelease(value);
    }
    return result;
}

static CFTypeRef copyCFDictionary(xpc_object_t dictionary, int depth)
{
    CFMutableDictionaryRef result = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const bool good = xpc_dictionary_apply(dictionary, ^bool(const char *name, xpc_object_t value) {
      CFStringRef key = CFStringCreateWithCString(kCFAllocatorDefault, name, kCFStringEncodingUTF8);
      CFTypeRef converted = key != NULL ? copyCF(value, depth + 1) : NULL;

      if (converted != NULL) {
          CFDictionarySetValue(result, key, converted);
          CFRelease(converted);
      }
      if (key != NULL)
          CFRelease(key);
      return converted != NULL;
    });

    if (good)
        return result;
    CFRelease(result);
    return NULL;
}

static CFTypeRef copyCF(xpc_object_t object, int depth)
{
    xpc_type_t type;

    if (object == NULL || depth > kDeepest)
        return NULL;
    type = xpc_get_type(object);
    if (type == XPC_TYPE_STRING)
        return CFStringCreateWithBytes(
            kCFAllocatorDefault, (const UInt8 *)xpc_string_get_string_ptr(object),
            (CFIndex)xpc_string_get_length(object), kCFStringEncodingUTF8, false);
    if (type == XPC_TYPE_INT64) {
        const int64_t value = xpc_int64_get_value(object);
        return CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &value);
    }
    if (type == XPC_TYPE_UINT64)
        return copyUnsigned(xpc_uint64_get_value(object));
    if (type == XPC_TYPE_DOUBLE) {
        const double value = xpc_double_get_value(object);
        return CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &value);
    }
    if (type == XPC_TYPE_BOOL)
        return CFRetain(xpc_bool_get_value(object) ? kCFBooleanTrue : kCFBooleanFalse);
    if (type == XPC_TYPE_DICTIONARY)
        return copyCFDictionary(object, depth);
    if (type == XPC_TYPE_ARRAY)
        return copyCFArray(object, depth);
    if (type == XPC_TYPE_DATA)
        return CFDataCreate(kCFAllocatorDefault, xpc_data_get_bytes_ptr(object),
                            (CFIndex)xpc_data_get_length(object));
    if (type == XPC_TYPE_DATE)
        return CFDateCreate(kCFAllocatorDefault, (double)xpc_date_get_value(object) / 1e9 -
                                                     kCFAbsoluteTimeIntervalSince1970);
    if (type == XPC_TYPE_UUID) {
        CFUUIDBytes bytes;
        memcpy(&bytes, xpc_uuid_get_bytes(object), sizeof(bytes));
        return CFUUIDCreateFromUUIDBytes(kCFAllocatorDefault, bytes);
    }
    if (type == XPC_TYPE_NULL)
        return CFRetain(kCFNull);
    return NULL;
}

xpc_object_t _CFXPCCreateXPCObjectFromCFObject(CFTypeRef object)
{
    return copyXPC(object, 0);
}

CFTypeRef _CFXPCCreateCFObjectFromXPCObject(xpc_object_t object)
{
    return copyCF(object, 0);
}

xpc_object_t _CFXPCCreateXPCMessageWithCFObject(CFTypeRef object)
{
    if (object == NULL || CFGetTypeID(object) != CFDictionaryGetTypeID())
        return NULL;
    return copyXPC(object, 0);
}

CFTypeRef _CFXPCCreateCFObjectFromXPCMessage(xpc_object_t message)
{
    if (message == NULL || xpc_get_type(message) != XPC_TYPE_DICTIONARY)
        return NULL;
    return copyCF(message, 0);
}
