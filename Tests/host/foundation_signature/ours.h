/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef OURS_H
#define OURS_H

#import <Foundation/Foundation.h>
#include <objc/runtime.h>
#include <stdbool.h>
#include <stdint.h>

#define NSMethodSignature OurNSMethodSignature
#define NSInvocation OurNSInvocation
#define NSProxy OurNSProxy
#define NSProtocolChecker OurNSProtocolChecker
#define NSConcreteProtocolChecker OurNSConcreteProtocolChecker
#define FOUNDATION_PRIVATE_H 1
/* clang-format off */
#import "../../../Frameworks/Foundation/include/Foundation/NSMethodSignature.h"
#import "../../../Frameworks/Foundation/include/Foundation/NSInvocation.h"
#import "../../../Frameworks/Foundation/include/Foundation/NSProxy.h"
#import "../../../Frameworks/Foundation/include/Foundation/NSProtocolChecker.h"
/* clang-format on */

void _NSRaise(NSString *name, NSString *format, ...) __attribute__((noreturn));

/* The root-class helpers of objc/objc-internal.h, which the macOS SDK does not ship. */
typedef struct _malloc_zone_t *objc_zone_t;
id _objc_rootAlloc(Class cls);
id _objc_rootAllocWithZone(Class cls, objc_zone_t zone);
id _objc_rootRetain(id object);
void _objc_rootRelease(id object);
bool _objc_rootTryRetain(id object);
bool _objc_rootIsDeallocating(id object);
id _objc_rootAutorelease(id object);
uintptr_t _objc_rootRetainCount(id object);
void _objc_rootDealloc(id object);
objc_zone_t _objc_rootZone(id object);
uintptr_t _objc_rootHash(id object);

#endif
