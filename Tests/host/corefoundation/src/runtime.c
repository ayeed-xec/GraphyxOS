// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The object runtime: classes, instances, retain counts, allocators, CFNull.
//
// What differs from the real runtime:
// - An object is one malloc block of exactly the size asked for, so the address sanitizer sees an
//   overflow and a use after free. Without the sanitizer, a freed object is still recognised until
//   malloc reuses its memory.
// - Wrong use aborts with a message: NULL, a pointer that is not an object, a freed object, one
//   release too many, and a retain of an object while its finalize runs, which the real runtime
//   allows.
// - kCFAllocatorDefault, SystemDefault and Malloc are malloc; kCFAllocatorNull gives nothing, so
//   creating an object with it returns NULL. An allocator made by CFAllocatorCreate can only give
//   memory back, as the deallocator of bytes that were not copied; anything else with it aborts.
// - A class with a custom reference count, a reclaim function or an alignment is refused.
// - There is no Objective-C bridge and no autorelease.
#include "cf_standin.h"
#include "standin.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CLASS_TABLE_SIZE = INFO_TYPE_MASK + 1 };

// In front of each created object. malloc writes here when it takes the block back, not into the
// object's header, so the mark of a freed object stays readable.
struct prefix {
    _Alignas(16) CFAllocatorRef allocator;
};

_Noreturn void standin_die(const char *format, ...)
{
    va_list arguments;

    fputs("corefoundation stand-in: ", stderr);
    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);
    fputc('\n', stderr);
    fflush(stderr);
    abort();
}

void *standin_alloc(size_t size)
{
    return standin_realloc(NULL, size);
}

void *standin_realloc(void *old, size_t size)
{
    void *memory = realloc(old, size > 0 ? size : 1);

    if (memory == NULL)
        standin_die("out of memory for %zu bytes", size);
    return memory;
}

CFIndex standin_grow(CFIndex capacity, CFIndex needed)
{
    CFIndex grown = capacity < 16 ? 16 : capacity;

    while (grown < needed)
        grown = grown > LONG_MAX / 2 ? needed : grown * 2;
    return grown;
}

bool standin_range_ok(CFRange range, CFIndex count)
{
    return range.location >= 0 && range.length >= 0 && range.location <= count &&
           range.length <= count - range.location;
}

// Allocators

struct __CFAllocator {
    CFRuntimeBase base;
    bool gives_memory;
    bool is_custom;
    CFAllocatorContext context; // of a custom one
};

static const struct __CFAllocator system_allocator = {.base = STATIC_BASE(TYPE_ALLOCATOR),
                                                      .gives_memory = true};
static const struct __CFAllocator malloc_allocator = {.base = STATIC_BASE(TYPE_ALLOCATOR),
                                                      .gives_memory = true};
static const struct __CFAllocator null_allocator = {.base = STATIC_BASE(TYPE_ALLOCATOR)};

static void allocator_finalize(CFTypeRef cf)
{
    CFAllocatorRef allocator = cf;

    if (allocator->context.release != NULL)
        allocator->context.release(allocator->context.info);
}

static const CFRuntimeClass allocator_class = {.className = "CFAllocator",
                                               .finalize = allocator_finalize};

const CFAllocatorRef kCFAllocatorDefault = NULL;
const CFAllocatorRef kCFAllocatorSystemDefault = &system_allocator;
const CFAllocatorRef kCFAllocatorMalloc = &malloc_allocator;
const CFAllocatorRef kCFAllocatorNull = &null_allocator;

CFTypeID CFAllocatorGetTypeID(void)
{
    return TYPE_ALLOCATOR;
}

CFAllocatorRef CFAllocatorGetDefault(void)
{
    return kCFAllocatorSystemDefault;
}

static bool gives_memory(CFAllocatorRef allocator, const char *function)
{
    if (allocator == NULL)
        return true;
    standin_check(allocator, TYPE_ALLOCATOR, function);
    if (allocator->is_custom)
        standin_die("%s: a custom allocator can only deallocate", function);
    return allocator->gives_memory;
}

void *CFAllocatorAllocate(CFAllocatorRef allocator, CFIndex size, CFOptionFlags hint)
{
    (void)hint;
    if (!gives_memory(allocator, __func__) || size <= 0)
        return NULL;
    return malloc((size_t)size);
}

void CFAllocatorDeallocate(CFAllocatorRef allocator, void *ptr)
{
    if (allocator != NULL) {
        standin_check(allocator, TYPE_ALLOCATOR, __func__);
        if (allocator->is_custom) {
            if (ptr != NULL && allocator->context.deallocate != NULL)
                allocator->context.deallocate(ptr, allocator->context.info);
            return;
        }
    }
    if (gives_memory(allocator, __func__))
        free(ptr);
}

CFAllocatorRef CFAllocatorCreate(CFAllocatorRef allocator, CFAllocatorContext *context)
{
    struct __CFAllocator *made;

    if (context == NULL || context->version != 0)
        standin_die("%s: no context, or a version other than 0", __func__);
    made = (struct __CFAllocator *)(uintptr_t)_CFRuntimeCreateInstance(
        allocator, TYPE_ALLOCATOR, sizeof(*made) - sizeof(CFRuntimeBase), NULL);
    if (made == NULL)
        return NULL;
    made->is_custom = true;
    made->context = *context;
    if (context->retain != NULL)
        made->context.info = (void *)(uintptr_t)context->retain(context->info);
    return made;
}

// CFNull

struct __CFNull {
    CFRuntimeBase base;
};

static CFStringRef null_format(CFTypeRef cf, CFDictionaryRef options)
{
    (void)cf;
    (void)options;
    return CFSTR("null");
}

static const struct __CFNull null_object = {STATIC_BASE(TYPE_NULL)};
static const CFRuntimeClass null_class = {.className = "CFNull", .copyFormattingDesc = null_format};

const CFNullRef kCFNull = &null_object;

CFTypeID CFNullGetTypeID(void)
{
    return TYPE_NULL;
}

// Classes

static _Atomic(const CFRuntimeClass *) classes[CLASS_TABLE_SIZE] = {
    [TYPE_ALLOCATOR] = &allocator_class,   [TYPE_STRING] = &string_class, [TYPE_NULL] = &null_class,
    [TYPE_DICTIONARY] = &dictionary_class, [TYPE_ARRAY] = &array_class,   [TYPE_DATA] = &data_class,
    [TYPE_BOOLEAN] = &boolean_class,       [TYPE_NUMBER] = &number_class, [TYPE_URL] = &url_class,
};
static atomic_ulong next_type = TYPE_FIRST_REGISTERED;
static atomic_long live_objects[CLASS_TABLE_SIZE];

CFTypeID _CFRuntimeRegisterClass(const CFRuntimeClass *const cls)
{
    if (cls == NULL || cls->className == NULL)
        standin_die("%s: no class or no class name", __func__);
    // Bit 0 once meant garbage-collected memory and does nothing now.
    if ((cls->version & ~(CFIndex)_kCFRuntimeScannedObject) != 0)
        standin_die("%s: class %s has version 0x%lx; only 0 is supported", __func__, cls->className,
                    (unsigned long)cls->version);
    for (const char *c = cls->className; *c != '\0'; c++) {
        if ((unsigned char)*c > 0x7f)
            standin_die("%s: a class name is not ASCII", __func__);
    }

    unsigned long type = atomic_fetch_add(&next_type, 1);

    if (type >= CLASS_TABLE_SIZE)
        return _kCFRuntimeNotATypeID;
    atomic_store(&classes[type], cls);
    return type;
}

const CFRuntimeClass *_CFRuntimeGetClassWithTypeID(CFTypeID typeID)
{
    return typeID < CLASS_TABLE_SIZE ? atomic_load(&classes[typeID]) : NULL;
}

// Instances

static uint64_t info_of(const CFRuntimeBase *base)
{
    return atomic_load_explicit(&((CFRuntimeBase *)(uintptr_t)base)->_cfinfoa,
                                memory_order_relaxed);
}

static CFTypeID type_of(const CFRuntimeBase *base)
{
    return (info_of(base) >> INFO_TYPE_SHIFT) & INFO_TYPE_MASK;
}

static struct prefix *prefix_of(const CFRuntimeBase *base)
{
    return (struct prefix *)(uintptr_t)base - 1;
}

// The header of a live object, or an abort that names the function.
static const CFRuntimeBase *object(CFTypeRef cf, const char *function)
{
    const CFRuntimeBase *base = cf;

    if (cf == NULL)
        standin_die("%s: called with NULL", function);
    if ((uintptr_t)cf % _Alignof(CFRuntimeBase) != 0)
        standin_die("%s: %p is not an object", function, cf);
    if (base->_cfisa == MARK_FREED)
        standin_die("%s: object %p was already freed", function, cf);
    if (base->_cfisa != MARK_LIVE && base->_cfisa != MARK_STATIC &&
        !string_is_compiler_constant(base))
        standin_die("%s: %p is not an object, or was freed", function, cf);
    return base;
}

void standin_check(CFTypeRef cf, CFTypeID type, const char *function)
{
    CFTypeID found = type_of(object(cf, function));

    if (found != type)
        standin_die("%s: object %p is a %s, not a %s", function, cf,
                    _CFRuntimeGetClassWithTypeID(found)->className,
                    _CFRuntimeGetClassWithTypeID(type)->className);
}

CFTypeRef _CFRuntimeCreateInstance(CFAllocatorRef allocator, CFTypeID typeID, CFIndex extraBytes,
                                   unsigned char *category)
{
    const CFRuntimeClass *cls = _CFRuntimeGetClassWithTypeID(typeID);

    (void)category;
    if (extraBytes < 0)
        standin_die("%s: %ld extra bytes", __func__, (long)extraBytes);
    if (cls == NULL || !gives_memory(allocator, __func__))
        return NULL;

    // extraBytes is at most half of SIZE_MAX, so the sum does not wrap.
    size_t size = sizeof(struct prefix) + sizeof(CFRuntimeBase) + (size_t)extraBytes;
    struct prefix *block = calloc(1, size);

    if (block == NULL)
        return NULL;
    block->allocator = allocator != NULL ? allocator : kCFAllocatorSystemDefault;

    CFRuntimeBase *base = (CFRuntimeBase *)(block + 1);

    base->_cfisa = MARK_LIVE;
    atomic_init(&base->_cfinfoa,
                ((uint64_t)1 << INFO_COUNT_SHIFT) | ((uint64_t)typeID << INFO_TYPE_SHIFT));
    atomic_fetch_add_explicit(&live_objects[typeID], 1, memory_order_relaxed);
    if (cls->init != NULL)
        cls->init(base);
    return base;
}

void _CFRuntimeInitStaticInstance(void *memory, CFTypeID typeID)
{
    const CFRuntimeClass *cls = _CFRuntimeGetClassWithTypeID(typeID);
    CFRuntimeBase *base = memory;

    if (memory == NULL)
        standin_die("%s: called with NULL", __func__);
    if (cls == NULL)
        return;
    base->_cfisa = MARK_STATIC;
    atomic_init(&base->_cfinfoa, ((uint64_t)typeID << INFO_TYPE_SHIFT) | INFO_STATIC);
    if (cls->init != NULL)
        cls->init(base);
}

static bool is_static(const CFRuntimeBase *base)
{
    return (info_of(base) & INFO_STATIC) != 0;
}

CFTypeRef CFRetain(CFTypeRef cf)
{
    const CFRuntimeBase *base = object(cf, __func__);

    if (is_static(base))
        return cf;

    uint64_t old = atomic_fetch_add_explicit(&((CFRuntimeBase *)(uintptr_t)base)->_cfinfoa,
                                             (uint64_t)1 << INFO_COUNT_SHIFT, memory_order_relaxed);

    if (old >> INFO_COUNT_SHIFT == 0)
        standin_die("%s: object %p is being finalized", __func__, cf);
    if (old >> INFO_COUNT_SHIFT == UINT32_MAX)
        standin_die("%s: the retain count of %p overflowed", __func__, cf);
    return cf;
}

void CFRelease(CFTypeRef cf)
{
    const CFRuntimeBase *checked = object(cf, __func__);

    if (is_static(checked))
        return;

    CFRuntimeBase *base = (CFRuntimeBase *)(uintptr_t)checked;
    // Release, so that what this thread did to the object is seen by the one that frees it;
    // acquire, for when this thread is that one.
    uint64_t old = atomic_fetch_sub_explicit(&base->_cfinfoa, (uint64_t)1 << INFO_COUNT_SHIFT,
                                             memory_order_acq_rel);

    if (old >> INFO_COUNT_SHIFT == 0)
        standin_die("%s: object %p was released too often", __func__, cf);
    if (old >> INFO_COUNT_SHIFT > 1)
        return;

    CFTypeID type = type_of(base);
    const CFRuntimeClass *cls = _CFRuntimeGetClassWithTypeID(type);

    if (cls->finalize != NULL)
        cls->finalize(cf);
    atomic_fetch_sub_explicit(&live_objects[type], 1, memory_order_relaxed);
    // volatile: a compiler may drop a plain store to memory that is freed next.
    *(volatile uintptr_t *)&base->_cfisa = MARK_FREED;
    free(prefix_of(base));
}

CFIndex CFGetRetainCount(CFTypeRef cf)
{
    const CFRuntimeBase *base = object(cf, __func__);

    // The real runtime also answers with a huge number for an object that is never freed.
    return is_static(base) ? LONG_MAX >> 3 : (CFIndex)(info_of(base) >> INFO_COUNT_SHIFT);
}

CFTypeID CFGetTypeID(CFTypeRef cf)
{
    return type_of(object(cf, __func__));
}

CFAllocatorRef CFGetAllocator(CFTypeRef cf)
{
    const CFRuntimeBase *base = cf;

    if (cf == NULL || is_static(object(cf, __func__)))
        return kCFAllocatorSystemDefault;
    return prefix_of(base)->allocator;
}

Boolean CFEqual(CFTypeRef cf1, CFTypeRef cf2)
{
    CFTypeID type = type_of(object(cf1, __func__));

    if (cf1 == cf2)
        return true;
    if (type != type_of(object(cf2, __func__)))
        return false;

    const CFRuntimeClass *cls = _CFRuntimeGetClassWithTypeID(type);

    return cls->equal != NULL && cls->equal(cf1, cf2);
}

CFHashCode CFHash(CFTypeRef cf)
{
    const CFRuntimeClass *cls = _CFRuntimeGetClassWithTypeID(type_of(object(cf, __func__)));

    return cls->hash != NULL ? cls->hash(cf) : (CFHashCode)(uintptr_t)cf;
}

CFStringRef CFCopyTypeIDDescription(CFTypeID type_id)
{
    const CFRuntimeClass *cls = _CFRuntimeGetClassWithTypeID(type_id);

    if (cls == NULL)
        standin_die("%s: %lu is not a type ID", __func__, (unsigned long)type_id);
    return CFStringCreateWithCString(NULL, cls->className, kCFStringEncodingASCII);
}

CFStringRef CFCopyDescription(CFTypeRef cf)
{
    if (cf == NULL)
        return NULL;

    const CFRuntimeClass *cls = _CFRuntimeGetClassWithTypeID(type_of(object(cf, __func__)));
    CFStringRef description = cls->copyDebugDesc != NULL ? cls->copyDebugDesc(cf) : NULL;

    if (description != NULL)
        return description;
    return CFStringCreateWithFormat(NULL, NULL, CFSTR("<%s %p [%p]>"), cls->className, cf,
                                    (const void *)CFGetAllocator(cf));
}

// Live objects

long cf_live_objects(CFTypeID type)
{
    return type < CLASS_TABLE_SIZE ? atomic_load(&live_objects[type]) : 0;
}

long cf_live_objects_total(void)
{
    long total = 0;

    for (CFTypeID type = 0; type < CLASS_TABLE_SIZE; type++)
        total += cf_live_objects(type);
    return total;
}

void cf_print_live_objects(FILE *out)
{
    for (CFTypeID type = 0; type < CLASS_TABLE_SIZE; type++) {
        if (cf_live_objects(type) != 0)
            fprintf(out, "%s %ld\n", _CFRuntimeGetClassWithTypeID(type)->className,
                    cf_live_objects(type));
    }
}
