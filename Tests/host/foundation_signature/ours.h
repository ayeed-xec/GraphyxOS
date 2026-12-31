/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef OURS_H
#define OURS_H

#import <Foundation/Foundation.h>
#include <objc/runtime.h>

#define NSMethodSignature OurNSMethodSignature
#define FOUNDATION_PRIVATE_H 1
#import "../../../Frameworks/Foundation/include/Foundation/NSMethodSignature.h"

void _NSRaise(NSString *name, NSString *format, ...) __attribute__((noreturn));

#endif
