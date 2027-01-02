/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef OURS_H
#define OURS_H

#import <Foundation/Foundation.h>
#include <objc/runtime.h>

/* Everything NSUndoManager.h declares and NSUndoManager.m defines, under names that Apple's
   Foundation in the same process does not have. The notification names keep their texts. */
#define NSUndoManager OurNSUndoManager
#define NSUndoManagerProxy OurNSUndoManagerProxy
#define _NSUndoManagerEntry OurNSUndoManagerEntry
#define NSUndoManagerProxyDeallocation OurNSUndoManagerProxyDeallocation
#define NSRunLoopMode OurNSRunLoopMode
#define NSUndoManagerUserInfoKey OurNSUndoManagerUserInfoKey
#define NSUndoCloseGroupingRunLoopOrdering OurNSUndoCloseGroupingRunLoopOrdering
#define NSUndoManagerGroupIsDiscardableKey OurNSUndoManagerGroupIsDiscardableKey
#define NSUndoManagerCheckpointNotification OurNSUndoManagerCheckpointNotification
#define NSUndoManagerWillUndoChangeNotification OurNSUndoManagerWillUndoChangeNotification
#define NSUndoManagerWillRedoChangeNotification OurNSUndoManagerWillRedoChangeNotification
#define NSUndoManagerDidUndoChangeNotification OurNSUndoManagerDidUndoChangeNotification
#define NSUndoManagerDidRedoChangeNotification OurNSUndoManagerDidRedoChangeNotification
#define NSUndoManagerDidOpenUndoGroupNotification OurNSUndoManagerDidOpenUndoGroupNotification
#define NSUndoManagerWillCloseUndoGroupNotification OurNSUndoManagerWillCloseUndoGroupNotification
#define NSUndoManagerDidCloseUndoGroupNotification OurNSUndoManagerDidCloseUndoGroupNotification
#define FOUNDATION_PRIVATE_H 1
#import "../../../Frameworks/Foundation/include/Foundation/NSUndoManager.h"

void _NSRaise(NSString *name, NSString *format, ...) __attribute__((noreturn));

#endif
