/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef OURS_H
#define OURS_H

#import <Foundation/Foundation.h>
#include <objc/runtime.h>

#define NSMethodSignature OurNSMethodSignature
#define NSInvocation OurNSInvocation
#define FOUNDATION_PRIVATE_H 1
/* clang-format off */
#import "../../../Frameworks/Foundation/include/Foundation/NSMethodSignature.h"
#import "../../../Frameworks/Foundation/include/Foundation/NSInvocation.h"
/* clang-format on */

void _NSRaise(NSString *name, NSString *format, ...) __attribute__((noreturn));

#endif
