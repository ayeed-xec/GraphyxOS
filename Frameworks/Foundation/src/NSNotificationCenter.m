/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>

/* One registration: an observer by selector (retained weakly, so a deallocated observer simply
   stops receiving) or a block token (retained strongly until removed). */
@interface NSNotificationObserverRecord : NSObject {
  @public
    id __weak _observer;
    id _token;
    SEL _selector;
    NSString *_name;
    id _object;
    BOOL _registered;
}
@end

@implementation NSNotificationObserverRecord
- (void)dealloc
{
    [_token release];
    [_name release];
    [super dealloc];
}
@end

/* The object returned by addObserverForName:object:queue:usingBlock:. The center retains the
   token; the token knows its center weakly, so a token held by the caller outlives the center
   and keeps its block until released. */
@interface NSNotificationBlockToken : NSObject {
  @public
    __weak NSNotificationCenter *_center;
    NSString *_name;
    id _object;
    id _block;
}
- (void)invalidate;
@end

@implementation NSNotificationBlockToken
- (void)invalidate
{
    id const block = _block;
    _block = nil;
    [block release];
}

- (void)dealloc
{
    NSNotificationCenter *const center = _center;
    if (center != nil)
        [center removeObserver:self];
    [self invalidate];
    [_name release];
    [super dealloc];
}
@end

@implementation NSNotificationCenter {
    NSMutableArray *_records; /* in registration order */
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
    self = [super init];
    if (self != nil) {
        _records = [[NSMutableArray alloc] init];
        pthread_mutexattr_t attributes;
        pthread_mutexattr_init(&attributes);
        pthread_mutexattr_settype(&attributes, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&_lock, &attributes);
        pthread_mutexattr_destroy(&attributes);
        if (_records == nil)
            _NSRaise(NSMallocException, @"*** -[NSNotificationCenter init]: no memory");
    }
    return self;
}

- (void)dealloc
{
    pthread_mutex_destroy(&_lock);
    [_records release];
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

static BOOL recordStillRegistered(NSMutableArray *records, NSNotificationObserverRecord *record)
{
    for (NSNotificationObserverRecord *each in records)
        if (each == record)
            return YES;
    return NO;
}

static void removeRecordLocked(NSMutableArray *records, NSNotificationObserverRecord *record)
{
    [record retain];
    [records removeObjectIdenticalTo:record];
    record->_registered = NO;
    if (record->_token != nil) {
        NSNotificationBlockToken *const token = record->_token;
        record->_token = nil;
        if ([records count] == 0)
            [token invalidate];
        else {
            BOOL stillHeld = NO;
            for (NSNotificationObserverRecord *each in records)
                if (each->_token == token)
                    stillHeld = YES;
            if (!stillHeld)
                [token invalidate];
        }
        [token release];
    }
    [record release];
}

- (void)addObserver:(id)observer selector:(SEL)aSelector name:(NSString *)aName object:(id)anObject
{
    if (observer == nil)
        return;
    NSNotificationObserverRecord *const record = [[NSNotificationObserverRecord alloc] init];
    record->_observer = observer;
    record->_selector = aSelector;
    record->_name = [aName copy];
    record->_object = anObject;
    record->_registered = YES;
    [self lock];
    [_records addObject:record];
    [self unlock];
    [record release];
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
    if (queue != nil)
        _NSRaise(NSGenericException,
                 @"*** -[NSNotificationCenter addObserverForName:object:queue:usingBlock:]: "
                 @"posting on an NSOperationQueue waits for F6");
    NSNotificationBlockToken *const token = [[NSNotificationBlockToken alloc] init];
    token->_center = self;
    token->_name = [name copy];
    token->_object = obj;
    token->_block = [block copy];
    NSNotificationObserverRecord *const record = [[NSNotificationObserverRecord alloc] init];
    record->_token = [token retain];
    record->_name = [token->_name copy];
    record->_object = token->_object;
    record->_registered = YES;
    [self lock];
    [_records addObject:record];
    [self unlock];
    [record release];
    return [token autorelease];
}

static BOOL recordMatches(NSNotificationObserverRecord *record, NSString *name, id object)
{
    if (record->_name != nil && [record->_name isEqual:name] == NO)
        return NO;
    if (record->_object != nil && record->_object != object)
        return NO;
    return YES;
}

static void removeMatchingLocked(NSMutableArray *records, id observer, NSString *name, id object,
                                 BOOL matchName, BOOL matchObject)
{
    NSMutableArray *const doomed = [[NSMutableArray alloc] init];
    for (NSNotificationObserverRecord *record in records) {
        BOOL matches = NO;
        if (record->_token != nil)
            matches = record->_token == observer;
        else {
            id const held = record->_observer;
            if (held == (id)observer)
                matches = YES;
        }
        if (!matches)
            continue;
        if (matchName && ((name == nil && record->_name != nil) ||
                          (name != nil && [record->_name isEqual:name] == NO)))
            continue;
        if (matchObject && record->_object != object)
            continue;
        [doomed addObject:record];
    }
    for (NSNotificationObserverRecord *record in doomed) {
        if (record->_observer != nil)
            record->_observer = nil;
        removeRecordLocked(records, record);
    }
    [doomed release];
}

- (void)removeObserver:(id)observer
{
    if (observer == nil)
        return;
    [self lock];
    removeMatchingLocked(_records, observer, nil, nil, NO, NO);
    [self unlock];
}

- (void)removeObserver:(id)observer name:(NSString *)aName object:(id)anObject
{
    if (observer == nil)
        return;
    [self lock];
    removeMatchingLocked(_records, observer, aName, anObject, YES, YES);
    [self unlock];
}

- (void)postNotification:(NSNotification *)notification
{
    if (notification == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[NSNotificationCenter postNotification:]: notification is nil");
    NSString *const name = [notification name];
    if (name == nil)
        return;
    id const object = [notification object];

    [self lock];
    NSMutableArray *const snapshot = [[NSMutableArray alloc] init];
    for (NSNotificationObserverRecord *record in _records)
        if (recordMatches(record, name, object))
            [snapshot addObject:record];
    [self unlock];

    @try {
        for (NSUInteger i = 0; i < [snapshot count]; i++) {
            NSNotificationObserverRecord *const record = [snapshot objectAtIndex:i];
            id target = nil;
            id block = nil;
            SEL selector = NULL;
            [self lock];
            if (record->_registered) {
                if (record->_token != nil) {
                    NSNotificationBlockToken *const token = [record->_token retain];
                    block = [token->_block retain];
                    [token release];
                }
                else {
                    id const held = record->_observer;
                    target = [held retain];
                    selector = record->_selector;
                    if (target == nil)
                        removeRecordLocked(_records, record);
                }
            }
            [self unlock];
            @try {
                if (block != nil) {
                    ((void (^)(NSNotification *))block)(notification);
                }
                else if (target != nil && selector != NULL) {
                    ((void (*)(id, SEL, id))objc_msgSend)(target, selector, notification);
                }
            }
            @finally {
                [target release];
                [block release];
            }
        }
    }
    @finally {
        [snapshot release];
    }
}

- (void)postNotificationName:(NSString *)aName object:(id)anObject
{
    [self postNotificationName:aName object:anObject userInfo:nil];
}

- (void)postNotificationName:(NSString *)aName
                      object:(id)anObject
                    userInfo:(NSDictionary *)aUserInfo
{
    NSNotification *const notification = [NSNotification notificationWithName:aName
                                                                       object:anObject
                                                                     userInfo:aUserInfo];
    if (notification != nil)
        [self postNotification:notification];
}

- (NSString *)description
{
    return [NSString stringWithFormat:@"<NSNotificationCenter: %p>", self];
}

- (NSString *)debugDescription
{
    return [NSString stringWithFormat:@"<NSNotificationCenter:%p>\n", self];
}

@end
