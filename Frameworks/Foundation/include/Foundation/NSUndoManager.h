/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSUNDOMANAGER_H
#define FOUNDATION_NSUNDOMANAGER_H

#include <Foundation/NSArray.h>
#include <Foundation/NSNotification.h>
#include <Foundation/NSObjCRuntime.h>
#include <Foundation/NSObject.h>

#ifndef NS_REFINED_FOR_SWIFT
#define NS_REFINED_FOR_SWIFT
#endif

NS_ASSUME_NONNULL_BEGIN

@class NSString;

/* The name of a run loop mode. It is declared here until the header of the run loop has it; a
   second declaration of the same type is allowed. */
typedef NSString *NSRunLoopMode NS_EXTENSIBLE_STRING_ENUM;

/* The key of a value a program attaches to an undo group. */
typedef NSString *NSUndoManagerUserInfoKey NS_TYPED_EXTENSIBLE_ENUM;

/* The order in which the run loop closes the group that groupsByEvent opened. */
static const NSUInteger NSUndoCloseGroupingRunLoopOrdering = 350000;

/* In the userInfo of NSUndoManagerDidCloseUndoGroupNotification: an NSNumber that is YES when
   the closed group is discardable. */
FOUNDATION_EXPORT NSString *const NSUndoManagerGroupIsDiscardableKey API_AVAILABLE(macos(10.7));

/* Records how to revert changes, in groups that are undone and redone as one. An action that is
   registered while a group is undone goes to the redo stack, and the other way round. The
   manager belongs to the thread that uses it: it has no lock, and with groupsByEvent it closes
   its group from the run loop of the thread that registered the first action. */
API_AVAILABLE(macos(10.0))
@interface NSUndoManager : NSObject

- (void)beginUndoGrouping;
- (void)endUndoGrouping;
@property(readonly) NSInteger groupingLevel;

- (void)disableUndoRegistration;
- (void)enableUndoRegistration;
@property(readonly, getter=isUndoRegistrationEnabled) BOOL undoRegistrationEnabled;

@property BOOL groupsByEvent;
@property NSUInteger levelsOfUndo;
@property(copy) NSArray<NSRunLoopMode> *runLoopModes;

- (void)undo;
- (void)redo;
- (void)undoNestedGroup;

@property(readonly) BOOL canUndo;
@property(readonly) BOOL canRedo;
@property(readonly) NSUInteger undoCount API_AVAILABLE(macos(15.0));
@property(readonly) NSUInteger redoCount API_AVAILABLE(macos(15.0));
@property(readonly, getter=isUndoing) BOOL undoing;
@property(readonly, getter=isRedoing) BOOL redoing;

- (void)removeAllActions;
- (void)removeAllActionsWithTarget:(id)target;

/* The target is not retained; the object is. */
- (void)registerUndoWithTarget:(id)target selector:(SEL)selector object:(nullable id)anObject;
/* The next message to the result is recorded, with its arguments retained, as the action. */
- (id)prepareWithInvocationTarget:(id)target;
/* The target is not retained; the handler is copied. */
- (void)registerUndoWithTarget:(id)target
                       handler:(void (^)(id target))undoHandler
    API_AVAILABLE(macos(10.11))NS_REFINED_FOR_SWIFT;

- (void)setActionIsDiscardable:(BOOL)discardable API_AVAILABLE(macos(10.7));
@property(readonly) BOOL undoActionIsDiscardable API_AVAILABLE(macos(10.7));
@property(readonly) BOOL redoActionIsDiscardable API_AVAILABLE(macos(10.7));

@property(readonly, copy) NSString *undoActionName;
@property(readonly, copy) NSString *redoActionName;
- (void)setActionName:(NSString *)actionName;

@property(readonly, copy) NSString *undoMenuItemTitle;
@property(readonly, copy) NSString *redoMenuItemTitle;
- (NSString *)undoMenuTitleForUndoActionName:(NSString *)actionName;
- (NSString *)redoMenuTitleForUndoActionName:(NSString *)actionName;

- (void)setActionUserInfoValue:(nullable id)info
                        forKey:(NSUndoManagerUserInfoKey)key API_AVAILABLE(macos(15.0));
- (nullable id)undoActionUserInfoValueForKey:(NSUndoManagerUserInfoKey)key
    API_AVAILABLE(macos(15.0));
- (nullable id)redoActionUserInfoValueForKey:(NSUndoManagerUserInfoKey)key
    API_AVAILABLE(macos(15.0));

@end

FOUNDATION_EXPORT NSNotificationName const
    NSUndoManagerCheckpointNotification API_AVAILABLE(macos(10.0));
FOUNDATION_EXPORT NSNotificationName const
    NSUndoManagerWillUndoChangeNotification API_AVAILABLE(macos(10.0));
FOUNDATION_EXPORT NSNotificationName const
    NSUndoManagerWillRedoChangeNotification API_AVAILABLE(macos(10.0));
FOUNDATION_EXPORT NSNotificationName const
    NSUndoManagerDidUndoChangeNotification API_AVAILABLE(macos(10.0));
FOUNDATION_EXPORT NSNotificationName const
    NSUndoManagerDidRedoChangeNotification API_AVAILABLE(macos(10.0));
FOUNDATION_EXPORT NSNotificationName const
    NSUndoManagerDidOpenUndoGroupNotification API_AVAILABLE(macos(10.0));
FOUNDATION_EXPORT NSNotificationName const
    NSUndoManagerWillCloseUndoGroupNotification API_AVAILABLE(macos(10.0));
FOUNDATION_EXPORT NSNotificationName const
    NSUndoManagerDidCloseUndoGroupNotification API_AVAILABLE(macos(10.7));

NS_ASSUME_NONNULL_END

#endif /* FOUNDATION_NSUNDOMANAGER_H */
