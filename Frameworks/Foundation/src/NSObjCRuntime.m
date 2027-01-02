/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The names of selectors, classes and protocols as strings. */

#include "FoundationPrivate.h"

NSString *NSStringFromSelector(SEL aSelector)
{
    if (aSelector == NULL)
        return nil;
    return [NSString stringWithUTF8String:sel_getName(aSelector)];
}

SEL NSSelectorFromString(NSString *aSelectorName)
{
    const char *const name = [aSelectorName UTF8String];

    return name != NULL ? sel_registerName(name) : NULL;
}

NSString *NSStringFromClass(Class aClass)
{
    if (aClass == Nil)
        return nil;
    return [NSString stringWithUTF8String:class_getName(aClass)];
}

Class NSClassFromString(NSString *aClassName)
{
    const char *const name = [aClassName UTF8String];

    /* A name that no class has is not an error here, so the runtime is not asked to report it. */
    return name != NULL ? objc_lookUpClass(name) : Nil;
}

NSString *NSStringFromProtocol(Protocol *proto)
{
    if (proto == nil)
        return nil;
    return [NSString stringWithUTF8String:protocol_getName(proto)];
}

Protocol *NSProtocolFromString(NSString *namestr)
{
    const char *const name = [namestr UTF8String];

    return name != NULL ? objc_getProtocol(name) : nil;
}
