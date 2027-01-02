/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the core needs of the system: memory, references, the lock, a transaction for each thread
   that its run loop commits, the clock, and calls on the main thread. */

#include "QuartzCorePrivate.h"

#include <mach/mach_time.h>
#include <pthread.h>
#include <stdlib.h>

/* After everything else of a turn (claim 40). */
enum { COMMIT_ORDER = 2000000 };

struct thread_state {
    struct ca_thread core;
    CFRunLoopObserverRef observer;
};

static pthread_once_t once = PTHREAD_ONCE_INIT;
static pthread_mutex_t mutex;
static pthread_key_t thread_key;
static double seconds_of_tick;

/* Under the lock: how often it is taken, and what is to be released after it. */
static unsigned lock_depth;
static id *let_go;
static size_t let_go_count, let_go_room;

/* The layers that have animations. They are not kept: each takes itself out. */
static CFMutableSetRef animated;
static CFRunLoopTimerRef end_timer;

static void end_thread(void *state);

static void set_up(void)
{
    mach_timebase_info_data_t base;
    pthread_mutexattr_t attributes;

    mach_timebase_info(&base);
    seconds_of_tick = (double)base.numer / (double)base.denom * 1e-9;
    pthread_mutexattr_init(&attributes);
    pthread_mutexattr_settype(&attributes, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&mutex, &attributes);
    pthread_mutexattr_destroy(&attributes);
    if (pthread_key_create(&thread_key, end_thread) != 0)
        abort();
}

CFTimeInterval CACurrentMediaTime(void)
{
    pthread_once(&once, set_up);
    return (double)mach_absolute_time() * seconds_of_tick;
}

void lock_layers(void)
{
    pthread_once(&once, set_up);
    pthread_mutex_lock(&mutex);
    lock_depth++;
}

void unlock_layers(void)
{
    id few[8];
    id *list = few;
    size_t count = 0;

    if (--lock_depth == 0 && let_go_count > 0) {
        count = let_go_count;
        let_go_count = 0;
        if (count <= sizeof(few) / sizeof(few[0])) {
            memcpy(few, let_go, count * sizeof(few[0]));
        }
        else {
            list = let_go;
            let_go = NULL;
            let_go_room = 0;
        }
    }
    pthread_mutex_unlock(&mutex);
    for (size_t i = 0; i < count; i++)
        [list[i] release];
    if (list != few)
        free(list);
}

@protocol Leaving
- (BOOL)retainWeakReference; /* of NSObject, whose header keeps it from programs */
@end

CALayer *retain_layer(const struct ca_layer *core)
{
    CALayer *layer = layer_of(core);

    return [(id<Leaving>)layer retainWeakReference] ? layer : nil;
}

void raise_no_memory(void)
{
    [NSException raise:NSMallocException format:@"Core Animation is out of memory"];
    abort();
}

void raise_status(enum ca_status status, id object, NSString *what)
{
    if (status == CA_NO_MEMORY)
        raise_no_memory();
    if (status == CA_INVALID)
        [NSException raise:@"CALayerInvalid" format:@"%@: %@ is not valid", object, what];
}

/* Threads. */

static unsigned long turn = 1;
static NSMutableArray *turn_objects;

unsigned long this_turn(void)
{
    return turn;
}

void keep_for_turn(id object)
{
    if (turn_objects == nil)
        turn_objects = [[NSMutableArray alloc] init];
    [turn_objects addObject:object];
}

void end_turn(void)
{
    NSMutableArray *old = turn_objects;

    if (!pthread_main_np())
        return;
    turn++;
    turn_objects = nil;
    /* Without the lock: a layer of the program may go away with its copy. */
    [old release];
}

enum ca_status commit_layers(struct ca_thread *thread, bool flush)
{
    enum ca_status status = CA_OK;

    lock_layers();
    @try {
        if (flush)
            ca_flush(thread, CACurrentMediaTime());
        else
            status = ca_commit(thread, CACurrentMediaTime());
    }
    @catch (...) {
        /* It comes from a call that is made without the lock. */
        lock_layers();
        ca_abandon(thread);
        unlock_layers();
        @throw;
    }
    unlock_layers();
    return status;
}

static void drop_observer(struct thread_state *state)
{
    if (state->observer == NULL)
        return;
    CFRunLoopObserverInvalidate(state->observer);
    CFRelease(state->observer);
    state->observer = NULL;
}

static void commit_turn(CFRunLoopObserverRef observer, CFRunLoopActivity activity, void *info)
{
    struct thread_state *state = info;
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    (void)observer;
    (void)activity;
    @try {
        if (state->core.implicit)
            commit_layers(&state->core, true);
    }
    @catch (...) {
        /* The run loop never calls an observer again that did not return. */
        drop_observer(state);
        quartz_host.arm(NULL, &state->core);
        @throw;
    }
    end_turn();
    [pool drain];
}

struct ca_thread *this_thread(void)
{
    struct thread_state *state;

    pthread_once(&once, set_up);
    state = pthread_getspecific(thread_key);
    if (state == NULL) {
        state = calloc(1, sizeof(*state));
        if (state == NULL || pthread_setspecific(thread_key, state) != 0) {
            free(state);
            raise_no_memory();
        }
        state->core.host = &quartz_host;
    }
    return &state->core;
}

/* A thread without a run loop commits as it ends (claim 42). */
static void end_thread(void *value)
{
    struct thread_state *state = value;
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    /* Layout and drawing may use transactions of their own. */
    pthread_setspecific(thread_key, state);
    while (commit_layers(&state->core, false) == CA_OK)
        ;
    commit_layers(&state->core, true);
    lock_layers();
    ca_thread_destroy(&state->core);
    unlock_layers();
    pthread_setspecific(thread_key, NULL);
    drop_observer(state);
    free(state);
    [pool release];
}

static void host_arm(void *context, struct ca_thread *thread)
{
    struct thread_state *state = (struct thread_state *)thread;
    CFRunLoopObserverContext info = {0, state, NULL, NULL, NULL};

    (void)context;
    if (state->observer != NULL)
        return;
    state->observer = CFRunLoopObserverCreate(NULL, kCFRunLoopBeforeWaiting | kCFRunLoopExit, true,
                                              COMMIT_ORDER, commit_turn, &info);
    if (state->observer != NULL)
        CFRunLoopAddObserver(CFRunLoopGetCurrent(), state->observer, kCFRunLoopCommonModes);
}

/* Calls to the program. */

void call_on_main(void (^block)(void))
{
    CFRunLoopPerformBlock(CFRunLoopGetMain(), kCFRunLoopCommonModes, block);
    CFRunLoopWakeUp(CFRunLoopGetMain());
}

static void *host_resize(void *context, void *block, size_t old_size, size_t size)
{
    (void)context;
    (void)old_size;
    if (size == 0) {
        free(block);
        return NULL;
    }
    return realloc(block, size);
}

static void host_retain(void *context, const void *object)
{
    (void)context;
    [(id)object retain];
}

static void host_release(void *context, const void *object)
{
    (void)context;
    if (let_go_count == let_go_room) {
        size_t room = let_go_room == 0 ? 16 : let_go_room * 2;
        id *more = realloc(let_go, room * sizeof(*more));
        if (more == NULL) {
            [(id)object autorelease];
            return;
        }
        let_go = more;
        let_go_room = room;
    }
    let_go[let_go_count++] = (id)object;
}

static bool host_keep(void *context, const void *owner)
{
    CALayer *layer = retain_layer(&state_of((CALayer *)owner)->core);

    (void)context;
    [layer autorelease];
    return layer != nil;
}

static void host_layout(void *context, const void *owner)
{
    (void)context;
    unlock_layers();
    [(CALayer *)owner layoutSublayers];
    lock_layers();
}

static void host_display(void *context, const void *owner)
{
    (void)context;
    unlock_layers();
    [(CALayer *)owner display];
    lock_layers();
}

static void host_send(void *context, struct ca_layer *const *layers, size_t count, double now)
{
    (void)context;
    (void)now;
    for (size_t i = 0; i < count; i++) {
        if (layers[i]->entry_count > 0)
            watch_animations(layers[i]);
    }
}

static void host_started(void *context, const void *object)
{
    CAAnimationRecord *record = (CAAnimationRecord *)object;
    CAAnimation *animation = record->object;

    (void)context;
    [animation media]->begin = record->animation.media.begin;
    if ([(id)[animation delegate] respondsToSelector:@selector(animationDidStart:)])
        call_on_main(^{
          [[animation delegate] animationDidStart:animation];
        });
}

static void host_stopped(void *context, const void *object, bool finished)
{
    CAAnimation *animation = ((CAAnimationRecord *)object)->object;

    (void)context;
    if ([(id)[animation delegate] respondsToSelector:@selector(animationDidStop:finished:)])
        call_on_main(^{
          [[animation delegate] animationDidStop:animation finished:finished];
        });
}

static void host_complete(void *context, const void *block)
{
    (void)context;
    call_on_main((void (^)(void))block);
}

const struct ca_host quartz_host = {
    .resize = host_resize,
    .retain = host_retain,
    .release = host_release,
    .keep = host_keep,
    .arm = host_arm,
    .layout = host_layout,
    .display = host_display,
    .send = host_send,
    .started = host_started,
    .stopped = host_stopped,
    .complete = host_complete,
};

/* The ends of animations. */

static void end_due(CFRunLoopTimerRef timer, void *info)
{
    double now = CACurrentMediaTime();
    double next = INFINITY;
    const void **layers;
    CFIndex count;

    (void)timer;
    (void)info;
    lock_layers();
    count = CFSetGetCount(animated);
    layers = calloc((size_t)count + 1, sizeof(*layers));
    if (layers != NULL) {
        CFSetGetValues(animated, layers);
        for (CFIndex i = 0; i < count; i++) {
            /* One that went away meanwhile took itself out. */
            if (!CFSetContainsValue(animated, layers[i]))
                continue;
            struct ca_layer *layer = (struct ca_layer *)layers[i];
            next = fmin(next, ca_end_animations(layer, now));
            if (layer->entry_count == 0)
                CFSetRemoveValue(animated, layer);
        }
        free(layers);
    }
    else {
        next = now + 1;
    }
    if (isfinite(next))
        CFRunLoopTimerSetNextFireDate(end_timer, CFAbsoluteTimeGetCurrent() + (next - now));
    unlock_layers();
}

void watch_animations(struct ca_layer *layer)
{
    /* Far away: each look sets the time of the next. */
    static const double years = 1e9;

    lock_layers();
    if (animated == NULL && layer == NULL) {
        unlock_layers();
        return;
    }
    if (animated == NULL) {
        animated = CFSetCreateMutable(NULL, 0, NULL);
        end_timer = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent() + years, years, 0, 0,
                                         end_due, NULL);
        if (animated == NULL || end_timer == NULL)
            raise_no_memory();
        CFRunLoopAddTimer(CFRunLoopGetMain(), end_timer, kCFRunLoopCommonModes);
    }
    if (layer != NULL)
        CFSetAddValue(animated, layer);
    CFRunLoopTimerSetNextFireDate(end_timer, CFAbsoluteTimeGetCurrent());
    unlock_layers();
}

void forget_animations(struct ca_layer *layer)
{
    if (animated != NULL)
        CFSetRemoveValue(animated, layer);
}
