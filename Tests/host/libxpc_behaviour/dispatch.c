/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Serial queues, semaphores and the blocks runtime, small enough to check by
 * reading. Every queue has a thread; work runs for the task that queued it. An
 * object released too often stops the program.
 */

#include <Block.h>
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "model.h"

struct work {
    struct work *next;
    dispatch_function_t function;
    void *context;
    int task;
};

struct dispatch_object {
    int refs;
    bool is_queue;
    pthread_mutex_t lock;
    pthread_cond_t changed;
    struct work *head;
    struct work *tail;
    intptr_t value;
    /* The main queue as a target; no other target is modelled. */
    bool on_main;
};

/* Work on the main queue waits for dispatch_main() or a run loop. */
static struct dispatch_object main_queue;
static pthread_mutex_t main_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t main_changed = PTHREAD_COND_INITIALIZER;
static bool main_runs;
static _Thread_local bool in_main;

static int live_objects;
static int live_blocks;

int dispatch_live(void)
{
    return __atomic_load_n(&live_objects, __ATOMIC_ACQUIRE);
}

int blocks_live(void)
{
    return __atomic_load_n(&live_blocks, __ATOMIC_ACQUIRE);
}

static void object_free(struct dispatch_object *object)
{
    pthread_mutex_destroy(&object->lock);
    pthread_cond_destroy(&object->changed);
    free(object);
    __atomic_sub_fetch(&live_objects, 1, __ATOMIC_RELEASE);
}

static struct dispatch_object *object_create(bool is_queue)
{
    struct dispatch_object *object = calloc(1, sizeof(*object));

    object->refs = 1;
    object->is_queue = is_queue;
    pthread_mutex_init(&object->lock, NULL);
    pthread_cond_init(&object->changed, NULL);
    __atomic_add_fetch(&live_objects, 1, __ATOMIC_RELAXED);
    return object;
}

static void *queue_thread(void *argument)
{
    struct dispatch_object *queue = argument;

    for (;;) {
        struct work *work;

        pthread_mutex_lock(&queue->lock);
        while (queue->head == NULL && queue->refs != 0) {
            pthread_cond_wait(&queue->changed, &queue->lock);
        }
        work = queue->head;
        if (work == NULL) {
            pthread_mutex_unlock(&queue->lock);
            object_free(queue);
            return NULL;
        }
        queue->head = work->next;
        if (queue->head == NULL) {
            queue->tail = NULL;
        }
        pthread_mutex_unlock(&queue->lock);
        task_enter(work->task);
        if (__atomic_load_n(&queue->on_main, __ATOMIC_ACQUIRE)) {
            pthread_mutex_lock(&main_lock);
            while (!main_runs) {
                pthread_cond_wait(&main_changed, &main_lock);
            }
            in_main = true;
            work->function(work->context);
            in_main = false;
            pthread_mutex_unlock(&main_lock);
        }
        else {
            work->function(work->context);
        }
        free(work);
    }
}

dispatch_queue_t dispatch_queue_create(const char *label, void *attributes)
{
    struct dispatch_object *queue = object_create(true);
    pthread_t thread;

    (void)label;
    (void)attributes;
    if (pthread_create(&thread, NULL, queue_thread, queue) != 0) {
        abort();
    }
    pthread_detach(thread);
    return queue;
}

void dispatch_set_target_queue(dispatch_queue_t queue, dispatch_queue_t target)
{
    __atomic_store_n(&queue->on_main, target == &main_queue, __ATOMIC_RELEASE);
}

void dispatch_async_f(dispatch_queue_t queue, void *context, dispatch_function_t function)
{
    struct work *work = calloc(1, sizeof(*work));

    work->function = function;
    work->context = context;
    work->task = task_current();
    pthread_mutex_lock(&queue->lock);
    if (queue->refs <= 0) {
        fprintf(stderr, "dispatch: work on a released queue\n");
        abort();
    }
    if (queue->tail != NULL) {
        queue->tail->next = work;
    }
    else {
        queue->head = work;
    }
    queue->tail = work;
    pthread_cond_signal(&queue->changed);
    pthread_mutex_unlock(&queue->lock);
}

dispatch_semaphore_t dispatch_semaphore_create(intptr_t value)
{
    struct dispatch_object *semaphore = object_create(false);

    semaphore->value = value;
    return semaphore;
}

intptr_t dispatch_semaphore_signal(dispatch_semaphore_t semaphore)
{
    pthread_mutex_lock(&semaphore->lock);
    semaphore->value++;
    pthread_cond_signal(&semaphore->changed);
    pthread_mutex_unlock(&semaphore->lock);
    return 0;
}

intptr_t dispatch_semaphore_wait(dispatch_semaphore_t semaphore, dispatch_time_t timeout)
{
    (void)timeout;
    pthread_mutex_lock(&semaphore->lock);
    while (semaphore->value == 0) {
        pthread_cond_wait(&semaphore->changed, &semaphore->lock);
    }
    semaphore->value--;
    pthread_mutex_unlock(&semaphore->lock);
    return 0;
}

void dispatch_retain(struct dispatch_object *object)
{
    pthread_mutex_lock(&object->lock);
    if (object->refs <= 0) {
        abort();
    }
    object->refs++;
    pthread_mutex_unlock(&object->lock);
}

void dispatch_release(struct dispatch_object *object)
{
    /* Read now: a queue's thread frees it as soon as the lock is let go. */
    bool is_queue = object->is_queue;
    int refs;

    pthread_mutex_lock(&object->lock);
    refs = --object->refs;
    if (refs < 0) {
        fprintf(stderr, "dispatch: released too often\n");
        abort();
    }
    if (refs == 0 && is_queue) {
        pthread_cond_signal(&object->changed);
    }
    pthread_mutex_unlock(&object->lock);
    if (refs == 0 && !is_queue) {
        object_free(object);
    }
}

dispatch_queue_t dispatch_get_main_queue(void)
{
    return &main_queue;
}

void main_queue_run(void)
{
    pthread_mutex_lock(&main_lock);
    main_runs = true;
    pthread_cond_broadcast(&main_changed);
    pthread_mutex_unlock(&main_lock);
}

bool on_main_queue(void)
{
    return in_main;
}

void dispatch_main(void)
{
    main_queue_run();
    for (;;) {
        pause();
    }
}

/* The block layout of clang's Block-ABI-Apple document. */
struct block_descriptor {
    unsigned long reserved;
    unsigned long size;
    void (*copy)(void *to, const void *from);
    void (*dispose)(const void *block);
};

struct block {
    void *isa;
    volatile int flags;
    int reserved;
    void (*invoke)(void);
    struct block_descriptor *descriptor;
};

#define BLOCK_ONE_REF 2
#define BLOCK_REFS 0xfffe
#define BLOCK_ON_HEAP (1 << 24)
#define BLOCK_HAS_HELPERS (1 << 25)
#define BLOCK_IS_GLOBAL (1 << 28)
#define FIELD_IS_BLOCK 7

extern void *_NSConcreteStackBlock[32];
extern void *_NSConcreteGlobalBlock[32];
void *_NSConcreteStackBlock[32];
void *_NSConcreteGlobalBlock[32];

void *_Block_copy(const void *argument)
{
    const struct block *block = argument;
    struct block *copy;

    if (block == NULL || (block->flags & BLOCK_IS_GLOBAL) != 0) {
        return (void *)(uintptr_t)argument;
    }
    if ((block->flags & BLOCK_ON_HEAP) != 0) {
        copy = (struct block *)(uintptr_t)argument;
        if ((__atomic_fetch_add(&copy->flags, BLOCK_ONE_REF, __ATOMIC_RELAXED) & BLOCK_REFS) == 0) {
            fprintf(stderr, "block: copied after its release\n");
            abort();
        }
        return copy;
    }
    copy = malloc(block->descriptor->size);
    memcpy(copy, block, block->descriptor->size);
    copy->flags = (block->flags & ~BLOCK_REFS) | BLOCK_ON_HEAP | BLOCK_ONE_REF;
    if ((copy->flags & BLOCK_HAS_HELPERS) != 0) {
        copy->descriptor->copy(copy, block);
    }
    __atomic_add_fetch(&live_blocks, 1, __ATOMIC_RELAXED);
    return copy;
}

void _Block_release(const void *argument)
{
    struct block *block = (struct block *)(uintptr_t)argument;
    int refs;

    if (block == NULL || (block->flags & BLOCK_ON_HEAP) == 0) {
        return;
    }
    refs = __atomic_sub_fetch(&block->flags, BLOCK_ONE_REF, __ATOMIC_ACQ_REL) & BLOCK_REFS;
    if (refs != 0) {
        return;
    }
    if ((block->flags & BLOCK_HAS_HELPERS) != 0) {
        block->descriptor->dispose(block);
    }
    free(block);
    __atomic_sub_fetch(&live_blocks, 1, __ATOMIC_RELEASE);
}

void _Block_object_assign(void *to, const void *object, int flags);
void _Block_object_dispose(const void *object, int flags);

void _Block_object_assign(void *to, const void *object, int flags)
{
    if (flags != FIELD_IS_BLOCK) {
        abort();
    }
    *(void **)to = _Block_copy(object);
}

void _Block_object_dispose(const void *object, int flags)
{
    if (flags != FIELD_IS_BLOCK) {
        abort();
    }
    _Block_release(object);
}
