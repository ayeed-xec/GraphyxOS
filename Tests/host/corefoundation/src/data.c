// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// CFData and CFMutableData.
//
// What differs from the real runtime:
// - Immutable bytes are one malloc block of exactly the length, and under the address sanitizer the
//   spare room of a mutable object is poisoned, so an access past the length is reported.
// - Changing an immutable object, a range outside the data and a NULL source abort. The real
//   runtime checks the first only in its debug build.
// - The description is the simple one, without the bytes.
#include "standin.h"

#include <CoreFoundation/CFData.h>
#include <stdlib.h>
#include <string.h>

#if defined(__has_feature)
#if __has_feature(address_sanitizer) && !defined(__SANITIZE_ADDRESS__)
#define __SANITIZE_ADDRESS__ 1
#endif
#endif
#ifdef __SANITIZE_ADDRESS__
#include <sanitizer/asan_interface.h>
#else
#define ASAN_POISON_MEMORY_REGION(address, size) ((void)(address), (void)(size))
#define ASAN_UNPOISON_MEMORY_REGION(address, size) ((void)(address), (void)(size))
#endif

struct __CFData {
    CFRuntimeBase base;
    UInt8 *bytes;
    CFIndex length;
    CFIndex capacity; // of the block at `bytes`; 0 for an immutable object
    CFIndex limit;    // the most a mutable object may hold; 0 for no limit
    bool is_mutable;
    CFAllocatorRef deallocator; // of bytes that were not copied, else NULL
};

static void data_finalize(CFTypeRef cf)
{
    CFDataRef data = cf;

    if (data->deallocator != NULL) {
        CFAllocatorDeallocate(data->deallocator, data->bytes);
        CFRelease(data->deallocator);
    }
    else {
        free(data->bytes);
    }
}

static Boolean data_equal(CFTypeRef cf1, CFTypeRef cf2)
{
    CFDataRef a = cf1, b = cf2;

    return a->length == b->length &&
           (a->length == 0 || memcmp(a->bytes, b->bytes, (size_t)a->length) == 0);
}

static CFHashCode data_hash(CFTypeRef cf)
{
    CFDataRef data = cf;
    CFHashCode hash = (CFHashCode)data->length;

    for (CFIndex i = 0; i < data->length; i++)
        hash = hash * 31 + data->bytes[i];
    return hash;
}

const CFRuntimeClass data_class = {
    .className = "CFData", .finalize = data_finalize, .equal = data_equal, .hash = data_hash};

CFTypeID CFDataGetTypeID(void)
{
    return TYPE_DATA;
}

static struct __CFData *data_new(CFAllocatorRef allocator)
{
    return (struct __CFData *)(uintptr_t)_CFRuntimeCreateInstance(
        allocator, TYPE_DATA, sizeof(struct __CFData) - sizeof(CFRuntimeBase), NULL);
}

static void check_source(const UInt8 *bytes, CFIndex length, const char *function)
{
    if (length < 0 || (bytes == NULL && length > 0))
        standin_die("%s: %ld bytes at %p", function, (long)length, (const void *)bytes);
}

// Gives the data this length. New bytes are not set.
static void set_length(CFMutableDataRef data, CFIndex length, const char *function)
{
    standin_check(data, TYPE_DATA, function);
    if (!data->is_mutable)
        standin_die("%s: data %p is immutable", function, (void *)data);
    if (length < 0)
        standin_die("%s: a length of %ld", function, (long)length);
    if (data->limit > 0 && length > data->limit)
        standin_die("%s: %ld bytes in data that holds at most %ld", function, (long)length,
                    (long)data->limit);
    ASAN_UNPOISON_MEMORY_REGION(data->bytes, (size_t)data->capacity);
    if (length > data->capacity || data->bytes == NULL) {
        data->capacity = standin_grow(data->capacity, length);
        data->bytes = standin_realloc(data->bytes, (size_t)data->capacity);
    }
    data->length = length;
    ASAN_POISON_MEMORY_REGION(data->bytes + length, (size_t)(data->capacity - length));
}

CFDataRef CFDataCreate(CFAllocatorRef allocator, const UInt8 *bytes, CFIndex length)
{
    check_source(bytes, length, __func__);

    struct __CFData *data = data_new(allocator);

    // As on macOS since 10.7, empty data has no byte pointer.
    if (data != NULL && length > 0) {
        data->bytes = standin_alloc((size_t)length);
        memcpy(data->bytes, bytes, (size_t)length);
        data->length = length;
    }
    return data;
}

CFDataRef CFDataCreateWithBytesNoCopy(CFAllocatorRef allocator, const UInt8 *bytes, CFIndex length,
                                      CFAllocatorRef bytesDeallocator)
{
    check_source(bytes, length, __func__);

    struct __CFData *data = data_new(allocator);

    if (data != NULL) {
        data->bytes = (UInt8 *)(uintptr_t)bytes;
        data->length = length;
        data->deallocator =
            CFRetain(bytesDeallocator != NULL ? bytesDeallocator : CFAllocatorGetDefault());
    }
    return data;
}

CFDataRef CFDataCreateCopy(CFAllocatorRef allocator, CFDataRef theData)
{
    standin_check(theData, TYPE_DATA, __func__);
    // Bytes of someone else may go away, so only data that owns its bytes is shared.
    if (!theData->is_mutable && theData->deallocator == NULL && allocator != kCFAllocatorNull)
        return CFRetain(theData);
    return CFDataCreate(allocator, theData->bytes, theData->length);
}

CFMutableDataRef CFDataCreateMutable(CFAllocatorRef allocator, CFIndex capacity)
{
    if (capacity < 0)
        standin_die("%s: a capacity of %ld", __func__, (long)capacity);

    struct __CFData *data = data_new(allocator);

    if (data != NULL) {
        data->is_mutable = true;
        data->limit = capacity;
        set_length(data, 0, __func__);
    }
    return data;
}

CFMutableDataRef CFDataCreateMutableCopy(CFAllocatorRef allocator, CFIndex capacity,
                                         CFDataRef theData)
{
    standin_check(theData, TYPE_DATA, __func__);

    CFMutableDataRef data = CFDataCreateMutable(allocator, capacity);

    if (data != NULL)
        CFDataAppendBytes(data, theData->bytes, theData->length);
    return data;
}

CFIndex CFDataGetLength(CFDataRef theData)
{
    standin_check(theData, TYPE_DATA, __func__);
    return theData->length;
}

const UInt8 *CFDataGetBytePtr(CFDataRef theData)
{
    standin_check(theData, TYPE_DATA, __func__);
    return theData->bytes;
}

UInt8 *CFDataGetMutableBytePtr(CFMutableDataRef theData)
{
    standin_check(theData, TYPE_DATA, __func__);
    if (!theData->is_mutable)
        standin_die("%s: data %p is immutable", __func__, (void *)theData);
    return theData->bytes;
}

static void check_range(CFDataRef data, CFRange range, const char *function)
{
    standin_check(data, TYPE_DATA, function);
    if (!standin_range_ok(range, data->length))
        standin_die("%s: range {%ld, %ld} in data of %ld bytes", function, (long)range.location,
                    (long)range.length, (long)data->length);
}

void CFDataGetBytes(CFDataRef theData, CFRange range, UInt8 *buffer)
{
    check_range(theData, range, __func__);
    if (range.length > 0)
        memcpy(buffer, theData->bytes + range.location, (size_t)range.length);
}

void CFDataSetLength(CFMutableDataRef theData, CFIndex length)
{
    CFIndex old = CFDataGetLength(theData);

    set_length(theData, length, __func__);
    if (length > old)
        memset(theData->bytes + old, 0, (size_t)(length - old));
}

void CFDataIncreaseLength(CFMutableDataRef theData, CFIndex extraLength)
{
    CFIndex old = CFDataGetLength(theData);

    if (extraLength < 0 || extraLength > LONG_MAX - old)
        standin_die("%s: %ld more bytes", __func__, (long)extraLength);
    CFDataSetLength(theData, old + extraLength);
}

void CFDataAppendBytes(CFMutableDataRef theData, const UInt8 *bytes, CFIndex length)
{
    CFIndex old = CFDataGetLength(theData);

    check_source(bytes, length, __func__);
    if (length > LONG_MAX - old)
        standin_die("%s: %ld more bytes", __func__, (long)length);

    // The source may be the data's own bytes, which move when the block grows.
    uintptr_t start = (uintptr_t)theData->bytes;
    bool own = old > 0 && (uintptr_t)bytes >= start && (uintptr_t)bytes < start + (uintptr_t)old;
    size_t offset = own ? (uintptr_t)bytes - start : 0;

    if (own && length > old - (CFIndex)offset)
        standin_die("%s: the source runs past the end of the data", __func__);
    set_length(theData, old + length, __func__);
    if (length > 0)
        memcpy(theData->bytes + old, own ? theData->bytes + offset : bytes, (size_t)length);
}

void CFDataDeleteBytes(CFMutableDataRef theData, CFRange range)
{
    check_range(theData, range, __func__);
    if (!theData->is_mutable)
        standin_die("%s: data %p is immutable", __func__, (void *)theData);

    CFIndex end = range.location + range.length;

    memmove(theData->bytes + range.location, theData->bytes + end, (size_t)(theData->length - end));
    set_length(theData, theData->length - range.length, __func__);
}
