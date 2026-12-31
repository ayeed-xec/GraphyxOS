/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

id _NSCreateInstance(Class cls, SEL selector)
{
    id const object = class_createInstance(cls, 0);

    if (object == nil)
        _NSRaise(NSMallocException, @"*** +[%s %s]: no memory for the object", class_getName(cls),
                 sel_getName(selector));
    return object;
}
