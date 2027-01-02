// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// CoreFoundation's bridge to XPC objects (ADR-1284), which the power functions send and read
// requests with.

#include "test.h"

#include <math.h>
#include <string.h>
#include <xpc/xpc.h>

// Declared in CFXPCBridge.h, a private header of CoreFoundation.
xpc_object_t _CFXPCCreateXPCObjectFromCFObject(CFTypeRef object);
CFTypeRef _CFXPCCreateCFObjectFromXPCObject(xpc_object_t object);
xpc_object_t _CFXPCCreateXPCMessageWithCFObject(CFTypeRef object);
CFTypeRef _CFXPCCreateCFObjectFromXPCMessage(xpc_object_t message);

// There and back again gives an equal object, and releases what it takes.
static void round_trip(CFTypeRef object, xpc_type_t type)
{
    xpc_object_t there = _CFXPCCreateXPCObjectFromCFObject(object);
    CFTypeRef back;

    CHECK(there != NULL);
    if (there != NULL) {
        CHECK(xpc_get_type(there) == type);
        back = _CFXPCCreateCFObjectFromXPCObject(there);
        CHECK(back != NULL && CFEqual(back, object));
        if (back != NULL)
            CFRelease(back);
        xpc_release(there);
    }
    CFRelease(object);
}

static CFNumberRef number(int64_t value)
{
    return CFNumberCreate(NULL, kCFNumberSInt64Type, &value);
}

static CFTypeRef nested(int depth)
{
    CFTypeRef inner = CFRetain(CFSTR("in the middle"));

    while (depth-- > 0) {
        CFArrayRef outer = CFArrayCreate(NULL, &inner, 1, &kCFTypeArrayCallBacks);
        CFRelease(inner);
        inner = outer;
    }
    return inner;
}

static void values(void)
{
    const double real = 0.1;
    const UInt8 bytes[] = {0, 1, 255};
    const UniChar single[] = {0xd800}; // half of a pair: no UTF-8
    CFMutableDictionaryRef all = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                                           &kCFTypeDictionaryValueCallBacks);
    CFStringRef string;
    CFNumberRef one = number(1);

    round_trip(
        CFStringCreateWithCString(NULL, "caf\xc3\xa9 \xf0\x9f\x94\x8b", kCFStringEncodingUTF8),
        XPC_TYPE_STRING);
    round_trip(CFRetain(CFSTR("")), XPC_TYPE_STRING);
    round_trip(number(INT64_MIN), XPC_TYPE_INT64);
    round_trip(number(INT64_MAX), XPC_TYPE_INT64);
    round_trip(CFNumberCreate(NULL, kCFNumberDoubleType, &real), XPC_TYPE_DOUBLE);
    round_trip(CFRetain(kCFBooleanTrue), XPC_TYPE_BOOL);
    round_trip(CFRetain(kCFBooleanFalse), XPC_TYPE_BOOL);
    round_trip(CFRetain(kCFNull), XPC_TYPE_NULL);
    round_trip(CFDataCreate(NULL, bytes, sizeof(bytes)), XPC_TYPE_DATA);
    round_trip(CFDataCreate(NULL, bytes, 0), XPC_TYPE_DATA);
    round_trip(CFDateCreate(NULL, 789000000), XPC_TYPE_DATE);
    round_trip(CFUUIDCreate(NULL), XPC_TYPE_UUID);
    round_trip(CFArrayCreate(NULL, NULL, 0, &kCFTypeArrayCallBacks), XPC_TYPE_ARRAY);
    round_trip(nested(64), XPC_TYPE_ARRAY);
    CFDictionarySetValue(all, CFSTR("one"), one);
    CFDictionarySetValue(all, CFSTR("yes"), kCFBooleanTrue);
    CFDictionarySetValue(all, CFSTR("text"), CFSTR("some"));
    round_trip(CFRetain(all), XPC_TYPE_DICTIONARY);

    // What has no XPC form makes the whole fail; nothing is left out.
    string = CFStringCreateWithCharacters(NULL, single, 1);
    CHECK(_CFXPCCreateXPCObjectFromCFObject(string) == NULL);
    CFDictionarySetValue(all, CFSTR("half"), string);
    CHECK(_CFXPCCreateXPCObjectFromCFObject(all) == NULL);
    CFDictionaryRemoveValue(all, CFSTR("half"));
    CFDictionarySetValue(all, one, CFSTR("the key is a number"));
    CHECK(_CFXPCCreateXPCObjectFromCFObject(all) == NULL);
    CFRelease(string);
    string = CFStringCreateWithBytes(NULL, bytes, 2, kCFStringEncodingUTF8, false);
    CHECK(string != NULL && _CFXPCCreateXPCObjectFromCFObject(string) == NULL);
    CFRelease(string);
    CHECK(_CFXPCCreateXPCObjectFromCFObject(NULL) == NULL);
    CHECK(_CFXPCCreateXPCObjectFromCFObject(CFRunLoopGetCurrent()) == NULL);
    CFRelease(all);
    CFRelease(one);

    CFTypeRef deep = nested(65);
    CHECK(_CFXPCCreateXPCObjectFromCFObject(deep) == NULL);
    CFRelease(deep);

    CFDateRef late = CFDateCreate(NULL, 1e12);
    CHECK(_CFXPCCreateXPCObjectFromCFObject(late) == NULL);
    CFRelease(late);
}

static void from_xpc(void)
{
    xpc_object_t big = xpc_uint64_create(UINT64_MAX);
    CFTypeRef wide = _CFXPCCreateCFObjectFromXPCObject(big);
    xpc_object_t again = wide != NULL ? _CFXPCCreateXPCObjectFromCFObject(wide) : NULL;
    xpc_object_t bad = xpc_string_create("\xff\xfe");
    xpc_object_t message = xpc_dictionary_create(NULL, NULL, 0);
    xpc_object_t deep = xpc_array_create(NULL, 0);
    CFTypeRef converted;

    CHECK(again != NULL && xpc_get_type(again) == XPC_TYPE_UINT64 &&
          xpc_uint64_get_value(again) == UINT64_MAX);
    CHECK(_CFXPCCreateCFObjectFromXPCObject(NULL) == NULL);
    CHECK(_CFXPCCreateCFObjectFromXPCObject(bad) == NULL);

    xpc_dictionary_set_int64(message, "level", -3);
    converted = _CFXPCCreateCFObjectFromXPCMessage(message);
    CHECK(converted != NULL && CFDictionaryGetCount(converted) == 1);
    if (converted != NULL) {
        xpc_object_t back = _CFXPCCreateXPCMessageWithCFObject(converted);
        CHECK(back != NULL && xpc_equal(back, message));
        if (back != NULL)
            xpc_release(back);
        CFRelease(converted);
    }
    CHECK(_CFXPCCreateCFObjectFromXPCMessage(big) == NULL);
    CHECK(_CFXPCCreateXPCMessageWithCFObject(CFSTR("no dictionary")) == NULL);
    xpc_dictionary_set_value(message, "bad", bad);
    CHECK(_CFXPCCreateCFObjectFromXPCMessage(message) == NULL);

    for (int i = 0; i < 65; i++) {
        xpc_object_t outer = xpc_array_create(&deep, 1);
        xpc_release(deep);
        deep = outer;
    }
    CHECK(_CFXPCCreateCFObjectFromXPCObject(deep) == NULL);

    if (wide != NULL)
        CFRelease(wide);
    if (again != NULL)
        xpc_release(again);
    xpc_release(big);
    xpc_release(bad);
    xpc_release(message);
    xpc_release(deep);
}

void bridge(void)
{
    values();
    from_xpc();
}
