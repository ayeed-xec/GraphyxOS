/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSNOTIFICATION_H
#define FOUNDATION_NSNOTIFICATION_H

#include <Foundation/NSObjCRuntime.h>
#include <Foundation/NSObject.h>

NS_ASSUME_NONNULL_BEGIN

@class NSString, NSDictionary, NSArray;

typedef NSString *NSNotificationName NS_TYPED_EXTENSIBLE_ENUM;

/* A message sent through an NSNotificationCenter. The class is abstract: instances are
   NSConcreteNotification, or a subclass that answers name, object and userInfo itself. */
@interface NSNotification : NSObject <NSCopying>
@property(readonly, copy) NSNotificationName name;
@property(readonly, retain) id object;
@property(readonly, copy, nullable) NSDictionary *userInfo;
+ (instancetype)notificationWithName:(NSNotificationName)aName object:(nullable id)anObject;
+ (instancetype)notificationWithName:(NSNotificationName)aName
                              object:(nullable id)anObject
                            userInfo:(nullable NSDictionary *)aUserInfo;
- (instancetype)initWithName:(NSNotificationName)name
                      object:(nullable id)object
                    userInfo:(nullable NSDictionary *)userInfo NS_DESIGNATED_INITIALIZER;
- (instancetype)init;
@end

@class NSOperationQueue;

/* Posts notifications to observers registered by selector or by block. Thread safe: callbacks
   run without the center's lock held, and an observer may be added or removed from a callback. */
@interface NSNotificationCenter : NSObject
@property(class, readonly, strong) NSNotificationCenter *defaultCenter;
- (void)addObserver:(id)observer
           selector:(SEL)aSelector
               name:(nullable NSNotificationName)aName
             object:(nullable id)anObject;
- (id<NSObject>)addObserverForName:(nullable NSNotificationName)name
                            object:(nullable id)obj
                             queue:(nullable NSOperationQueue *)queue
                        usingBlock:(void (^)(NSNotification *notification))block;
- (void)postNotification:(NSNotification *)notification;
- (void)postNotificationName:(NSNotificationName)aName object:(nullable id)anObject;
- (void)postNotificationName:(NSNotificationName)aName
                      object:(nullable id)anObject
                    userInfo:(nullable NSDictionary *)aUserInfo;
- (void)removeObserver:(id)observer;
- (void)removeObserver:(id)observer
                  name:(nullable NSNotificationName)aName
                object:(nullable id)anObject;
@end

typedef NS_ENUM(NSUInteger, NSPostingStyle) { NSPostWhenIdle = 1, NSPostASAP = 2, NSPostNow = 3 };

typedef NS_OPTIONS(NSUInteger, NSNotificationCoalescing) {
    NSNotificationCoalescingOnName = 1,
    NSNotificationCoalescingOnSender = 2
};

/* Posts queued notifications from the run loop of the thread that enqueued each one: NSPostASAP
   before that run loop waits in its next pass, NSPostWhenIdle only as it is about to wait, and
   NSPostNow at once. Coalescing drops a new notification that matches a waiting one (by name,
   by sender, or by both) and drops waiting duplicates newer than the oldest match. */
@interface NSNotificationQueue : NSObject
+ (NSNotificationQueue *)defaultQueue;
- (instancetype)initWithNotificationCenter:(nullable NSNotificationCenter *)notificationCenter
    NS_DESIGNATED_INITIALIZER;
- (instancetype)init;
- (void)enqueueNotification:(NSNotification *)notification
               postingStyle:(NSPostingStyle)postingStyle;
- (void)enqueueNotification:(NSNotification *)notification
               postingStyle:(NSPostingStyle)postingStyle
               coalesceMask:(NSNotificationCoalescing)coalesceMask
                   forModes:(nullable NSArray<NSString *> *)modes;
- (void)dequeueNotificationsMatching:(NSNotification *)notification
                        coalesceMask:(NSUInteger)coalesceMask;
@end

NS_ASSUME_NONNULL_END

#endif
