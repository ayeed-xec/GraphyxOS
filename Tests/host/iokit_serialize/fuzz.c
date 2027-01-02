// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Any bytes, in either form. What is read must be written and read again to the same bytes, and
// nothing may be left over.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFSerialize.h>
#include <IOKit/IOCFUnserialize.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *from, size_t size);

static void same_again(CFTypeRef o, CFOptionFlags form)
{
    CFDataRef first = IOCFSerialize(o, form);
    if (!first)
        return; // the XML form has no real numbers
    const char *bytes = (const char *)CFDataGetBytePtr(first);
    size_t size = (size_t)CFDataGetLength(first);
    CFTypeRef read = IOCFUnserializeWithSize(bytes, size, NULL, 0, NULL);
    // a string may hold a zero, which XML cannot
    bool can = form == kIOCFSerializeToBinary || strlen(bytes) + 1 == size;
    if (!read && can)
        abort();
    if (read) {
        CFDataRef second = IOCFSerialize(read, form);
        if (can && (!second || (size_t)CFDataGetLength(second) != size ||
                    memcmp(bytes, CFDataGetBytePtr(second), size)))
            abort();
        if (second)
            CFRelease(second);
        CFRelease(read);
    }
    CFRelease(first);
}

int LLVMFuzzerTestOneInput(const uint8_t *from, size_t size)
{
    char *copy = malloc(size ? size : 1);
    CFStringRef error = NULL;
    if (!copy)
        return 0;
    if (size)
        memcpy(copy, from, size);
    cf_comparisons = 0;
    cf_sets = 0;
    cf_most_comparisons = 200000;
    CFTypeRef o = IOCFUnserializeWithSize(copy, size, NULL, 0, &error);
    if (error)
        CFRelease(error);
    if (o) {
        // Members of a set that become equal while they are read are one member the next time.
        if (!cf_sets) {
            same_again(o, kIOCFSerializeToBinary);
            same_again(o, 0);
        }
        CFRelease(o);
    }
    free(copy);
    if (cf_alive)
        abort();
    return 0;
}
