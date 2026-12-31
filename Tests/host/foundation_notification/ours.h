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
#define FOUNDATION_PRIVATE_H 1
#import "../../../Frameworks/Foundation/include/Foundation/NSNotification.h"

void _NSRaise(NSString *name, NSString *format, ...) __attribute__((noreturn));

#endif
