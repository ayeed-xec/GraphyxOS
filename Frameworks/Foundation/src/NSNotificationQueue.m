/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSNotificationQueue.
 *
 * A notification that waits belongs to the run loop of the thread that enqueued it: the queue
 * has one schedule for each such thread, with the waiting notifications of that thread and
 * the run loop observers that post them. Only that thread posts them, and only that thread
 * takes its schedule down: when one of its observers fires and finds nothing waiting, or when
 * the thread ends, where what still waits is dropped with it.
 *
 * Who owns what: the run loop owns the observers, each observer owns the queue (through its
 * context), the queue owns its center. The schedule holds the run loop and the observers, and
 * the thread's own record of its schedules ends that circle when the thread ends. Nothing
 * points from the center back to a queue.
 *
 * The lock covers the lists of waiting notifications and nothing else. Nothing of the program
 * runs with it held: names are compared as strings of our own, and a notification that leaves
 * a list is released after the unlock.
 *
 * Coalescing and dequeueing look at every waiting notification of the queue, O(n). The lists
 * are emptied on each pass of the run loop and coalescing is what keeps them short, so there
 * is no index by name and sender.
 */

#include "FoundationPrivate.h"

#include <pthread.h>

enum { StyleASAP, StyleIdle, StyleCount };

typedef struct QueueEntry {
    struct QueueEntry *next;
    struct QueueEntry *previous;
    NSNotification *notification;
    /* What coalescing compares, taken when the notification was enqueued. */
    CFStringRef name;
    id object;
    /* The modes it may be posted in, as CFStrings; NULL for the default mode only. */
    CFArrayRef modes;
    BOOL common; /* kCFRunLoopCommonModes is among them */
    BOOL linked;
    unsigned long long sequence; /* order of arrival in the queue; the oldest match wins */
    long references;             /* changed with the lock held */
} QueueEntry;

typedef struct EntryList {
    QueueEntry *first;
    QueueEntry *last;
} EntryList;

/* What one queue has in one run loop. */
typedef struct QueueSchedule {
    struct QueueSchedule *next;       /* the schedules of the queue; under its lock */
    struct QueueSchedule *threadNext; /* the schedules of the thread; that thread only */
    NSNotificationQueue *queue;       /* not retained: the observers hold the queue */
    CFRunLoopRef runLoop;
    EntryList lists[StyleCount]; /* oldest first; under the queue's lock */
    /* The rest is used by the schedule's own thread only. One observer of each style is in the
       modes that notifications named, the other in the common modes. */
    CFRunLoopObserverRef named[StyleCount];
    CFRunLoopObserverRef common[StyleCount];
    unsigned busy; /* posts in progress; the schedule stays while there is one */
} QueueSchedule;

/* Kept for each thread that used a queue. */
typedef struct ThreadState {
    NSNotificationQueue *defaultQueue;
    QueueSchedule *schedules;
    BOOL exiting;
} ThreadState;

struct Match {
    CFStringRef name;
    id object;
    unsigned mask;
};

static unsigned knownCoalescingMask(NSUInteger mask)
{
    return (unsigned)(mask & (NSNotificationCoalescingOnName | NSNotificationCoalescingOnSender));
}

static BOOL entryMatches(const QueueEntry *entry, const struct Match *match)
{
    if ((match->mask & NSNotificationCoalescingOnName) != 0 &&
        (entry->name == NULL || match->name == NULL || !CFEqual(entry->name, match->name)))
        return NO;
    if ((match->mask & NSNotificationCoalescingOnSender) != 0 && entry->object != match->object)
        return NO;
    return YES;
}

static BOOL entryAllowsMode(const QueueEntry *entry, CFStringRef mode, BOOL modeIsCommon)
{
    if (entry->modes == NULL)
        return CFEqual(mode, kCFRunLoopDefaultMode);
    if (entry->common && modeIsCommon)
        return YES;
    CFIndex const count = CFArrayGetCount(entry->modes);

    for (CFIndex i = 0; i < count; i++)
        if (CFEqual((CFStringRef)CFArrayGetValueAtIndex(entry->modes, i), mode))
            return YES;
    return NO;
}

/* The modes as strings of our own, or NULL when there are none (the default mode only).
   Modes that are not strings are skipped. The caller releases the result. */
static CFArrayRef createModeArray(NSArray *modes, BOOL *common)
{
    CFIndex const count = (modes == nil) ? 0 : (CFIndex)[modes count];

    *common = NO;
    if (count == 0)
        return NULL;
    CFMutableArrayRef const result =
        CFArrayCreateMutable(kCFAllocatorDefault, count, &kCFTypeArrayCallBacks);

    if (result == NULL)
        _NSRaise(NSMallocException, @"*** -[NSNotificationQueue enqueueNotification:]: no memory");
    @try {
        for (id each in modes) {
            if (![each isKindOfClass:[NSString class]])
                continue;
            CFStringRef const mode = _NSCreateCFString(each);

            if (CFEqual(mode, kCFRunLoopCommonModes))
                *common = YES;
            CFArrayAppendValue(result, mode);
            CFRelease(mode);
        }
    }
    @catch (id exception) {
        CFRelease(result);
        @throw;
    }
    if (CFArrayGetCount(result) == 0) {
        CFRelease(result);
        return NULL;
    }
    return result;
}

static void freeEntry(QueueEntry *entry)
{
    [entry->notification release];
    if (entry->name != NULL)
        CFRelease(entry->name);
    if (entry->modes != NULL)
        CFRelease(entry->modes);
    free(entry);
}

/* Frees the entries collected, through `next`, while the lock was held. Releasing a
   notification can run a -dealloc of the program, so this is for after the unlock. */
static void freeEntries(QueueEntry *doomed)
{
    while (doomed != NULL) {
        QueueEntry *const next = doomed->next;

        freeEntry(doomed);
        doomed = next;
    }
}

/* The lock is held. */
static void releaseEntryLocked(QueueEntry *entry, QueueEntry **doomed)
{
    if (--entry->references != 0)
        return;
    entry->next = *doomed;
    *doomed = entry;
}

/* The lock is held. The reference of the list passes to the caller. */
static void unlinkEntryLocked(EntryList *list, QueueEntry *entry)
{
    if (entry->previous != NULL)
        entry->previous->next = entry->next;
    else
        list->first = entry->next;
    if (entry->next != NULL)
        entry->next->previous = entry->previous;
    else
        list->last = entry->previous;
    entry->next = entry->previous = NULL;
    entry->linked = NO;
}

static const void *queueRetain(const void *info)
{
    return [(id)info retain];
}

static void queueRelease(const void *info)
{
    [(id)info release];
}

static void dropObservers(CFRunLoopObserverRef *observers, int count)
{
    for (int i = 0; i < count; i++) {
        if (observers[i] == NULL)
            continue;
        /* Takes it out of every mode and gives up its reference to the queue. */
        CFRunLoopObserverInvalidate(observers[i]);
        CFRelease(observers[i]);
        observers[i] = NULL;
    }
}

@implementation NSNotificationQueue {
    NSNotificationCenter *_center;
    QueueSchedule *_schedules;
    unsigned long long _nextSequence;
    pthread_mutex_t _lock;
}

static pthread_key_t threadStateKey;
static int threadStateKeyError;
static pthread_once_t threadStateOnce = PTHREAD_ONCE_INIT;

static BOOL scheduleIsEmptyLocked(const QueueSchedule *schedule)
{
    return schedule->lists[StyleASAP].first == NULL && schedule->lists[StyleIdle].first == NULL;
}

static BOOL scheduleHasObservers(const QueueSchedule *schedule)
{
    for (int style = 0; style < StyleCount; style++)
        if (schedule->named[style] != NULL || schedule->common[style] != NULL)
            return YES;
    return NO;
}

/* Takes the schedule out of its queue and its run loop and frees it; on the schedule's own
   thread. Unless forced, a schedule that has something waiting or is posting stays, and NO is
   returned. Forced, what waits is dropped. The queue may be gone when this returns. */
static BOOL takeDownSchedule(ThreadState *state, QueueSchedule *schedule, BOOL force)
{
    NSNotificationQueue *const queue = schedule->queue;
    QueueEntry *doomed = NULL;

    if (!force && schedule->busy != 0)
        return NO;
    pthread_mutex_lock(&queue->_lock);
    if (!force && !scheduleIsEmptyLocked(schedule)) {
        pthread_mutex_unlock(&queue->_lock);
        return NO;
    }
    for (QueueSchedule **at = &queue->_schedules; *at != NULL; at = &(*at)->next)
        if (*at == schedule) {
            *at = schedule->next;
            break;
        }
    for (int style = 0; style < StyleCount; style++)
        while (schedule->lists[style].first != NULL) {
            QueueEntry *const entry = schedule->lists[style].first;

            unlinkEntryLocked(&schedule->lists[style], entry);
            releaseEntryLocked(entry, &doomed);
        }
    pthread_mutex_unlock(&queue->_lock);

    for (QueueSchedule **at = &state->schedules; *at != NULL; at = &(*at)->threadNext)
        if (*at == schedule) {
            *at = schedule->threadNext;
            break;
        }
    CFRunLoopObserverRef observers[2 * StyleCount];
    CFRunLoopRef const runLoop = schedule->runLoop;

    for (int style = 0; style < StyleCount; style++) {
        observers[2 * style] = schedule->named[style];
        observers[2 * style + 1] = schedule->common[style];
    }
    free(schedule);
    /* The last observer to go may release the queue for good. */
    dropObservers(observers, 2 * StyleCount);
    CFRelease(runLoop);
    freeEntries(doomed);
    return YES;
}

/* The thread ends: what its run loop would have posted is dropped, and its queue released. */
static void destroyThreadState(void *value)
{
    ThreadState *const state = value;

    /* A -dealloc run from here may use a queue again; it finds this state, marked. */
    state->exiting = YES;
    pthread_setspecific(threadStateKey, state);
    while (state->schedules != NULL)
        (void)takeDownSchedule(state, state->schedules, YES);
    NSNotificationQueue *const queue = state->defaultQueue;

    state->defaultQueue = nil;
    [queue release];
    pthread_setspecific(threadStateKey, NULL);
    free(state);
}

static void createThreadStateKey(void)
{
    threadStateKeyError = pthread_key_create(&threadStateKey, destroyThreadState);
}

/* The state of the current thread, or NULL when it has none and `create` is NO. */
static ThreadState *currentThreadState(BOOL create)
{
    pthread_once(&threadStateOnce, createThreadStateKey);
    if (threadStateKeyError != 0)
        _NSRaise(NSInternalInconsistencyException,
                 @"*** NSNotificationQueue: no thread-specific key (error %d)",
                 threadStateKeyError);
    ThreadState *state = pthread_getspecific(threadStateKey);

    if (state == NULL && create) {
        state = calloc(1, sizeof(*state));
        if (state == NULL || pthread_setspecific(threadStateKey, state) != 0) {
            free(state);
            _NSRaise(NSMallocException, @"*** NSNotificationQueue: no memory");
        }
    }
    return state;
}

static QueueSchedule *findSchedule(const ThreadState *state, const NSNotificationQueue *queue)
{
    for (QueueSchedule *each = state->schedules; each != NULL; each = each->threadNext)
        if (each->queue == queue)
            return each;
    return NULL;
}

/* Posts, in the order they arrived, the waiting notifications of one style that the running
   mode allows, until none is left: a notification that an observer enqueues meanwhile is
   taken in the same pass (measured: queue-style/enqueued-in-observer).
   Open question (probe "queue-reenqueue-forever"): whether macOS ends the pass at some point
   when observers keep enqueueing. */
static void postWaiting(NSNotificationQueue *queue, QueueSchedule *schedule, int style)
{
    CFStringRef const mode = CFRunLoopCopyCurrentMode(schedule->runLoop);
    EntryList *const list = &schedule->lists[style];
    /* The last entry seen that is not for this mode. No entry is ever put before another, so
       the search goes on behind it instead of starting over for each post. */
    QueueEntry *skipped = NULL;
    /* The entry just posted. Its reference is given back under the lock, like any other: a run
       loop run by an observer may have this entry marked as its own `skipped`. */
    QueueEntry *posted = NULL;

    if (mode == NULL)
        return;
    @try {
        for (;;) {
            /* A mode is common exactly when the observer that is in the common modes is in
               it. That observer may be made by an observer of this very pass. */
            BOOL const modeIsCommon =
                schedule->common[style] != NULL &&
                CFRunLoopContainsObserver(schedule->runLoop, schedule->common[style], mode);
            QueueEntry *doomed = NULL;

            pthread_mutex_lock(&queue->_lock);
            if (posted != NULL)
                releaseEntryLocked(posted, &doomed);
            posted = NULL;
            QueueEntry *behind = (skipped != NULL && skipped->linked) ? skipped : NULL;
            QueueEntry *entry = (behind != NULL) ? behind->next : list->first;

            while (entry != NULL && !entryAllowsMode(entry, mode, modeIsCommon)) {
                behind = entry;
                entry = entry->next;
            }
            if (behind != skipped) {
                if (behind != NULL)
                    behind->references++;
                if (skipped != NULL)
                    releaseEntryLocked(skipped, &doomed);
                skipped = behind;
            }
            if (entry != NULL)
                unlinkEntryLocked(list, entry);
            pthread_mutex_unlock(&queue->_lock);
            freeEntries(doomed);
            if (entry == NULL)
                break;
            /* The reference the list had is now `posted`. */
            posted = entry;
            [queue->_center postNotification:entry->notification];
        }
    }
    @finally {
        if (skipped != NULL || posted != NULL) {
            QueueEntry *doomed = NULL;

            pthread_mutex_lock(&queue->_lock);
            if (skipped != NULL)
                releaseEntryLocked(skipped, &doomed);
            if (posted != NULL)
                releaseEntryLocked(posted, &doomed);
            pthread_mutex_unlock(&queue->_lock);
            freeEntries(doomed);
        }
        CFRelease(mode);
    }
}

static void queueObserverCallout(CFRunLoopObserverRef observer, CFRunLoopActivity activity,
                                 void *info);

/* Makes sure the observers of one style are in the modes given, in the run loop of the
   schedule; on the schedule's own thread, without the lock. Raises when there is no memory. */
static void addObservers(NSNotificationQueue *queue, QueueSchedule *schedule, int style,
                         CFArrayRef modes)
{
    CFRunLoopActivity const activity =
        (style == StyleIdle) ? kCFRunLoopBeforeWaiting : kCFRunLoopBeforeSources;
    CFRunLoopObserverContext context = {0, queue, queueRetain, queueRelease, NULL};
    CFIndex const count = (modes == NULL) ? 1 : CFArrayGetCount(modes);

    for (CFIndex i = 0; i < count; i++) {
        CFStringRef mode =
            (modes == NULL) ? kCFRunLoopDefaultMode : (CFStringRef)CFArrayGetValueAtIndex(modes, i);
        BOOL const isCommon = modes != NULL && CFEqual(mode, kCFRunLoopCommonModes);
        CFRunLoopObserverRef *const slot =
            isCommon ? &schedule->common[style] : &schedule->named[style];

        /* The run loop knows the common modes by this very pointer. */
        if (isCommon)
            mode = kCFRunLoopCommonModes;
        if (*slot == NULL) {
            *slot = CFRunLoopObserverCreate(kCFAllocatorDefault, activity, true, 0,
                                            queueObserverCallout, &context);
            if (*slot == NULL)
                _NSRaise(NSMallocException,
                         @"*** -[NSNotificationQueue enqueueNotification:]: no memory");
        }
        /* Does nothing when the observer is in that mode already. */
        CFRunLoopAddObserver(schedule->runLoop, *slot, mode);
    }
}

/* After an exception has left a callout, the run loop still has the observer marked as being
   called and never calls it again. So the observers are replaced by new ones, in the modes of
   what still waits. */
static void replaceObservers(NSNotificationQueue *queue, QueueSchedule *schedule)
{
    struct Need {
        CFArrayRef modes;
        int style;
    } *needs = NULL;
    size_t count = 0, filled = 0;

    dropObservers(schedule->named, StyleCount);
    dropObservers(schedule->common, StyleCount);
    pthread_mutex_lock(&queue->_lock);
    for (int style = 0; style < StyleCount; style++)
        for (QueueEntry *entry = schedule->lists[style].first; entry != NULL; entry = entry->next)
            count++;
    pthread_mutex_unlock(&queue->_lock);
    if (count != 0)
        needs = calloc(count, sizeof(*needs));
    if (needs == NULL)
        return;
    /* Only this thread adds to these lists, so they have not grown in between. */
    pthread_mutex_lock(&queue->_lock);
    for (int style = 0; style < StyleCount; style++)
        for (QueueEntry *entry = schedule->lists[style].first; entry != NULL && filled < count;
             entry = entry->next) {
            needs[filled].modes = (entry->modes != NULL) ? CFRetain(entry->modes) : NULL;
            needs[filled].style = style;
            filled++;
        }
    pthread_mutex_unlock(&queue->_lock);
    @try {
        for (size_t i = 0; i < filled; i++)
            addObservers(queue, schedule, needs[i].style, needs[i].modes);
    }
    @finally {
        for (size_t i = 0; i < filled; i++)
            if (needs[i].modes != NULL)
                CFRelease(needs[i].modes);
        free(needs);
    }
}

static void queueObserverCallout(CFRunLoopObserverRef observer, CFRunLoopActivity activity,
                                 void *info)
{
    NSNotificationQueue *const queue = (NSNotificationQueue *)info;
    ThreadState *const state = currentThreadState(NO);
    QueueSchedule *const schedule = (state != NULL) ? findSchedule(state, queue) : NULL;
    BOOL raised = YES;

    (void)observer;
    if (schedule == NULL)
        return;
    /* Nothing waits and nothing came since the last pass: the observers can go. */
    if (takeDownSchedule(state, schedule, NO))
        return;
    /* Taking the observers away, below or from a run loop run by an observer of the program,
       may give up the last reference to the queue. */
    [queue retain];
    schedule->busy++;
    @try {
        postWaiting(queue, schedule, (activity == kCFRunLoopBeforeWaiting) ? StyleIdle : StyleASAP);
        raised = NO;
    }
    @finally {
        schedule->busy--;
        if (raised)
            replaceObservers(queue, schedule);
        /* Left without observers, by the line above or by a callout inside this one that
           raised: nothing holds the queue for the schedule any more, so it must not stay. */
        if (!scheduleHasObservers(schedule))
            (void)takeDownSchedule(state, schedule, NO);
        [queue release];
    }
}

+ (NSNotificationQueue *)defaultQueue
{
    ThreadState *const state = currentThreadState(YES);

    /* A thread that is ending has given its queue up and gets no new one. */
    if (state->exiting)
        return nil;
    if (state->defaultQueue == nil)
        state->defaultQueue = [[NSNotificationQueue alloc]
            initWithNotificationCenter:[NSNotificationCenter defaultCenter]];
    return state->defaultQueue;
}

- (instancetype)init
{
    return [self initWithNotificationCenter:[NSNotificationCenter defaultCenter]];
}

- (instancetype)initWithNotificationCenter:(NSNotificationCenter *)notificationCenter
{
    self = [super init];
    if (self != nil) {
        _center = [notificationCenter retain];
        pthread_mutex_init(&_lock, NULL);
    }
    return self;
}

- (void)dealloc
{
    /* A schedule has observers, and they hold the queue: there is none here. */
    pthread_mutex_destroy(&_lock);
    [_center release];
    [super dealloc];
}

/* The oldest waiting notification of one style that matches, or NULL. The lock is held. */
static QueueEntry *firstMatchLocked(NSNotificationQueue *queue, const struct Match *match,
                                    int style)
{
    QueueEntry *best = NULL;

    for (QueueSchedule *schedule = queue->_schedules; schedule != NULL; schedule = schedule->next)
        for (QueueEntry *each = schedule->lists[style].first; each != NULL; each = each->next)
            if (entryMatches(each, match)) {
                /* The first match of a list is its oldest. */
                if (best == NULL || each->sequence < best->sequence)
                    best = each;
                break;
            }
    return best;
}

/* Takes out the waiting notifications that match, except `keep`. The lock is held. */
static void removeMatchesLocked(NSNotificationQueue *queue, const struct Match *match,
                                const QueueEntry *keep, QueueEntry **doomed)
{
    for (QueueSchedule *schedule = queue->_schedules; schedule != NULL; schedule = schedule->next)
        for (int style = 0; style < StyleCount; style++) {
            QueueEntry *next;

            for (QueueEntry *each = schedule->lists[style].first; each != NULL; each = next) {
                next = each->next;
                if (each == keep || !entryMatches(each, match))
                    continue;
                unlinkEntryLocked(&schedule->lists[style], each);
                releaseEntryLocked(each, doomed);
            }
        }
}

/* Puts the entry at the end of its list, unless coalescing drops it. The lock is held. */
static BOOL enqueueLocked(NSNotificationQueue *queue, QueueSchedule *schedule, int style,
                          QueueEntry *entry, const struct Match *match, QueueEntry **doomed)
{
    if (match->mask != 0) {
        /* A notification posted soon replaces waiting idle matches; otherwise the oldest match
           stays where it is, and the new notification and the newer matches are dropped
           (measured: section queue-coalesce). */
        const QueueEntry *keep = firstMatchLocked(queue, match, StyleASAP);

        if (keep == NULL && style == StyleIdle)
            keep = firstMatchLocked(queue, match, StyleIdle);
        removeMatchesLocked(queue, match, keep, doomed);
        if (keep != NULL)
            return NO;
    }
    EntryList *const list = &schedule->lists[style];

    entry->sequence = queue->_nextSequence++;
    entry->previous = list->last;
    entry->next = NULL;
    if (list->last != NULL)
        list->last->next = entry;
    else
        list->first = entry;
    list->last = entry;
    entry->linked = YES;
    return YES;
}

- (void)enqueueNotification:(NSNotification *)notification postingStyle:(NSPostingStyle)postingStyle
{
    [self enqueueNotification:notification
                 postingStyle:postingStyle
                 coalesceMask:(NSNotificationCoalescingOnName | NSNotificationCoalescingOnSender)
                     forModes:nil];
}

- (void)enqueueNotification:(NSNotification *)notification
               postingStyle:(NSPostingStyle)postingStyle
               coalesceMask:(NSNotificationCoalescing)coalesceMask
                   forModes:(NSArray<NSString *> *)modes
{
    /* The reason is the one macOS gives (measured, R66: queue-style/nil-notification). */
    if (notification == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[__NSArrayM insertObject:atIndex:]: object cannot be nil");
    /* Styles that are none of the three are accepted and never posted (measured). */
    if (postingStyle != NSPostNow && postingStyle != NSPostASAP && postingStyle != NSPostWhenIdle)
        return;

    struct Match match = {NULL, [notification object], knownCoalescingMask(coalesceMask)};
    NSString *const name = [notification name];
    QueueEntry *doomed = NULL;

    /* Also without a mask: a waiting notification is matched by the mask of a later one and
       of a dequeue, whatever its own was (measured, R66: queue-coalesce/later-mask-decides). */
    if (name != nil && (match.mask != 0 || postingStyle != NSPostNow))
        match.name = _NSCreateCFString(name);
    if (postingStyle == NSPostNow) {
        /* Posting now first takes out the waiting matches. */
        if (match.mask != 0) {
            pthread_mutex_lock(&_lock);
            removeMatchesLocked(self, &match, NULL, &doomed);
            pthread_mutex_unlock(&_lock);
            freeEntries(doomed);
        }
        if (match.name != NULL)
            CFRelease(match.name);
        [_center postNotification:notification];
        return;
    }

    int const style = (postingStyle == NSPostWhenIdle) ? StyleIdle : StyleASAP;
    ThreadState *state = NULL;
    QueueEntry *entry = NULL;
    QueueSchedule *schedule = NULL;
    BOOL queued = NO;
    /* Once in the list the entry can be taken out and freed by another thread. */
    CFArrayRef observed = NULL;

    @try {
        state = currentThreadState(YES);
        /* The run loop of a thread that is ending will not run again. */
        if (state->exiting)
            return;
        entry = calloc(1, sizeof(*entry));
        if (entry == NULL)
            _NSRaise(NSMallocException,
                     @"*** -[NSNotificationQueue enqueueNotification:]: no memory");
        entry->references = 1;
        entry->modes = createModeArray(modes, &entry->common);
        if (entry->modes != NULL)
            observed = CFRetain(entry->modes);
        entry->notification = [notification retain];
        entry->object = match.object;
        /* The entry takes the name over. */
        entry->name = match.name;
        match.name = NULL;

        schedule = findSchedule(state, self);
        if (schedule == NULL) {
            schedule = calloc(1, sizeof(*schedule));
            if (schedule == NULL)
                _NSRaise(NSMallocException,
                         @"*** -[NSNotificationQueue enqueueNotification:]: no memory");
            schedule->queue = self;
            schedule->runLoop = (CFRunLoopRef)CFRetain(CFRunLoopGetCurrent());
            schedule->threadNext = state->schedules;
            state->schedules = schedule;
            pthread_mutex_lock(&_lock);
            schedule->next = _schedules;
            _schedules = schedule;
            pthread_mutex_unlock(&_lock);
        }

        struct Match const compared = {entry->name, entry->object, match.mask};

        pthread_mutex_lock(&_lock);
        queued = enqueueLocked(self, schedule, style, entry, &compared, &doomed);
        pthread_mutex_unlock(&_lock);
        freeEntries(doomed);
        doomed = NULL;
        if (queued)
            addObservers(self, schedule, style, observed);
    }
    @catch (id exception) {
        /* Without its observer the notification would wait for ever. */
        if (queued) {
            pthread_mutex_lock(&_lock);
            if (entry->linked)
                unlinkEntryLocked(&schedule->lists[style], entry);
            else
                entry = NULL; /* taken out meanwhile by another thread, which frees it */
            pthread_mutex_unlock(&_lock);
            queued = NO;
        }
        @throw;
    }
    @finally {
        if (match.name != NULL)
            CFRelease(match.name);
        if (observed != NULL)
            CFRelease(observed);
        if (!queued && entry != NULL)
            freeEntry(entry);
        /* A schedule without observers holds nothing and nothing holds it. One that is
           posting is taken down by its callout. */
        if (schedule != NULL && !scheduleHasObservers(schedule))
            (void)takeDownSchedule(state, schedule, NO);
    }
}

- (void)dequeueNotificationsMatching:(NSNotification *)notification
                        coalesceMask:(NSUInteger)coalesceMask
{
    struct Match match = {NULL, nil, knownCoalescingMask(coalesceMask)};
    QueueEntry *doomed = NULL;

    if (match.mask == 0 || notification == nil)
        return;
    NSString *const name = [notification name];

    match.object = [notification object];
    if (name != nil)
        match.name = _NSCreateCFString(name);
    pthread_mutex_lock(&_lock);
    removeMatchesLocked(self, &match, NULL, &doomed);
    pthread_mutex_unlock(&_lock);
    if (match.name != NULL)
        CFRelease(match.name);
    freeEntries(doomed);
}

@end
