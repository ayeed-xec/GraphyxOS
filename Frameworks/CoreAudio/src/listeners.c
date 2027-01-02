// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "listeners.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#ifdef __BLOCKS__
#include <Block.h>
#include <CoreFoundation/CFRunLoop.h>
#endif

#include "audio_message.h"
#include "io.h"
#include "system.h"

// ---- the list

struct entry {
    struct entry *next;
    uint64_t number; // never used again, so that one that is gone is not taken for a new one
    struct listener listener;
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct entry *entries; // in the order in which they came
static uint64_t numbers;

static bool same(const struct listener *a, const struct listener *b, bool any_data)
{
    return a->kind == b->kind && a->object == b->object && a->proc == b->proc &&
           a->queue == b->queue && a->address.mSelector == b->address.mSelector &&
           a->address.mScope == b->address.mScope && a->address.mElement == b->address.mElement &&
           (any_data || a->data == b->data);
}

static void keep(const struct listener *listener)
{
#ifdef __BLOCKS__
    if (listener->kind == LISTENER_BLOCK) {
        // It is on the heap already, so this only counts.
        (void)Block_copy((AudioObjectPropertyListenerBlock)listener->proc);
        if (listener->queue != NULL) {
            dispatch_retain(listener->queue);
        }
    }
#else
    (void)listener;
#endif
}

static void let_go(const struct listener *listener)
{
#ifdef __BLOCKS__
    if (listener->kind == LISTENER_BLOCK) {
        Block_release((AudioObjectPropertyListenerBlock)listener->proc);
        if (listener->queue != NULL) {
            dispatch_release(listener->queue);
        }
    }
#else
    (void)listener;
#endif
}

OSStatus listeners_add(const struct listener *listener)
{
    struct entry *new = malloc(sizeof *new);
    if (new == NULL) {
        return kAudioHardwareUnspecifiedError;
    }
    pthread_mutex_lock(&lock);
    struct entry **end = &entries;
    while (*end != NULL && !same(&(*end)->listener, listener, false)) {
        end = &(*end)->next;
    }
    const bool there = *end != NULL;
    if (!there) {
        *new = (struct entry){NULL, ++numbers, *listener};
        keep(listener);
        *end = new;
    }
    pthread_mutex_unlock(&lock);
    if (there) {
        free(new); // nobody is told twice of the same thing
    }
    return kAudioHardwareNoError;
}

OSStatus listeners_remove(const struct listener *listener, bool any_data)
{
    struct entry *gone = NULL;
    pthread_mutex_lock(&lock);
    for (struct entry **place = &entries; *place != NULL;) {
        struct entry *one = *place;
        if (!same(&one->listener, listener, any_data)) {
            place = &one->next;
            continue;
        }
        *place = one->next;
        one->next = gone;
        gone = one;
    }
    pthread_mutex_unlock(&lock);
    while (gone != NULL) { // the end of a block may call anything, so without the lock
        struct entry *next = gone->next;
        let_go(&gone->listener);
        free(gone);
        gone = next;
    }
    return kAudioHardwareNoError;
}

void listeners_remove_all(void)
{
    pthread_mutex_lock(&lock);
    struct entry *gone = entries;
    entries = NULL;
    pthread_mutex_unlock(&lock);
    while (gone != NULL) {
        struct entry *next = gone->next;
        let_go(&gone->listener);
        free(gone);
        gone = next;
    }
}

static bool is_there(uint64_t number)
{
    pthread_mutex_lock(&lock);
    const struct entry *one = entries;
    while (one != NULL && one->number != number) {
        one = one->next;
    }
    pthread_mutex_unlock(&lock);
    return one != NULL;
}

// ---- telling one of them

static void call(const struct listener *to, AudioObjectID object, UInt32 count,
                 const AudioObjectPropertyAddress *changed)
{
    switch (to->kind) {
    case LISTENER_PROC:
        ((AudioObjectPropertyListenerProc)to->proc)(object, count, changed, to->data);
        return;
    case LISTENER_BLOCK:
#ifdef __BLOCKS__
        ((AudioObjectPropertyListenerBlock)to->proc)(count, changed);
#endif
        return;
    case LISTENER_HARDWARE:
        for (UInt32 i = 0; i < count; i++) {
            ((AudioHardwarePropertyListenerProc)to->proc)(changed[i].mSelector, to->data);
        }
        return;
    case LISTENER_DEVICE:
        for (UInt32 i = 0; i < count; i++) {
            ((AudioDevicePropertyListenerProc)to->proc)(
                object, changed[i].mElement, changed[i].mScope == kAudioObjectPropertyScopeInput,
                changed[i].mSelector, to->data);
        }
        return;
    case LISTENER_STREAM:
        for (UInt32 i = 0; i < count; i++) {
            ((AudioStreamPropertyListenerProc)to->proc)(object, changed[i].mElement,
                                                        changed[i].mSelector, to->data);
        }
        return;
    }
}

static void tell(const struct entry *one, AudioObjectID object, UInt32 count,
                 const AudioObjectPropertyAddress *changed)
{
#ifdef __BLOCKS__
    if (one->listener.queue != NULL) {
        // The queue may be busy for long. By then the listener may be gone, and is not called.
        AudioObjectPropertyAddress *kept = malloc(count * sizeof *kept);
        if (kept == NULL) {
            return;
        }
        memcpy(kept, changed, count * sizeof *kept);
        const uint64_t number = one->number;
        const AudioObjectPropertyListenerBlock block =
            (AudioObjectPropertyListenerBlock)one->listener.proc;
        dispatch_async(one->listener.queue, ^{
          if (is_there(number)) {
              block(count, kept);
          }
          free(kept);
        });
        return;
    }
#endif
    if (is_there(one->number)) {
        call(&one->listener, object, count, changed);
    }
}

// ---- telling all

static bool matches(const AudioObjectPropertyAddress *wanted,
                    const AudioObjectPropertyAddress *changed)
{
    return (wanted->mSelector == kAudioObjectPropertySelectorWildcard ||
            wanted->mSelector == changed->mSelector) &&
           (wanted->mScope == kAudioObjectPropertyScopeWildcard ||
            changed->mScope == kAudioObjectPropertyScopeWildcard ||
            wanted->mScope == changed->mScope) &&
           (wanted->mElement == kAudioObjectPropertyElementWildcard ||
            changed->mElement == kAudioObjectPropertyElementWildcard ||
            wanted->mElement == changed->mElement);
}

// A copy of the list as it is now. Listeners add and remove others while they are told.
static struct entry *snapshot(size_t *count)
{
    pthread_mutex_lock(&lock);
    *count = 0;
    for (const struct entry *one = entries; one != NULL; one = one->next) {
        (*count)++;
    }
    struct entry *copy = *count > 0 ? malloc(*count * sizeof *copy) : NULL;
    *count = copy != NULL ? *count : 0;
    const struct entry *one = entries;
    for (size_t i = 0; i < *count; i++, one = one->next) {
        copy[i] = *one;
        keep(&one->listener);
    }
    pthread_mutex_unlock(&lock);
    return copy;
}

#define MOST 32u // changes that one call of a listener tells of

// Changes of one object. With a count of 0, everything may have changed, for everybody.
static void tell_all(AudioObjectID object, UInt32 count, const AudioObjectPropertyAddress *changed)
{
    size_t listeners;
    struct entry *all = snapshot(&listeners);
    for (size_t i = 0; i < listeners; i++) {
        const struct listener *to = &all[i].listener;
        if (count == 0) {
            // That is told by itself, and only when it is so.
            if (to->address.mSelector != kAudioHardwarePropertyServiceRestarted) {
                tell(&all[i], to->object, 1, &to->address);
            }
        }
        else if (to->object == object) {
            AudioObjectPropertyAddress found[MOST];
            UInt32 finds = 0;
            for (UInt32 c = 0; c < count; c++) {
                if (matches(&to->address, &changed[c])) {
                    found[finds++] = changed[c];
                }
            }
            if (finds > 0) {
                tell(&all[i], object, finds, found);
            }
        }
        let_go(to);
    }
    free(all);
}

// ---- notices

struct notice {
    struct notice *next;
    uint32_t count; // 0: some were lost
    struct audio_address changed[];
};

static pthread_mutex_t notice_lock = PTHREAD_MUTEX_INITIALIZER;
static struct notice *first_notice;
static struct notice **last_notice = &first_notice;
static bool lost; // there was no memory for one
static bool restarted;
static struct system_event event;

void notices_wake(void)
{
    system_event_signal(&event);
}

void notices_take(const void *message, size_t size)
{
    struct audio_message head;
    const void *nothing, *value;
    if (!audio_message_read(message, size, &head, &nothing, &value) ||
        head.kind != AUDIO_MESSAGE_NOTICE) {
        return;
    }
    const uint32_t count = head.value_size / sizeof(struct audio_address);
    struct notice *new = malloc(sizeof *new + count * sizeof(struct audio_address));
    pthread_mutex_lock(&notice_lock);
    if (new != NULL) {
        new->next = NULL;
        new->count = count;
        if (count > 0) {
            memcpy(new->changed, value, count * sizeof(struct audio_address));
        }
        *last_notice = new;
        last_notice = &new->next;
    }
    lost |= new == NULL;
    pthread_mutex_unlock(&notice_lock);
    notices_wake();
}

void notices_restarted(void)
{
    pthread_mutex_lock(&notice_lock);
    restarted = lost = true;
    pthread_mutex_unlock(&notice_lock);
    notices_wake();
}

static void tell_notice(const struct notice *notice)
{
    for (uint32_t i = 0; i < notice->count;) {
        // What belongs to one object and came together is told together.
        const AudioObjectID object = notice->changed[i].object;
        AudioObjectPropertyAddress changed[MOST];
        UInt32 count = 0;
        for (; i < notice->count && count < MOST && notice->changed[i].object == object; i++) {
            const struct audio_address *one = &notice->changed[i];
            changed[count++] =
                (AudioObjectPropertyAddress){one->selector, one->scope, one->element};
            if (one->selector == kAudioDevicePropertyDeviceIsAlive) {
                io_look_after(object);
            }
        }
        tell_all(object, count, changed);
    }
    if (notice->count == 0) {
        io_look_after(kAudioObjectUnknown);
        tell_all(kAudioObjectUnknown, 0, NULL);
    }
}

void notices_tell(void)
{
    AudioObjectID late;
    while ((late = io_overloaded()) != kAudioObjectUnknown) {
        const AudioObjectPropertyAddress over = {kAudioDeviceProcessorOverload,
                                                 kAudioObjectPropertyScopeGlobal,
                                                 kAudioObjectPropertyElementMain};
        tell_all(late, 1, &over);
    }
    for (;;) {
        pthread_mutex_lock(&notice_lock);
        struct notice *one = first_notice;
        if (one != NULL) {
            first_notice = one->next;
            last_notice = first_notice != NULL ? last_notice : &first_notice;
        }
        const bool some_lost = one == NULL && lost;
        lost = one != NULL && lost;
        const bool is_new = some_lost && restarted;
        restarted = restarted && !is_new;
        pthread_mutex_unlock(&notice_lock);
        if (one == NULL && !some_lost) {
            return;
        }
        if (is_new) {
            const AudioObjectPropertyAddress what = {kAudioHardwarePropertyServiceRestarted,
                                                     kAudioObjectPropertyScopeGlobal,
                                                     kAudioObjectPropertyElementMain};
            tell_all(kAudioObjectSystemObject, 1, &what);
        }
        const struct notice everything = {0};
        tell_notice(one != NULL ? one : &everything);
        free(one);
    }
}

// ---- the thread

static pthread_mutex_t loop_lock = PTHREAD_MUTEX_INITIALIZER;
static const void *run_loop;

#ifdef __BLOCKS__
static bool tell_in_run_loop(void)
{
    pthread_mutex_lock(&loop_lock);
    CFRunLoopRef loop = (CFRunLoopRef)run_loop;
    if (loop != NULL) {
        CFRunLoopPerformBlock(loop, kCFRunLoopCommonModes, ^{
          notices_tell();
        });
        CFRunLoopWakeUp(loop);
    }
    pthread_mutex_unlock(&loop_lock);
    return loop != NULL;
}
#else
static bool tell_in_run_loop(void)
{
    return false;
}
#endif

OSStatus notices_set_run_loop(const void *loop)
{
#ifdef __BLOCKS__
    if (loop != NULL) {
        CFRetain(loop);
    }
    pthread_mutex_lock(&loop_lock);
    const void *old = run_loop;
    run_loop = loop;
    pthread_mutex_unlock(&loop_lock);
    if (old != NULL) {
        CFRelease(old);
    }
    return kAudioHardwareNoError;
#else
    return loop == NULL ? kAudioHardwareNoError : kAudioHardwareUnsupportedOperationError;
#endif
}

const void *notices_run_loop(void)
{
    pthread_mutex_lock(&loop_lock);
    const void *loop = run_loop;
    pthread_mutex_unlock(&loop_lock);
    return loop;
}

static void body(void *nothing)
{
    (void)nothing;
    for (;;) {
        system_event_wait(&event);
        if (!tell_in_run_loop()) {
            notices_tell();
        }
    }
}

bool notices_begin(void)
{
    static pthread_mutex_t begin_lock = PTHREAD_MUTEX_INITIALIZER;
    static bool has_event, begun;
    pthread_mutex_lock(&begin_lock);
    has_event = has_event || system_event_init(&event);
    begun = begun || (has_event && system_thread("com.apple.audio.notifications", body, NULL));
    const bool done = begun;
    pthread_mutex_unlock(&begin_lock);
    return done;
}
