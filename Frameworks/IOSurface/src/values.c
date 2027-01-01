// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The attached values: one property list for a surface, which the kernel keeps as bytes.

#include <stdlib.h>

#include "IOSurfaceConnection.h"
#include "surface.h"

// What there is, to be changed; empty when there is nothing. NULL: no memory.
static CFMutableDictionaryRef values_read(IOSurfaceRef surface, uint32_t *edition)
{
    CFMutableDictionaryRef values = NULL;
    size_t size = 0;
    uint8_t *bytes = malloc(kIOSurfaceValuesMax);
    if (bytes == NULL)
        return NULL;
    if (connection_copy_values(surface->info.identifier, bytes, &size, edition) == KERN_SUCCESS) {
        CFPropertyListRef list = NULL;
        if (size != 0) {
            const CFDataRef data =
                CFDataCreateWithBytesNoCopy(NULL, bytes, (CFIndex)size, kCFAllocatorNull);
            if (data != NULL) {
                list =
                    CFPropertyListCreateWithData(NULL, data, kCFPropertyListImmutable, NULL, NULL);
                CFRelease(data);
            }
        }
        // What another process wrote may be anything.
        if (list != NULL && CFGetTypeID(list) == CFDictionaryGetTypeID())
            values = CFDictionaryCreateMutableCopy(NULL, 0, list);
        else
            values = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                               &kCFTypeDictionaryValueCallBacks);
        if (list != NULL)
            CFRelease(list);
    }
    free(bytes);
    return values;
}

static void merge(const void *key, const void *value, void *context)
{
    CFDictionarySetValue(context, key, value);
}

// `more` is put in, or `without` taken out, or with neither all of it. What another process
// changes at the same time stays.
static void values_change(IOSurfaceRef surface, CFDictionaryRef more, CFStringRef without)
{
    kern_return_t result = kIOReturnBusy;
    while (result == kIOReturnBusy) {
        uint32_t edition = 0;
        CFMutableDictionaryRef values = values_read(surface, &edition);
        CFDataRef data = NULL;
        if (values == NULL)
            return;
        if (more != NULL)
            CFDictionaryApplyFunction(more, merge, values);
        else if (without != NULL)
            CFDictionaryRemoveValue(values, without);
        else
            CFDictionaryRemoveAllValues(values);
        const bool any = CFDictionaryGetCount(values) != 0;
        if (any)
            data =
                CFPropertyListCreateData(NULL, values, kCFPropertyListBinaryFormat_v1_0, 0, NULL);
        CFRelease(values);
        if (any && data == NULL)
            return; // no property list
        result = connection_set_values(surface->info.identifier, edition,
                                       data != NULL ? CFDataGetBytePtr(data) : NULL,
                                       data != NULL ? (size_t)CFDataGetLength(data) : 0);
        if (data != NULL)
            CFRelease(data);
    }
}

void IOSurfaceSetValue(IOSurfaceRef buffer, CFStringRef key, CFTypeRef value)
{
    const void *keys[] = {key}, *values[] = {value};
    const CFDictionaryRef one = CFDictionaryCreate(
        NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (one == NULL)
        return;
    values_change(buffer, one, NULL);
    CFRelease(one);
}

void IOSurfaceSetValues(IOSurfaceRef buffer, CFDictionaryRef keysAndValues)
{
    values_change(buffer, keysAndValues, NULL);
}

void IOSurfaceRemoveValue(IOSurfaceRef buffer, CFStringRef key)
{
    values_change(buffer, NULL, key);
}

void IOSurfaceRemoveAllValues(IOSurfaceRef buffer)
{
    values_change(buffer, NULL, NULL);
}

CFTypeRef IOSurfaceCopyValue(IOSurfaceRef buffer, CFStringRef key)
{
    uint32_t edition;
    CFMutableDictionaryRef values = values_read(buffer, &edition);
    CFTypeRef value = NULL;
    if (values != NULL) {
        value = CFDictionaryGetValue(values, key);
        if (value != NULL)
            CFRetain(value);
        CFRelease(values);
    }
    return value;
}

CFDictionaryRef IOSurfaceCopyAllValues(IOSurfaceRef buffer)
{
    uint32_t edition;
    CFMutableDictionaryRef values = values_read(buffer, &edition);
    if (values != NULL && CFDictionaryGetCount(values) == 0) {
        CFRelease(values);
        values = NULL;
    }
    return values;
}
