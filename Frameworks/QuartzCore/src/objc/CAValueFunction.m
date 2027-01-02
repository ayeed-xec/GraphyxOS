/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "QuartzCorePrivate.h"

/* In the order of the core's functions, after CA_FUNCTION_NONE. */
static NSString *const *const names[] = {
    &kCAValueFunctionRotateX,    &kCAValueFunctionRotateY,    &kCAValueFunctionRotateZ,
    &kCAValueFunctionScale,      &kCAValueFunctionScaleX,     &kCAValueFunctionScaleY,
    &kCAValueFunctionScaleZ,     &kCAValueFunctionTranslate,  &kCAValueFunctionTranslateX,
    &kCAValueFunctionTranslateY, &kCAValueFunctionTranslateZ,
};

static enum ca_function function_named(NSString *name)
{
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if ([*names[i] isEqualToString:name])
            return (enum ca_function)(i + 1);
    }
    return CA_FUNCTION_NONE;
}

@implementation CAValueFunction

+ (instancetype)functionWithName:(CAValueFunctionName)name
{
    CAValueFunction *function;

    if (function_named(name) == CA_FUNCTION_NONE)
        return nil;
    function = [[[self alloc] init] autorelease];
    if (function != nil)
        function->_name = [name copy];
    return function;
}

- (void)dealloc
{
    [_name release];
    [super dealloc];
}

- (CAValueFunctionName)name
{
    return _name;
}

- (enum ca_function)function
{
    return function_named(_name);
}

@end
