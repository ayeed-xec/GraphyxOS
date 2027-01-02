// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Functions from numbers to numbers that a program gives for a shading.

#include <float.h>
#include <string.h>

#include "objects.h"

struct CGFunction {
    CFRuntimeBase base;
    void *info;
    CGFunctionCallbacks callbacks;
    size_t inputs, outputs;
    bool has_domain, has_range;
    CGFloat limits[]; // the domain's pairs and then the range's
};

static void function_finalize(CFTypeRef cf)
{
    const struct CGFunction *function = cf;

    if (function->callbacks.releaseInfo != NULL)
        function->callbacks.releaseInfo(function->info);
}

static const CFRuntimeClass function_class = {
    .className = "CGFunction",
    .finalize = function_finalize,
};

static CFTypeID function_type;
static pthread_once_t function_once = PTHREAD_ONCE_INIT;

static void function_register(void)
{
    function_type = _CFRuntimeRegisterClass(&function_class);
}

CFTypeID CGFunctionGetTypeID(void)
{
    pthread_once(&function_once, function_register);
    return function_type;
}

CGFunctionRef CGFunctionRetain(CGFunctionRef function)
{
    if (function != NULL)
        CFRetain(function);
    return function;
}

void CGFunctionRelease(CGFunctionRef function)
{
    if (function != NULL)
        CFRelease(function);
}

// When this fails the caller still owns `info`: releaseInfo is not called.
CGFunctionRef CGFunctionCreate(void *info, size_t domainDimension, const CGFloat *domain,
                               size_t rangeDimension, const CGFloat *range,
                               const CGFunctionCallbacks *callbacks)
{
    const size_t most = SIZE_MAX / (8 * sizeof(CGFloat));
    CGFunctionRef function;

    if (callbacks == NULL || callbacks->version != 0 || callbacks->evaluate == NULL ||
        domainDimension == 0 || rangeDimension == 0 || domainDimension > most ||
        rangeDimension > most)
        return NULL;
    function =
        object_create(CGFunctionGetTypeID(),
                      sizeof(*function) + 2 * (domainDimension + rangeDimension) * sizeof(CGFloat));
    if (function == NULL)
        return NULL;
    function->info = info;
    function->callbacks = *callbacks;
    function->inputs = domainDimension;
    function->outputs = rangeDimension;
    function->has_domain = domain != NULL;
    function->has_range = range != NULL;
    if (domain != NULL)
        memcpy(function->limits, domain, 2 * domainDimension * sizeof(CGFloat));
    if (range != NULL)
        memcpy(function->limits + 2 * domainDimension, range, 2 * rangeDimension * sizeof(CGFloat));
    return function;
}

bool function_maps(CGFunctionRef function, size_t inputs, size_t outputs)
{
    return function->inputs == inputs && function->outputs == outputs;
}

// What is not a number becomes the smallest value.
static CGFloat limit_to(CGFloat value, const CGFloat pair[2])
{
    return value > pair[0] ? value < pair[1] ? value : pair[1] : pair[0];
}

size_t function_outputs(CGFunctionRef function)
{
    return function->outputs;
}

void function_evaluate(CGFunctionRef function, CGFloat place, CGFloat *out)
{
    CGFloat in = place;

    memset(out, 0, function->outputs * sizeof(CGFloat));
    if (function->has_domain)
        in = limit_to(
            (float)(function->limits[0] + place * (function->limits[1] - function->limits[0])),
            function->limits);
    function->callbacks.evaluate(function->info, &in, out);
    if (function->has_range)
        for (size_t i = 0; i < function->outputs; i++)
            out[i] = limit_to(out[i], function->limits + 2 * (function->inputs + i));
}
