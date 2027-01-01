/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSNotificationCenter on the table of NotificationTable.h.
 *
 *   add     O(1) expected
 *   remove  O(r), r the registrations of that observer, whatever else is registered
 *   post    O(m), m the registrations for (name, object), (name, any), (any, object) and
 *           (any, any); one lock and unlock when every observer is alive
 *
 * The lock covers the table and nothing else. No observer, block, -dealloc, -isEqual: or -hash
 * of the program runs with it held: names are turned into strings of our own before the lock
 * is taken, weak observers are loaded after it is dropped, and a record that leaves the table
 * is given up after the unlock. So the lock is a plain one and no path can leave it held.
 *
 * An observer by selector is held weakly (zeroing). A post takes, at its start, the matching
 * records and a strong reference to each of their observers; it then calls, in registration
 * order, those that have not been removed in the meantime. A record whose observer has gone is
 * unlinked by the post that finds it, and by a sweep of the whole table each time the table
 * has doubled, so dead records of names that are never posted do not pile up.
 */

#include "FoundationPrivate.h"
#include "NotificationTable.h"

#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>

/* What addObserverForName:object:queue:usingBlock: returns, under the name it has on
   macOS 26.3 (measured: Tests/probes/results, foundation/notifications,
   order/blocks-and-selectors). It is only an identity: the block is in the center's record. */
__attribute__((visibility("hidden")))
@interface __NSObserver : NSObject
@end

@implementation __NSObserver
@end

/* One registration. Either `block` is set, or the observer is in `observer`. */
typedef struct ObserverRecord {
    NotificationRecord core;
    /* A weak slot of the runtime, or the plain pointer when `unsafe`. */
    id observer;
    SEL selector;
    id block;
    __NSObserver *token;
    /* A block registration keeps its center alive, as macOS does (measured:
       lifetime/center-freed against lifetime/center-freed-selector). */
    NSNotificationCenter *center;
    /* The observer could not be referenced weakly: it is deallocating, or its class manages
       its own reference count. The release notes of OS X 10.11 say such an observer is kept
       as a plain pointer, so it must be removed before it goes, as before 10.11. */
    BOOL unsafe;
} ObserverRecord;

static ObserverRecord *createRecord(void)
{
    ObserverRecord *const record = calloc(1, sizeof(*record));

    if (record == NULL)
        _NSRaise(NSMallocException, @"*** -[NSNotificationCenter addObserver]: no memory");
    NotificationRecordInit(&record->core);
    return record;
}

/* Gives back one reference. The last one releases the block and what it captured, so this is
   never called with the lock held. */
static void releaseRecord(NotificationRecord *core)
{
    if (!NotificationRecordRelease(core))
        return;
    ObserverRecord *const record = (ObserverRecord *)core;

    if (record->block == nil && !record->unsafe)
        objc_destroyWeak(&record->observer);
    [record->block release];
    [record->token release];
    [record->center release];
    free(record);
}

static void releaseRecordList(NotificationRecord *list)
{
    while (list != NULL) {
        NotificationRecord *const next = list->removedNext;

        releaseRecord(list);
        list = next;
    }
}

/* The observer with a reference for the caller, or nil when it has been deallocated. */
static id copyObserver(ObserverRecord *record)
{
    if (record->unsafe)
        return [record->observer retain];
    return objc_loadWeakRetained(&record->observer);
}

static bool namesEqual(const void *left, const void *right)
{
    return CFEqual((CFStringRef)left, (CFStringRef)right);
}

static const void *retainName(const void *name)
{
    return CFRetain((CFStringRef)name);
}

static void releaseName(const void *name)
{
    CFRelease((CFStringRef)name);
}

/* The name as a string of CoreFoundation's own that does not change, and its hash; NULL for
   nil. A name may be of a class of the program; its methods run here, before the lock. The
   caller releases the result. */
static CFStringRef copyNameKey(NSString *name, uintptr_t *hash)
{
    *hash = 0;
    if (name == nil)
        return NULL;
    CFStringRef const key = _NSCreateCFString(name);

    *hash = (uintptr_t)CFHash(key);
    return key;
}

@implementation NSNotificationCenter {
    NotificationTable _table;
    pthread_mutex_t _lock;
}

static NSNotificationCenter *defaultCenterInstance;
static pthread_once_t defaultCenterOnce = PTHREAD_ONCE_INIT;

static void createDefaultCenter(void)
{
    defaultCenterInstance = [[NSNotificationCenter alloc] init];
}

+ (NSNotificationCenter *)defaultCenter
{
    pthread_once(&defaultCenterOnce, createDefaultCenter);
    return defaultCenterInstance;
}

- (instancetype)init
{
    static const NotificationTableCallbacks callbacks = {namesEqual, retainName, releaseName};

    self = [super init];
    if (self != nil) {
        NotificationTableInit(&_table, &callbacks);
        pthread_mutex_init(&_lock, NULL);
    }
    return self;
}

- (void)dealloc
{
    /* Only selector registrations can be left: a block registration holds the center. */
    NotificationRecord *const left = NotificationTableRemoveAll(&_table);

    NotificationTableDestroy(&_table);
    pthread_mutex_destroy(&_lock);
    releaseRecordList(left);
    [super dealloc];
}

/* Unlinks the records whose observer has been deallocated. Every record is asked, so this is
   O(count); it runs when the table has doubled since the last time. */
static void sweepDeadObservers(NSNotificationCenter *center)
{
    NotificationSnapshot all;
    size_t dead = 0;

    NotificationSnapshotInit(&all);
    pthread_mutex_lock(&center->_lock);
    bool const copied = NotificationTableCopyAll(&center->_table, &all);
    pthread_mutex_unlock(&center->_lock);
    /* Without memory for the list the sweep waits for the next doubling. */
    if (!copied)
        return;
    for (size_t i = 0; i < all.count; i++) {
        ObserverRecord *const record = (ObserverRecord *)all.records[i];
        BOOL alive = record->block != nil || record->unsafe;

        if (!alive) {
            id const observer = copyObserver(record);

            alive = observer != nil;
            /* This may be the observer's last reference, and so its -dealloc. */
            [observer release];
        }
        if (alive)
            releaseRecord(&record->core);
        else
            all.records[dead++] = &record->core;
    }
    if (dead != 0) {
        pthread_mutex_lock(&center->_lock);
        for (size_t i = 0; i < dead; i++)
            /* Not the last reference: the list still has one. */
            if (NotificationTableUnlink(&center->_table, all.records[i]))
                (void)NotificationRecordRelease(all.records[i]);
        NotificationTableSwept(&center->_table);
        pthread_mutex_unlock(&center->_lock);
        for (size_t i = 0; i < dead; i++)
            releaseRecord(all.records[i]);
    }
    NotificationSnapshotFree(&all);
}

/* Puts the record in the table, or gives it up and raises. */
static void registerRecord(NSNotificationCenter *center, ObserverRecord *record, CFStringRef key,
                           uintptr_t hash, id object, id identity)
{
    pthread_mutex_lock(&center->_lock);
    bool const inserted =
        NotificationTableInsert(&center->_table, &record->core, key, hash, object, identity);
    bool const sweep = inserted && NotificationTableWantsSweep(&center->_table);
    /* Moves the threshold at once, so that two threads do not both sweep. */
    if (sweep)
        NotificationTableSwept(&center->_table);
    pthread_mutex_unlock(&center->_lock);
    if (key != NULL)
        CFRelease(key);
    if (!inserted) {
        releaseRecord(&record->core);
        _NSRaise(NSMallocException, @"*** -[NSNotificationCenter addObserver]: no memory");
    }
    if (sweep)
        sweepDeadObservers(center);
}

- (void)addObserver:(id)observer selector:(SEL)aSelector name:(NSString *)aName object:(id)anObject
{
    if (observer == nil)
        return;
    uintptr_t hash;
    CFStringRef const key = copyNameKey(aName, &hash);
    ObserverRecord *record;

    @try {
        record = createRecord();
    }
    @catch (NSException *exception) {
        if (key != NULL)
            CFRelease(key);
        @throw;
    }
    record->selector = aSelector;
    if (objc_initWeakOrNil(&record->observer, observer) == nil) {
        record->observer = observer;
        record->unsafe = YES;
    }
    registerRecord(self, record, key, hash, anObject, observer);
}

- (id<NSObject>)addObserverForName:(NSString *)name
                            object:(id)obj
                             queue:(NSOperationQueue *)queue
                        usingBlock:(void (^)(NSNotification *notification))block
{
    if (block == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[NSNotificationCenter addObserverForName:object:queue:usingBlock:]: Block "
                 @"cannot be nil");
    /* NSOperationQueue is not part of this Foundation yet, so nothing that is passed here can
       be one, and there is nothing to run the block on. Calling the block on the posting
       thread instead would break the one promise a queue makes. What a queue has to do when
       the class exists is measured (Tests/probes/results, foundation/notifications, section
       "queue"): the post waits until the block has run on the queue, and calls it directly
       when it is already running on that queue. */
    if (queue != nil)
        _NSRaise(NSGenericException,
                 @"*** -[NSNotificationCenter addObserverForName:object:queue:usingBlock:]: "
                 @"NSOperationQueue is not available; only a nil queue can be used");
    uintptr_t hash;
    CFStringRef const key = copyNameKey(name, &hash);
    ObserverRecord *record = NULL;
    __NSObserver *token = nil;

    @try {
        record = createRecord();
        record->block = [block copy];
        token = [[__NSObserver alloc] init];
        if (record->block == nil || token == nil)
            _NSRaise(NSMallocException,
                     @"*** -[NSNotificationCenter addObserverForName:object:queue:usingBlock:]: "
                     @"no memory");
    }
    @catch (NSException *exception) {
        if (key != NULL)
            CFRelease(key);
        [token release];
        if (record != NULL)
            releaseRecord(&record->core);
        @throw;
    }
    record->token = token;
    record->center = [self retain];
    /* The caller's reference is taken before another thread can see the registration. */
    [[token retain] autorelease];
    registerRecord(self, record, key, hash, obj, token);
    return token;
}

static void removeRegistrations(NSNotificationCenter *center, id observer, NSString *name,
                                id object)
{
    if (observer == nil)
        return;
    uintptr_t hash;
    CFStringRef const key = copyNameKey(name, &hash);

    /* The observer is only compared as a pointer, so this works from its -dealloc, where a
       weak reference to it already reads as nil. */
    pthread_mutex_lock(&center->_lock);
    NotificationRecord *const removed =
        NotificationTableRemove(&center->_table, observer, key, hash, object);
    pthread_mutex_unlock(&center->_lock);
    if (key != NULL)
        CFRelease(key);
    /* Last: this may release the center itself, through a block registration. */
    releaseRecordList(removed);
}

- (void)removeObserver:(id)observer
{
    removeRegistrations(self, observer, nil, nil);
}

/* A nil name removes whatever the name, a nil object whatever the object (documented, and
   measured: Tests/probes/results, foundation/notifications, section "remove"). */
- (void)removeObserver:(id)observer name:(NSString *)aName object:(id)anObject
{
    /* A block's token goes whole, whatever name and object are given with it (measured, R66:
       lifetime/token-removed-by-name, where a name the token never had removes it). */
    if (observer != nil && object_getClass(observer) == [__NSObserver class]) {
        removeRegistrations(self, observer, nil, nil);
        return;
    }
    removeRegistrations(self, observer, aName, anObject);
}

/* Posts `notification`, or, when it is nil, a notification made from the three parts once it
   is known that somebody listens. */
static void postToObservers(NSNotificationCenter *center, NSNotification *notification,
                            NSString *name, id object, NSDictionary *userInfo)
{
    uintptr_t hash;
    CFStringRef const key = copyNameKey(name, &hash);
    NotificationSnapshot snapshot;

    NotificationSnapshotInit(&snapshot);
    pthread_mutex_lock(&center->_lock);
    bool const matched = NotificationTableMatch(&center->_table, key, hash, object, &snapshot);
    pthread_mutex_unlock(&center->_lock);
    CFRelease(key);
    if (!matched)
        _NSRaise(NSMallocException, @"*** -[NSNotificationCenter postNotification:]: no memory");
    size_t const count = snapshot.count;

    if (count == 0)
        return;

    id inlineTargets[NotificationSnapshotInline];
    id *targets = inlineTargets;

    if (count > NotificationSnapshotInline)
        targets = calloc(count, sizeof(*targets));
    if (targets == NULL) {
        for (size_t i = 0; i < count; i++)
            releaseRecord(snapshot.records[i]);
        NotificationSnapshotFree(&snapshot);
        _NSRaise(NSMallocException, @"*** -[NSNotificationCenter postNotification:]: no memory");
    }
    /* Every observer is held from here to the end of the post, also one that is released by an
       earlier observer of the same post (measured: lifetime/later-observer-freed-during-post
       and threads/free-waiting). */
    size_t dead = 0;

    for (size_t i = 0; i < count; i++) {
        ObserverRecord *const record = (ObserverRecord *)snapshot.records[i];

        targets[i] = nil;
        if (record->block != nil)
            continue;
        targets[i] = copyObserver(record);
        if (targets[i] == nil)
            dead++;
    }
    /* An observer may remove the last block registration, which holds the center. */
    [center retain];
    NSNotification *made = nil;

    @try {
        if (notification == nil) {
            made = [[NSNotification alloc] initWithName:name object:object userInfo:userInfo];
            notification = made;
        }
        for (size_t i = 0; i < count && notification != nil; i++) {
            ObserverRecord *const record = (ObserverRecord *)snapshot.records[i];

            /* Removed since the post began, by an earlier observer or by another thread. */
            if (NotificationRecordIsRemoved(&record->core))
                continue;
            if (record->block != nil)
                ((void (^)(NSNotification *))record->block)(notification);
            else if (targets[i] != nil && record->selector != NULL)
                ((void (*)(id, SEL, id))objc_msgSend)(targets[i], record->selector, notification);
        }
    }
    @finally {
        [made release];
        if (dead != 0) {
            pthread_mutex_lock(&center->_lock);
            for (size_t i = 0; i < count; i++) {
                ObserverRecord *const record = (ObserverRecord *)snapshot.records[i];

                /* Not the last reference: the snapshot still has one. */
                if (record->block == nil && targets[i] == nil &&
                    NotificationTableUnlink(&center->_table, &record->core))
                    (void)NotificationRecordRelease(&record->core);
            }
            pthread_mutex_unlock(&center->_lock);
        }
        for (size_t i = 0; i < count; i++) {
            [targets[i] release];
            releaseRecord(snapshot.records[i]);
        }
        if (targets != inlineTargets)
            free(targets);
        NotificationSnapshotFree(&snapshot);
        [center release];
    }
}

- (void)postNotification:(NSNotification *)notification
{
    if (notification == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[NSNotificationCenter postNotification:]: notification is nil");
    NSString *const name = [notification name];

    if (name == nil)
        return;
    postToObservers(self, notification, name, [notification object], nil);
}

- (void)postNotificationName:(NSString *)aName object:(id)anObject
{
    [self postNotificationName:aName object:anObject userInfo:nil];
}

- (void)postNotificationName:(NSString *)aName
                      object:(id)anObject
                    userInfo:(NSDictionary *)aUserInfo
{
    if (aName == nil)
        return;
    /* Open question (probe "post-name-funnel"): whether macOS sends -postNotification: to
       self here. Until that is measured a subclass keeps getting it, as it always did in this
       Foundation; the center itself does not make a notification nobody will receive. */
    if (object_getClass(self) != [NSNotificationCenter class]) {
        NSNotification *const notification = [[NSNotification alloc] initWithName:aName
                                                                           object:anObject
                                                                         userInfo:aUserInfo];

        @try {
            if (notification != nil)
                [self postNotification:notification];
        }
        @finally {
            [notification release];
        }
        return;
    }
    postToObservers(self, nil, aName, anObject, aUserInfo);
}

- (NSString *)description
{
    /* The form it has on macOS, where the center is a CoreFoundation object and the second
       address its allocator (measured, R66: center/description-empty). */
    return [NSString stringWithFormat:@"<CFNotificationCenter %p [%p]>", self,
                                      (void *)kCFAllocatorSystemDefault];
}

- (NSString *)debugDescription
{
    return [NSString stringWithFormat:@"<NSNotificationCenter:%p>\n", self];
}

@end
