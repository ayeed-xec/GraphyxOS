// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "read.h"

#include <stdlib.h>
#include <string.h>

#include "CFXPCBridge.h"
#include "MessageShape.h"
#include "internal.h"
#include "power_keys.h"

// powerd reads these without another look at their type. The stand-in for CoreFoundation stops the
// test if one is not what it is read as.
static void use_assertion(CFDictionaryRef properties)
{
    const CFStringRef strings[] = {kIOPMAssertionTypeKey, kIOPMAssertionNameKey,
                                   kIOPMAssertionProcessNameKey, kIOPMAssertionActivityAction,
                                   kIOPMAssertionOnBehalfOfPIDReason};
    const CFStringRef numbers[] = {kIOPMAssertionLevelKey, kIOPMAssertionGlobalUniqueIDKey,
                                   kIOPMAssertionOnBehalfOfPID, kIOPMAssertionRetainCountKey};
    const CFStringRef dates[] = {kIOPMAssertionCreateDateKey, kIOPMAssertionActivityTime};
    CFTypeRef value;

    for (size_t i = 0; i < sizeof(strings) / sizeof(*strings); i++) {
        value = CFDictionaryGetValue(properties, strings[i]);
        if (value != NULL)
            (void)CFStringGetLength(value);
    }
    for (size_t i = 0; i < sizeof(numbers) / sizeof(*numbers); i++) {
        value = CFDictionaryGetValue(properties, numbers[i]);
        if (value != NULL)
            (void)CFNumberIsFloatType(value);
    }
    for (size_t i = 0; i < sizeof(dates) / sizeof(*dates); i++) {
        value = CFDictionaryGetValue(properties, dates[i]);
        if (value != NULL)
            (void)CFDateGetAbsoluteTime(value);
    }
}

CFTypeRef read_message(const uint8_t *from, size_t size)
{
    uint8_t *copy = malloc(size != 0 ? size : 1); // its end is the end of the block
    xpc_object_t message;
    xpc_object_t back;
    CFTypeRef object;
    CFTypeRef again;

    if (copy == NULL)
        return NULL;
    if (size != 0)
        memcpy(copy, from, size);
    message = xpc_deserialize(copy, size, NULL, 0);
    free(copy);
    if (message == NULL)
        return NULL;
    object = _CFXPCCreateCFObjectFromXPCObject(message);
    if (object != NULL) {
        // What came out of an XPC object fits into one, but for a date: it lost its last digits.
        back = _CFXPCCreateXPCObjectFromCFObject(object);
        again = back != NULL ? _CFXPCCreateCFObjectFromXPCObject(back) : NULL;
        if (back != NULL && again == NULL)
            abort();
        if (again != NULL)
            CFRelease(again);
        if (back != NULL)
            xpc_release(back);
        if (is_assertion(object))
            use_assertion(object);
        if (is_list_of_assertions(object)) {
            for (CFIndex i = 0; i < CFArrayGetCount(object); i++)
                use_assertion(CFArrayGetValueAtIndex(object, i));
        }
        (void)is_power_source(object);
        (void)is_power_event(object);
    }
    xpc_release(message);
    return object;
}
