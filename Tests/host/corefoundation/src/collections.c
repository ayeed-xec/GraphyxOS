// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// CFArray and CFDictionary, immutable and mutable.
//
// What differs from the real runtime:
// - A dictionary is a list searched from the start. CFDictionaryGetKeysAndValues gives the order of
//   insertion; the real order is not defined, so a test must not depend on it.
// - An index outside the collection, a change of an immutable collection and a callback structure
// of
//   a version other than 0 abort. The real runtime checks some of this only in its debug build.
// - A copy is always a new object.
// - The description is the simple one, without the values.
// - Left out: search from the end, sorting, binary search, exchange, replacement of a range, counts
//   of a key or value, and kCFCopyStringDictionaryKeyCallBacks.
#include "standin.h"

#include <CoreFoundation/CFArray.h>
#include <CoreFoundation/CFDictionary.h>
#include <stdlib.h>
#include <string.h>

// The callbacks for Core Foundation objects

static const void *retain_object(CFAllocatorRef allocator, const void *value)
{
    (void)allocator;
    return CFRetain(value);
}

static void release_object(CFAllocatorRef allocator, const void *value)
{
    (void)allocator;
    CFRelease(value);
}

const CFArrayCallBacks kCFTypeArrayCallBacks = {0, retain_object, release_object, CFCopyDescription,
                                                CFEqual};
const CFDictionaryKeyCallBacks kCFTypeDictionaryKeyCallBacks = {
    0, retain_object, release_object, CFCopyDescription, CFEqual, CFHash};
const CFDictionaryValueCallBacks kCFTypeDictionaryValueCallBacks = {
    0, retain_object, release_object, CFCopyDescription, CFEqual};

typedef const void *(*retain_function)(CFAllocatorRef, const void *);
typedef void (*release_function)(CFAllocatorRef, const void *);
typedef Boolean (*equal_function)(const void *, const void *);

static const void *retained(retain_function retain, const void *value)
{
    return retain != NULL ? retain(kCFAllocatorSystemDefault, value) : value;
}

static void released(release_function release, const void *value)
{
    if (release != NULL)
        release(kCFAllocatorSystemDefault, value);
}

static bool same(equal_function equal, const void *a, const void *b)
{
    return a == b || (equal != NULL && equal(a, b));
}

static void check_version(CFIndex version, const char *function)
{
    if (version != 0)
        standin_die("%s: callbacks of version %ld", function, (long)version);
}

static void check_count(CFIndex count, const char *function)
{
    if (count < 0)
        standin_die("%s: a count or capacity of %ld", function, (long)count);
}

// Arrays

struct __CFArray {
    CFRuntimeBase base;
    const void **values;
    CFIndex count;
    CFIndex capacity;
    bool is_mutable;
    CFArrayCallBacks callbacks;
};

static void array_finalize(CFTypeRef cf)
{
    CFArrayRef array = cf;

    for (CFIndex i = 0; i < array->count; i++)
        released(array->callbacks.release, array->values[i]);
    free(array->values);
}

static Boolean array_equal(CFTypeRef cf1, CFTypeRef cf2)
{
    CFArrayRef a = cf1, b = cf2;

    if (a->count != b->count || a->callbacks.equal != b->callbacks.equal)
        return false;
    for (CFIndex i = 0; i < a->count; i++) {
        if (!same(a->callbacks.equal, a->values[i], b->values[i]))
            return false;
    }
    return true;
}

static CFHashCode array_hash(CFTypeRef cf)
{
    return (CFHashCode)((CFArrayRef)cf)->count;
}

const CFRuntimeClass array_class = {
    .className = "CFArray", .finalize = array_finalize, .equal = array_equal, .hash = array_hash};

CFTypeID CFArrayGetTypeID(void)
{
    return TYPE_ARRAY;
}

static void array_insert(struct __CFArray *array, CFIndex idx, const void *value)
{
    if (array->count == array->capacity) {
        array->capacity = standin_grow(array->capacity, array->count + 1);
        array->values =
            standin_realloc(array->values, (size_t)array->capacity * sizeof *array->values);
    }
    memmove(array->values + idx + 1, array->values + idx,
            (size_t)(array->count - idx) * sizeof *array->values);
    array->values[idx] = retained(array->callbacks.retain, value);
    array->count++;
}

static struct __CFArray *array_create(CFAllocatorRef allocator, const void **values, CFIndex count,
                                      const CFArrayCallBacks *callbacks, bool is_mutable)
{
    struct __CFArray *array = (struct __CFArray *)(uintptr_t)_CFRuntimeCreateInstance(
        allocator, TYPE_ARRAY, sizeof *array - sizeof(CFRuntimeBase), NULL);

    if (array == NULL)
        return NULL;
    array->is_mutable = is_mutable;
    if (callbacks != NULL)
        array->callbacks = *callbacks;
    check_version(array->callbacks.version, __func__);
    for (CFIndex i = 0; i < count; i++)
        array_insert(array, i, values[i]);
    return array;
}

CFArrayRef CFArrayCreate(CFAllocatorRef allocator, const void **values, CFIndex numValues,
                         const CFArrayCallBacks *callBacks)
{
    check_count(numValues, __func__);
    return array_create(allocator, values, numValues, callBacks, false);
}

CFArrayRef CFArrayCreateCopy(CFAllocatorRef allocator, CFArrayRef theArray)
{
    standin_check(theArray, TYPE_ARRAY, __func__);
    return array_create(allocator, theArray->values, theArray->count, &theArray->callbacks, false);
}

CFMutableArrayRef CFArrayCreateMutable(CFAllocatorRef allocator, CFIndex capacity,
                                       const CFArrayCallBacks *callBacks)
{
    check_count(capacity, __func__);
    return array_create(allocator, NULL, 0, callBacks, true);
}

CFMutableArrayRef CFArrayCreateMutableCopy(CFAllocatorRef allocator, CFIndex capacity,
                                           CFArrayRef theArray)
{
    check_count(capacity, __func__);
    standin_check(theArray, TYPE_ARRAY, __func__);
    return array_create(allocator, theArray->values, theArray->count, &theArray->callbacks, true);
}

CFIndex CFArrayGetCount(CFArrayRef theArray)
{
    standin_check(theArray, TYPE_ARRAY, __func__);
    return theArray->count;
}

// Aborts unless idx is in 0..limit-1.
static void check_index(CFArrayRef array, CFIndex idx, CFIndex limit, const char *function)
{
    if (idx < 0 || idx >= limit)
        standin_die("%s: index %ld in an array of %ld", function, (long)idx, (long)array->count);
}

static void check_array_range(CFArrayRef array, CFRange range, const char *function)
{
    standin_check(array, TYPE_ARRAY, function);
    if (!standin_range_ok(range, array->count))
        standin_die("%s: range {%ld, %ld} in an array of %ld", function, (long)range.location,
                    (long)range.length, (long)array->count);
}

static void check_mutable_array(CFArrayRef array, const char *function)
{
    standin_check(array, TYPE_ARRAY, function);
    if (!array->is_mutable)
        standin_die("%s: array %p is immutable", function, (const void *)array);
}

const void *CFArrayGetValueAtIndex(CFArrayRef theArray, CFIndex idx)
{
    standin_check(theArray, TYPE_ARRAY, __func__);
    check_index(theArray, idx, theArray->count, __func__);
    return theArray->values[idx];
}

void CFArrayGetValues(CFArrayRef theArray, CFRange range, const void **values)
{
    check_array_range(theArray, range, __func__);
    if (range.length > 0)
        memcpy(values, theArray->values + range.location, (size_t)range.length * sizeof *values);
}

CFIndex CFArrayGetFirstIndexOfValue(CFArrayRef theArray, CFRange range, const void *value)
{
    check_array_range(theArray, range, __func__);
    for (CFIndex i = range.location; i < range.location + range.length; i++) {
        if (same(theArray->callbacks.equal, theArray->values[i], value))
            return i;
    }
    return kCFNotFound;
}

Boolean CFArrayContainsValue(CFArrayRef theArray, CFRange range, const void *value)
{
    return CFArrayGetFirstIndexOfValue(theArray, range, value) != kCFNotFound;
}

void CFArrayApplyFunction(CFArrayRef theArray, CFRange range, CFArrayApplierFunction applier,
                          void *context)
{
    check_array_range(theArray, range, __func__);
    for (CFIndex i = range.location; i < range.location + range.length; i++)
        applier(CFArrayGetValueAtIndex(theArray, i), context);
}

void CFArrayInsertValueAtIndex(CFMutableArrayRef theArray, CFIndex idx, const void *value)
{
    check_mutable_array(theArray, __func__);
    check_index(theArray, idx, theArray->count + 1, __func__);
    array_insert(theArray, idx, value);
}

void CFArrayAppendValue(CFMutableArrayRef theArray, const void *value)
{
    check_mutable_array(theArray, __func__);
    array_insert(theArray, theArray->count, value);
}

void CFArrayAppendArray(CFMutableArrayRef theArray, CFArrayRef otherArray, CFRange otherRange)
{
    check_mutable_array(theArray, __func__);
    check_array_range(otherArray, otherRange, __func__);
    for (CFIndex i = 0; i < otherRange.length; i++)
        array_insert(theArray, theArray->count, otherArray->values[otherRange.location + i]);
}

void CFArraySetValueAtIndex(CFMutableArrayRef theArray, CFIndex idx, const void *value)
{
    check_mutable_array(theArray, __func__);
    check_index(theArray, idx, theArray->count + 1, __func__);
    if (idx == theArray->count) {
        array_insert(theArray, idx, value);
        return;
    }

    // Retain first: the new value may be the old one.
    const void *old = theArray->values[idx];

    theArray->values[idx] = retained(theArray->callbacks.retain, value);
    released(theArray->callbacks.release, old);
}

void CFArrayRemoveValueAtIndex(CFMutableArrayRef theArray, CFIndex idx)
{
    check_mutable_array(theArray, __func__);
    check_index(theArray, idx, theArray->count, __func__);

    const void *old = theArray->values[idx];

    theArray->count--;
    memmove(theArray->values + idx, theArray->values + idx + 1,
            (size_t)(theArray->count - idx) * sizeof *theArray->values);
    released(theArray->callbacks.release, old);
}

void CFArrayRemoveAllValues(CFMutableArrayRef theArray)
{
    check_mutable_array(theArray, __func__);
    while (theArray->count > 0)
        released(theArray->callbacks.release, theArray->values[--theArray->count]);
}

// Dictionaries

struct entry {
    const void *key, *value;
    CFHashCode hash;
};

struct __CFDictionary {
    CFRuntimeBase base;
    struct entry *entries;
    CFIndex count;
    CFIndex capacity;
    bool is_mutable;
    CFDictionaryKeyCallBacks keys;
    CFDictionaryValueCallBacks values;
};

static void dictionary_finalize(CFTypeRef cf)
{
    CFDictionaryRef dictionary = cf;

    for (CFIndex i = 0; i < dictionary->count; i++) {
        released(dictionary->keys.release, dictionary->entries[i].key);
        released(dictionary->values.release, dictionary->entries[i].value);
    }
    free(dictionary->entries);
}

static CFHashCode hash_key(CFDictionaryRef dictionary, const void *key)
{
    return dictionary->keys.hash != NULL ? dictionary->keys.hash(key) : (CFHashCode)(uintptr_t)key;
}

static struct entry *find(CFDictionaryRef dictionary, const void *key, const char *function)
{
    standin_check(dictionary, TYPE_DICTIONARY, function);

    CFHashCode hash = hash_key(dictionary, key);

    for (CFIndex i = 0; i < dictionary->count; i++) {
        struct entry *entry = &dictionary->entries[i];

        if (entry->hash == hash && same(dictionary->keys.equal, entry->key, key))
            return entry;
    }
    return NULL;
}

static Boolean dictionary_equal(CFTypeRef cf1, CFTypeRef cf2)
{
    CFDictionaryRef a = cf1, b = cf2;

    if (a->count != b->count || a->keys.equal != b->keys.equal || a->keys.hash != b->keys.hash ||
        a->values.equal != b->values.equal)
        return false;
    for (CFIndex i = 0; i < a->count; i++) {
        const struct entry *other = find(b, a->entries[i].key, __func__);

        if (other == NULL || !same(a->values.equal, a->entries[i].value, other->value))
            return false;
    }
    return true;
}

static CFHashCode dictionary_hash(CFTypeRef cf)
{
    return (CFHashCode)((CFDictionaryRef)cf)->count;
}

const CFRuntimeClass dictionary_class = {.className = "CFDictionary",
                                         .finalize = dictionary_finalize,
                                         .equal = dictionary_equal,
                                         .hash = dictionary_hash};

CFTypeID CFDictionaryGetTypeID(void)
{
    return TYPE_DICTIONARY;
}

static struct __CFDictionary *dictionary_create(CFAllocatorRef allocator,
                                                const CFDictionaryKeyCallBacks *keys,
                                                const CFDictionaryValueCallBacks *values,
                                                bool is_mutable)
{
    struct __CFDictionary *dictionary =
        (struct __CFDictionary *)(uintptr_t)_CFRuntimeCreateInstance(
            allocator, TYPE_DICTIONARY, sizeof *dictionary - sizeof(CFRuntimeBase), NULL);

    if (dictionary == NULL)
        return NULL;
    dictionary->is_mutable = is_mutable;
    if (keys != NULL)
        dictionary->keys = *keys;
    if (values != NULL)
        dictionary->values = *values;
    check_version(dictionary->keys.version, __func__);
    check_version(dictionary->values.version, __func__);
    return dictionary;
}

// The key must not be there yet.
static void dictionary_append(struct __CFDictionary *dictionary, const void *key, const void *value)
{
    if (dictionary->count == dictionary->capacity) {
        dictionary->capacity = standin_grow(dictionary->capacity, dictionary->count + 1);
        dictionary->entries = standin_realloc(dictionary->entries, (size_t)dictionary->capacity *
                                                                       sizeof *dictionary->entries);
    }

    struct entry *entry = &dictionary->entries[dictionary->count];

    entry->hash = hash_key(dictionary, key);
    entry->key = retained(dictionary->keys.retain, key);
    entry->value = retained(dictionary->values.retain, value);
    dictionary->count++;
}

CFDictionaryRef CFDictionaryCreate(CFAllocatorRef allocator, const void **keys, const void **values,
                                   CFIndex numValues, const CFDictionaryKeyCallBacks *keyCallBacks,
                                   const CFDictionaryValueCallBacks *valueCallBacks)
{
    check_count(numValues, __func__);

    struct __CFDictionary *dictionary =
        dictionary_create(allocator, keyCallBacks, valueCallBacks, false);

    // Of two equal keys the first one stays, as when they are added one by one.
    for (CFIndex i = 0; dictionary != NULL && i < numValues; i++) {
        if (find(dictionary, keys[i], __func__) == NULL)
            dictionary_append(dictionary, keys[i], values[i]);
    }
    return dictionary;
}

static struct __CFDictionary *dictionary_copy(CFAllocatorRef allocator, CFDictionaryRef source,
                                              bool is_mutable, const char *function)
{
    standin_check(source, TYPE_DICTIONARY, function);

    struct __CFDictionary *dictionary =
        dictionary_create(allocator, &source->keys, &source->values, is_mutable);

    for (CFIndex i = 0; dictionary != NULL && i < source->count; i++)
        dictionary_append(dictionary, source->entries[i].key, source->entries[i].value);
    return dictionary;
}

CFDictionaryRef CFDictionaryCreateCopy(CFAllocatorRef allocator, CFDictionaryRef theDict)
{
    return dictionary_copy(allocator, theDict, false, __func__);
}

CFMutableDictionaryRef CFDictionaryCreateMutable(CFAllocatorRef allocator, CFIndex capacity,
                                                 const CFDictionaryKeyCallBacks *keyCallBacks,
                                                 const CFDictionaryValueCallBacks *valueCallBacks)
{
    check_count(capacity, __func__);
    return dictionary_create(allocator, keyCallBacks, valueCallBacks, true);
}

CFMutableDictionaryRef CFDictionaryCreateMutableCopy(CFAllocatorRef allocator, CFIndex capacity,
                                                     CFDictionaryRef theDict)
{
    check_count(capacity, __func__);
    return dictionary_copy(allocator, theDict, true, __func__);
}

CFIndex CFDictionaryGetCount(CFDictionaryRef theDict)
{
    standin_check(theDict, TYPE_DICTIONARY, __func__);
    return theDict->count;
}

Boolean CFDictionaryContainsKey(CFDictionaryRef theDict, const void *key)
{
    return find(theDict, key, __func__) != NULL;
}

Boolean CFDictionaryContainsValue(CFDictionaryRef theDict, const void *value)
{
    standin_check(theDict, TYPE_DICTIONARY, __func__);
    for (CFIndex i = 0; i < theDict->count; i++) {
        if (same(theDict->values.equal, theDict->entries[i].value, value))
            return true;
    }
    return false;
}

const void *CFDictionaryGetValue(CFDictionaryRef theDict, const void *key)
{
    const struct entry *entry = find(theDict, key, __func__);

    return entry != NULL ? entry->value : NULL;
}

Boolean CFDictionaryGetValueIfPresent(CFDictionaryRef theDict, const void *key, const void **value)
{
    const struct entry *entry = find(theDict, key, __func__);

    if (entry != NULL && value != NULL)
        *value = entry->value;
    return entry != NULL;
}

void CFDictionaryGetKeysAndValues(CFDictionaryRef theDict, const void **keys, const void **values)
{
    standin_check(theDict, TYPE_DICTIONARY, __func__);
    for (CFIndex i = 0; i < theDict->count; i++) {
        if (keys != NULL)
            keys[i] = theDict->entries[i].key;
        if (values != NULL)
            values[i] = theDict->entries[i].value;
    }
}

void CFDictionaryApplyFunction(CFDictionaryRef theDict, CFDictionaryApplierFunction applier,
                               void *context)
{
    standin_check(theDict, TYPE_DICTIONARY, __func__);
    for (CFIndex i = 0; i < theDict->count; i++)
        applier(theDict->entries[i].key, theDict->entries[i].value, context);
}

static struct entry *find_to_change(CFDictionaryRef dictionary, const void *key,
                                    const char *function)
{
    struct entry *entry = find(dictionary, key, function);

    if (!dictionary->is_mutable)
        standin_die("%s: dictionary %p is immutable", function, (const void *)dictionary);
    return entry;
}

static void replace(CFDictionaryRef dictionary, struct entry *entry, const void *value)
{
    const void *old = entry->value;

    entry->value = retained(dictionary->values.retain, value);
    released(dictionary->values.release, old);
}

void CFDictionaryAddValue(CFMutableDictionaryRef theDict, const void *key, const void *value)
{
    if (find_to_change(theDict, key, __func__) == NULL)
        dictionary_append(theDict, key, value);
}

void CFDictionarySetValue(CFMutableDictionaryRef theDict, const void *key, const void *value)
{
    struct entry *entry = find_to_change(theDict, key, __func__);

    if (entry != NULL)
        replace(theDict, entry, value);
    else
        dictionary_append(theDict, key, value);
}

void CFDictionaryReplaceValue(CFMutableDictionaryRef theDict, const void *key, const void *value)
{
    struct entry *entry = find_to_change(theDict, key, __func__);

    if (entry != NULL)
        replace(theDict, entry, value);
}

void CFDictionaryRemoveValue(CFMutableDictionaryRef theDict, const void *key)
{
    struct entry *entry = find_to_change(theDict, key, __func__);

    if (entry == NULL)
        return;

    struct entry old = *entry;

    theDict->count--;
    memmove(entry, entry + 1, (size_t)(theDict->entries + theDict->count - entry) * sizeof *entry);
    released(theDict->keys.release, old.key);
    released(theDict->values.release, old.value);
}

void CFDictionaryRemoveAllValues(CFMutableDictionaryRef theDict)
{
    standin_check(theDict, TYPE_DICTIONARY, __func__);
    if (!theDict->is_mutable)
        standin_die("%s: dictionary %p is immutable", __func__, (void *)theDict);
    while (theDict->count > 0) {
        struct entry old = theDict->entries[--theDict->count];

        released(theDict->keys.release, old.key);
        released(theDict->values.release, old.value);
    }
}
