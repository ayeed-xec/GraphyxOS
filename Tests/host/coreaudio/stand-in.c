// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <Block.h>
#include <CoreFoundation/CFRunLoop.h>
#include <CoreFoundation/CFString.h>
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

// ---- blocks

struct descriptor {
    unsigned long reserved, size;
    void (*copy)(void *to, const void *from);
    void (*dispose)(const void *block);
};
struct block {
    void *class;
    _Atomic int flags; // the low 16 bits count, in steps of 2
    int reserved;
    void (*invoke)(void *);
    struct descriptor *descriptor;
};
enum { ON_HEAP = 1 << 24, HAS_HELPERS = 1 << 25, IS_GLOBAL = 1 << 28 };

void *_NSConcreteStackBlock[32];
void *_NSConcreteGlobalBlock[32];
void _Block_object_assign(void *to, const void *object, int flags);
void _Block_object_dispose(const void *object, int flags);

void *_Block_copy(const void *from)
{
    struct block *block = (struct block *)(uintptr_t)from;
    const int flags = atomic_load(&block->flags);
    if (flags & IS_GLOBAL) {
        return block;
    }
    if (flags & ON_HEAP) {
        atomic_fetch_add(&block->flags, 2);
        return block;
    }
    struct block *copy = malloc(block->descriptor->size);
    memcpy(copy, block, block->descriptor->size);
    atomic_store(&copy->flags, (flags & ~0xffff) | ON_HEAP | 2);
    if (flags & HAS_HELPERS) {
        block->descriptor->copy(copy, block);
    }
    return copy;
}

void _Block_release(const void *from)
{
    struct block *block = (struct block *)(uintptr_t)from;
    const int flags = atomic_load(&block->flags);
    if ((flags & IS_GLOBAL) || !(flags & ON_HEAP) ||
        (atomic_fetch_sub(&block->flags, 2) & 0xffff) != 2) {
        return;
    }
    if (flags & HAS_HELPERS) {
        block->descriptor->dispose(block);
    }
    free(block);
}

// Blocks keep other blocks; the tests use no variables with __block.
void _Block_object_assign(void *to, const void *object, int flags)
{
    (void)flags;
    const void *copy = _Block_copy(object);
    memcpy(to, &copy, sizeof copy);
}

void _Block_object_dispose(const void *object, int flags)
{
    (void)flags;
    _Block_release(object);
}

// ---- lists of blocks

struct item {
    struct item *next;
    dispatch_block_t block;
};
struct list {
    pthread_mutex_t lock;
    struct item *first;
};

static void append(struct list *list, dispatch_block_t block)
{
    struct item *new = malloc(sizeof *new);
    *new = (struct item){NULL, Block_copy(block)};
    pthread_mutex_lock(&list->lock);
    struct item **end = &list->first;
    while (*end != NULL) {
        end = &(*end)->next;
    }
    *end = new;
    pthread_mutex_unlock(&list->lock);
}

static unsigned run(struct list *list)
{
    for (unsigned count = 0;; count++) {
        pthread_mutex_lock(&list->lock);
        struct item *one = list->first;
        if (one != NULL) {
            list->first = one->next;
        }
        pthread_mutex_unlock(&list->lock);
        if (one == NULL) {
            return count;
        }
        one->block();
        Block_release(one->block);
        free(one);
    }
}

// ---- objects

struct object {
    _Atomic int count;
    CFTypeID type;
};
struct dispatch_queue_s {
    struct object object;
    struct list list;
};
struct stand_in_loop {
    struct object object;
    struct list list;
};
struct stand_in_string {
    struct object object;
    size_t length;
    char bytes[];
};
enum { STRING = 7, LOOP, QUEUE };

const CFStringRef kCFRunLoopCommonModes;

CFTypeRef CFRetain(CFTypeRef object)
{
    atomic_fetch_add(&((struct object *)(uintptr_t)object)->count, 1);
    return object;
}

void CFRelease(CFTypeRef object)
{
    if (atomic_fetch_sub(&((struct object *)(uintptr_t)object)->count, 1) == 1) {
        free((void *)(uintptr_t)object);
    }
}

CFTypeID CFGetTypeID(CFTypeRef object)
{
    return ((const struct object *)object)->type;
}

CFTypeID CFStringGetTypeID(void)
{
    return STRING;
}

CFStringRef CFStringCreateWithBytes(CFAllocatorRef allocator, const UInt8 *bytes, CFIndex length,
                                    CFStringEncoding encoding, Boolean external)
{
    (void)allocator;
    (void)encoding;
    (void)external;
    struct stand_in_string *new = malloc(sizeof *new + (size_t)length);
    atomic_init(&new->object.count, 1);
    new->object.type = STRING;
    new->length = (size_t)length;
    memcpy(new->bytes, bytes, (size_t)length);
    return new;
}

Boolean CFStringGetCString(CFStringRef string, char *bytes, CFIndex size, CFStringEncoding encoding)
{
    (void)encoding;
    if (string->length >= (size_t)size) {
        return 0;
    }
    memcpy(bytes, string->bytes, string->length);
    bytes[string->length] = 0;
    return 1;
}

CFRunLoopRef stand_in_loop(void)
{
    struct stand_in_loop *new = calloc(1, sizeof *new);
    new->object.type = LOOP;
    atomic_init(&new->object.count, 1);
    pthread_mutex_init(&new->list.lock, NULL);
    return new;
}

void CFRunLoopPerformBlock(CFRunLoopRef loop, CFTypeRef mode, void (^block)(void))
{
    (void)mode;
    append(&loop->list, block);
}

void CFRunLoopWakeUp(CFRunLoopRef loop)
{
    (void)loop;
}

unsigned stand_in_loop_run(CFRunLoopRef loop)
{
    return run(&loop->list);
}

dispatch_queue_t stand_in_queue(void)
{
    struct dispatch_queue_s *new = calloc(1, sizeof *new);
    new->object.type = QUEUE;
    atomic_init(&new->object.count, 1);
    pthread_mutex_init(&new->list.lock, NULL);
    return new;
}

void dispatch_async(dispatch_queue_t queue, dispatch_block_t block)
{
    append(&queue->list, block);
}

void dispatch_sync(dispatch_queue_t queue, dispatch_block_t block)
{
    (void)queue;
    block();
}

void dispatch_retain(dispatch_queue_t queue)
{
    CFRetain(queue);
}

void dispatch_release(dispatch_queue_t queue)
{
    CFRelease(queue);
}

unsigned stand_in_queue_run(dispatch_queue_t queue)
{
    return run(&queue->list);
}
