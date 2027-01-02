/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef OURS_H
#define OURS_H

#import <Foundation/Foundation.h>
#include <objc/runtime.h>

#define NSNotification OurNSNotification
#define NSConcreteNotification OurNSConcreteNotification
#define NSNotificationCenter OurNSNotificationCenter
#define NSNotificationQueue OurNSNotificationQueue
#define NSPostingStyle OurNSPostingStyle
#define NSPostWhenIdle OurNSPostWhenIdle
#define NSPostASAP OurNSPostASAP
#define NSPostNow OurNSPostNow
#define NSNotificationCoalescing OurNSNotificationCoalescing
#define NSNotificationCoalescingOnName OurNSNotificationCoalescingOnName
#define NSNotificationCoalescingOnSender OurNSNotificationCoalescingOnSender
#define __NSObserver Our__NSObserver
#define FOUNDATION_PRIVATE_H 1
#import "../../../Frameworks/Foundation/include/Foundation/NSNotification.h"

void _NSRaise(NSString *name, NSString *format, ...) __attribute__((noreturn));

/* What FoundationPrivate.h gives the sources in the tree. */
#define _NSCreateCFString(string) CFStringCreateCopy(kCFAllocatorDefault, (CFStringRef)(string))
#if !__has_feature(objc_arc)
extern id objc_loadWeakRetained(id *location);
extern id objc_initWeakOrNil(id *location, id value);
extern void objc_destroyWeak(id *location);
#endif

#endif
