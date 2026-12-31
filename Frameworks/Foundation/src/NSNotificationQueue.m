/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

#include <pthread.h>

/* One notification waiting in a queue: the modes it may be posted in as CFStrings, NULL when
   it was given no modes (the default mode only), and the order it entered the queue; the
   oldest match wins coalescing. */
@interface NSNotificationQueueEntry : NSObject {
  @public
    NSNotification *_notification;
    CFArrayRef _modes;
    unsigned long long _sequence;
}
@end

@implementation NSNotificationQueueEntry
- (void)dealloc
{
    [_notification release];
    if (_modes != NULL)
        CFRelease(_modes);
    [super dealloc];
}
@end

/* The two run loop observers a queue registers in one run loop, and the modes each of them is
   registered in. The run loop owns the observers while they are registered, and each observer
   owns the queue through its context. */
@interface NSNotificationQueueSchedule : NSObject {
  @public
    CFRunLoopRef _runLoop;
    CFRunLoopObserverRef _asapObserver;
    CFRunLoopObserverRef _idleObserver;
    CFMutableArrayRef _asapModes;
    CFMutableArrayRef _idleModes;
}
@end

@implementation NSNotificationQueueSchedule
- (void)dealloc
{
    if (_runLoop != NULL)
        CFRelease(_runLoop);
    if (_asapModes != NULL)
        CFRelease(_asapModes);
    if (_idleModes != NULL)
        CFRelease(_idleModes);
    [super dealloc];
}
@end

@interface NSNotificationQueue (QueuePrivate)
- (void)pumpWhenIdle:(BOOL)idle;
@end

static const void *QueueRetain(const void *info)
{
    return [(id)info retain];
}

static void QueueRelease(const void *info)
{
    [(id)info release];
}

static void ProbeCallout(CFRunLoopObserverRef observer, CFRunLoopActivity activity, void *info)
{
    (void)observer;
    (void)activity;
    (void)info;
}

static void QueueObserverCallout(CFRunLoopObserverRef observer, CFRunLoopActivity activity,
                                 void *info)
{
    (void)observer;
    NSNotificationQueue *const queue = (NSNotificationQueue *)info;
    /* The observer's release after this call may drop the last reference the queue has. */
    [queue retain];
    [queue pumpWhenIdle:(activity == kCFRunLoopBeforeWaiting)];
    [queue release];
}

/* Whether the running mode is one of the run loop's common modes: an observer added with
   kCFRunLoopCommonModes lands in every common mode, and only in those. */
static Boolean ModeIsCommon(CFRunLoopRef runLoop, CFStringRef mode)
{
    CFRunLoopObserverContext context = {0, NULL, NULL, NULL, NULL};
    CFRunLoopObserverRef const probe = CFRunLoopObserverCreate(
        kCFAllocatorDefault, kCFRunLoopBeforeSources, true, 0, ProbeCallout, &context);
    if (probe == NULL)
        return false;
    CFRunLoopAddObserver(runLoop, probe, kCFRunLoopCommonModes);
    Boolean const common = CFRunLoopContainsObserver(runLoop, probe, mode);
    CFRunLoopRemoveObserver(runLoop, probe, kCFRunLoopCommonModes);
    CFRelease(probe);
    return common;
}

static Boolean ModeArrayContains(CFArrayRef modes, CFStringRef mode)
{
    if (modes == NULL)
        return false;
    CFIndex const count = CFArrayGetCount(modes);
    for (CFIndex i = 0; i < count; i++)
        if (CFEqual(CFArrayGetValueAtIndex(modes, i), mode))
            return true;
    return false;
}

/* The modes of a notification as CFStrings, or NULL when it was given none (the default mode
   only). Modes that are not strings are skipped. The caller releases the result. */
static CFArrayRef CreateModeArray(NSArray *modes)
{
    CFIndex const count = (modes == nil) ? 0 : (CFIndex)[modes count];
    if (count == 0)
        return NULL;
    CFMutableArrayRef const result =
        CFArrayCreateMutable(kCFAllocatorDefault, count, &kCFTypeArrayCallBacks);
    if (result == NULL)
        return NULL;
    for (id each in modes) {
        if (![each isKindOfClass:[NSString class]])
            continue;
        CFStringRef const mode = CFStringCreateCopy(kCFAllocatorDefault, (CFStringRef)each);
        if (mode == NULL)
            continue;
        CFArrayAppendValue(result, mode);
        CFRelease(mode);
    }
    if (CFArrayGetCount(result) == 0) {
        CFRelease(result);
        return NULL;
    }
    return result;
}

static BOOL EntryAllowsMode(NSNotificationQueueEntry *entry, CFRunLoopRef runLoop,
                            CFStringRef current)
{
    if (current == NULL)
        return NO;
    if (entry->_modes == NULL)
        return CFEqual(current, kCFRunLoopDefaultMode);
    BOOL common = NO;
    CFIndex const count = CFArrayGetCount(entry->_modes);
    for (CFIndex i = 0; i < count; i++) {
        CFStringRef const mode = (CFStringRef)CFArrayGetValueAtIndex(entry->_modes, i);
        if (CFEqual(mode, current))
            return YES;
        if (CFEqual(mode, kCFRunLoopCommonModes))
            common = YES;
    }
    return common && ModeIsCommon(runLoop, current);
}

static unsigned KnownCoalescingMask(NSUInteger mask)
{
    return (unsigned)(mask & (NSNotificationCoalescingOnName | NSNotificationCoalescingOnSender));
}

static BOOL EntryMatchesNotification(NSNotificationQueueEntry *entry, NSNotification *notification,
                                     unsigned mask)
{
    if ((mask & NSNotificationCoalescingOnName) != 0 &&
        ![[entry->_notification name] isEqual:[notification name]])
        return NO;
    if ((mask & NSNotificationCoalescingOnSender) != 0 &&
        [entry->_notification object] != [notification object])
        return NO;
    return YES;
}

@implementation NSNotificationQueue {
    NSNotificationCenter *_center;
    NSMutableArray *_asapList;
    NSMutableArray *_idleList;
    NSMutableArray *_schedules;
    unsigned long long _nextSequence;
    pthread_mutex_t _lock;
}

static pthread_key_t defaultQueueKey;
static pthread_once_t defaultQueueOnce = PTHREAD_ONCE_INIT;

static void DestroyDefaultQueue(void *value)
{
    [(id)value release];
}

static void CreateDefaultQueueKey(void)
{
    pthread_key_create(&defaultQueueKey, DestroyDefaultQueue);
}

+ (NSNotificationQueue *)defaultQueue
{
    pthread_once(&defaultQueueOnce, CreateDefaultQueueKey);
    NSNotificationQueue *queue = (NSNotificationQueue *)pthread_getspecific(defaultQueueKey);
    if (queue == nil) {
        queue = [[self alloc] initWithNotificationCenter:[NSNotificationCenter defaultCenter]];
        pthread_setspecific(defaultQueueKey, queue);
    }
    return queue;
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
        _asapList = [[NSMutableArray alloc] init];
        _idleList = [[NSMutableArray alloc] init];
        _schedules = [[NSMutableArray alloc] init];
        pthread_mutexattr_t attributes;
        pthread_mutexattr_init(&attributes);
        pthread_mutexattr_settype(&attributes, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&_lock, &attributes);
        pthread_mutexattr_destroy(&attributes);
        if (_asapList == nil || _idleList == nil || _schedules == nil)
            _NSRaise(NSMallocException,
                     @"*** -[NSNotificationQueue initWithNotificationCenter:]: no memory");
    }
    return self;
}

- (void)dealloc
{
    /* A registered observer owns the queue, so none is registered here. */
    pthread_mutex_destroy(&_lock);
    [_center release];
    [_asapList release];
    [_idleList release];
    [_schedules release];
    [super dealloc];
}

- (void)lock
{
    pthread_mutex_lock(&_lock);
}

- (void)unlock
{
    pthread_mutex_unlock(&_lock);
}

/* The schedule of the run loop, made when the queue first has a notification for it. The lock
   is held. */
- (NSNotificationQueueSchedule *)scheduleLockedForRunLoop:(CFRunLoopRef)runLoop
{
    for (NSNotificationQueueSchedule *each in _schedules)
        if (each->_runLoop == runLoop)
            return each;
    NSNotificationQueueSchedule *const schedule = [[NSNotificationQueueSchedule alloc] init];
    if (schedule == nil)
        _NSRaise(NSMallocException, @"*** -[NSNotificationQueue enqueueNotification:]: no memory");
    schedule->_runLoop = (CFRunLoopRef)CFRetain(runLoop);
    [_schedules addObject:schedule];
    [schedule release];
    return schedule;
}

/* Registers the queue's observer for `idle` (or for posting soon) in the modes of the entry just
   added, on the run loop of the current thread. The lock is held. */
- (void)registerModes:(CFArrayRef)modes idle:(BOOL)idle
{
    CFRunLoopRef const runLoop = CFRunLoopGetCurrent();
    NSNotificationQueueSchedule *const schedule = [self scheduleLockedForRunLoop:runLoop];
    CFRunLoopObserverRef observer = idle ? schedule->_idleObserver : schedule->_asapObserver;
    CFMutableArrayRef *registered = idle ? &schedule->_idleModes : &schedule->_asapModes;
    BOOL created = NO;
    if (observer == NULL) {
        CFRunLoopActivity const activity = idle ? kCFRunLoopBeforeWaiting : kCFRunLoopBeforeSources;
        CFRunLoopObserverContext const context = {0, self, QueueRetain, QueueRelease, NULL};
        observer = CFRunLoopObserverCreate(kCFAllocatorDefault, activity, true, 0,
                                           QueueObserverCallout, &context);
        *registered = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
        if (observer == NULL || *registered == NULL) {
            if (observer != NULL)
                CFRelease(observer);
            if (*registered != NULL) {
                CFRelease(*registered);
                *registered = NULL;
            }
            _NSRaise(NSMallocException,
                     @"*** -[NSNotificationQueue enqueueNotification:]: no memory");
        }
        if (idle)
            schedule->_idleObserver = observer;
        else
            schedule->_asapObserver = observer;
        created = YES;
    }
    CFIndex const count = (modes == NULL) ? 1 : CFArrayGetCount(modes);
    for (CFIndex i = 0; i < count; i++) {
        CFStringRef const mode =
            (modes == NULL) ? kCFRunLoopDefaultMode : (CFStringRef)CFArrayGetValueAtIndex(modes, i);
        if (ModeArrayContains(*registered, mode))
            continue;
        CFRunLoopAddObserver(runLoop, observer, mode);
        CFArrayAppendValue(*registered, mode);
    }
    /* The run loop holds the observer now. */
    if (created)
        CFRelease(observer);
}

/* Removes the observers from their run loops; the run loop then releases them and they release
   the queue. The lock is held. */
- (void)unscheduleLocked
{
    for (NSNotificationQueueSchedule *schedule in _schedules) {
        if (schedule->_idleObserver != NULL) {
            CFIndex const count = CFArrayGetCount(schedule->_idleModes);
            for (CFIndex i = 0; i < count; i++)
                CFRunLoopRemoveObserver(
                    schedule->_runLoop, schedule->_idleObserver,
                    (CFStringRef)CFArrayGetValueAtIndex(schedule->_idleModes, i));
            schedule->_idleObserver = NULL;
            CFRelease(schedule->_idleModes);
            schedule->_idleModes = NULL;
        }
        if (schedule->_asapObserver != NULL) {
            CFIndex const count = CFArrayGetCount(schedule->_asapModes);
            for (CFIndex i = 0; i < count; i++)
                CFRunLoopRemoveObserver(
                    schedule->_runLoop, schedule->_asapObserver,
                    (CFStringRef)CFArrayGetValueAtIndex(schedule->_asapModes, i));
            schedule->_asapObserver = NULL;
            CFRelease(schedule->_asapModes);
            schedule->_asapModes = NULL;
        }
    }
    [_schedules removeAllObjects];
}

/* Posts the waiting notifications of one style that the running mode allows, in the order they
   entered the queue, until none is left. Notifications enqueued by an observer while one is
   posted are taken in the same pass. */
- (void)pumpWhenIdle:(BOOL)idle
{
    CFRunLoopRef const runLoop = CFRunLoopGetCurrent();
    CFStringRef const current = CFRunLoopCopyCurrentMode(runLoop);
    NSMutableArray *const list = idle ? _idleList : _asapList;
    for (;;) {
        NSNotificationQueueEntry *entry = nil;
        [self lock];
        NSUInteger const count = [list count];
        for (NSUInteger i = 0; i < count; i++) {
            NSNotificationQueueEntry *const each = [list objectAtIndex:i];
            if (EntryAllowsMode(each, runLoop, current)) {
                entry = [each retain];
                [list removeObjectAtIndex:i];
                break;
            }
        }
        if (entry == nil) {
            if ([_asapList count] == 0 && [_idleList count] == 0)
                [self unscheduleLocked];
            [self unlock];
            break;
        }
        [self unlock];
        if (_center != nil)
            [_center postNotification:entry->_notification];
        [entry release];
    }
    if (current != NULL)
        CFRelease(current);
}

/* The oldest waiting notification that matches, in `list`, or nil. The lock is held. */
- (NSNotificationQueueEntry *)firstMatchLocked:(NSNotification *)notification
                                          mask:(unsigned)mask
                                        inList:(NSMutableArray *)list
{
    NSNotificationQueueEntry *best = nil;
    for (NSNotificationQueueEntry *each in list)
        if (EntryMatchesNotification(each, notification, mask) &&
            (best == nil || each->_sequence < best->_sequence))
            best = each;
    return best;
}

/* Removes the waiting notifications that match, except `keep`. The lock is held. */
- (void)removeMatchesLocked:(NSNotification *)notification
                       mask:(unsigned)mask
                     except:(NSNotificationQueueEntry *)keep
{
    NSMutableArray *const lists[2] = {_asapList, _idleList};
    for (int l = 0; l < 2; l++) {
        NSMutableArray *const list = lists[l];
        NSUInteger const count = [list count];
        for (NSUInteger i = count; i > 0; i--) {
            NSNotificationQueueEntry *const each = [list objectAtIndex:i - 1];
            if (each != keep && EntryMatchesNotification(each, notification, mask))
                [list removeObjectAtIndex:i - 1];
        }
    }
}

- (void)enqueueLocked:(NSNotification *)notification
                modes:(CFArrayRef)modes
                 idle:(BOOL)idle
                 mask:(unsigned)mask
{
    if (mask != 0) {
        /* A notification posted soon replaces waiting idle matches; otherwise the oldest match
           stays, the new notification and the newer matches are dropped. */
        NSNotificationQueueEntry *keep = [self firstMatchLocked:notification
                                                           mask:mask
                                                         inList:_asapList];
        if (keep == nil && idle)
            keep = [self firstMatchLocked:notification mask:mask inList:_idleList];
        if (keep != nil) {
            [self removeMatchesLocked:notification mask:mask except:keep];
            return;
        }
        [self removeMatchesLocked:notification mask:mask except:nil];
    }
    NSNotificationQueueEntry *const entry = [[NSNotificationQueueEntry alloc] init];
    entry->_notification = [notification retain];
    entry->_modes = (modes != NULL) ? (CFArrayRef)CFRetain(modes) : NULL;
    entry->_sequence = _nextSequence++;
    [(idle ? _idleList : _asapList) addObject:entry];
    [entry release];
    [self registerModes:modes idle:idle];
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
    if (notification == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[NSNotificationQueue enqueueNotification:]: notification is nil");
    unsigned const mask = KnownCoalescingMask(coalesceMask);
    if (postingStyle == NSPostNow) {
        if (mask != 0) {
            [self lock];
            [self removeMatchesLocked:notification mask:mask except:nil];
            if ([_asapList count] == 0 && [_idleList count] == 0)
                [self unscheduleLocked];
            [self unlock];
        }
        if (_center != nil)
            [_center postNotification:notification];
        return;
    }
    if (postingStyle != NSPostASAP && postingStyle != NSPostWhenIdle)
        return;
    CFArrayRef const modeArray = CreateModeArray(modes);
    [self lock];
    @try {
        [self enqueueLocked:notification
                      modes:modeArray
                       idle:(postingStyle == NSPostWhenIdle)
                       mask:mask];
    }
    @catch (NSException *exception) {
        [self unlock];
        if (modeArray != NULL)
            CFRelease(modeArray);
        @throw;
    }
    [self unlock];
    if (modeArray != NULL)
        CFRelease(modeArray);
}

- (void)dequeueNotificationsMatching:(NSNotification *)notification
                        coalesceMask:(NSUInteger)coalesceMask
{
    unsigned const mask = KnownCoalescingMask(coalesceMask);
    if (mask == 0 || notification == nil)
        return;
    [self lock];
    [self removeMatchesLocked:notification mask:mask except:nil];
    if ([_asapList count] == 0 && [_idleList count] == 0)
        [self unscheduleLocked];
    [self unlock];
}

@end
