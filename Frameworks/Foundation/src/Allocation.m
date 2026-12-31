/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

id _NSCreateInstance(Class class)
{
    id const object = class_createInstance(class, 0);

    if (object == nil)
        _NSRaise(NSMallocException, @"*** Out of memory for an object of the class %s",
                 class_getName(class));
    return object;
}
