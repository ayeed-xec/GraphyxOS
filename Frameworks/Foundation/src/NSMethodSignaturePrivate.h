/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSMETHODSIGNATUREPRIVATE_H
#define FOUNDATION_NSMETHODSIGNATUREPRIVATE_H

#include "MethodFrame.h"
#include <stdbool.h>

#include <stddef.h>

@class NSMethodSignature;

#pragma GCC visibility push(hidden)

/* What an argument or the return value is, for NSInvocation. The place is MethodFrame.h's. */
struct ns_sig_arg {
    struct frame_place place;
    size_t size;
    char code;
    bool object;
    bool block;
    bool cstring;
    /* An aggregate whose members are each in a vector register of their own (arm64). */
    bool members;
    bool unknown;
};

/* The layout of the return value and of argument `index` of `signature`. The pointers stay
   valid while the signature does. Index 0 is the target and 1 the selector. */
const struct ns_sig_arg *_NSMethodSignatureReturnInfo(NSMethodSignature *signature);
/* How many vector registers the arguments take, which a variadic function is told. */
unsigned _NSMethodSignatureVectorCount(NSMethodSignature *signature);
const struct ns_sig_arg *_NSMethodSignatureArgumentInfo(NSMethodSignature *signature,
                                                        unsigned long index);
#pragma GCC visibility pop

#endif /* FOUNDATION_NSMETHODSIGNATUREPRIVATE_H */
