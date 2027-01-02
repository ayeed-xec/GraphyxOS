// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Patterns: a cell that the program draws, and how it is repeated. tiles.c paints with them.

#include "objects.h"

static void pattern_finalize(CFTypeRef cf)
{
    const struct CGPattern *pattern = cf;

    if (pattern->callbacks.releaseInfo != NULL)
        pattern->callbacks.releaseInfo(pattern->info);
}

// As measured (coregraphics/types:description).
static CFStringRef pattern_describe(CFTypeRef cf)
{
    return CFStringCreateWithFormat(NULL, NULL, CFSTR("<CGPattern %p>"), cf);
}

static const CFRuntimeClass pattern_class = {
    .className = "CGPattern",
    .finalize = pattern_finalize,
    .copyDebugDesc = pattern_describe,
};

static CFTypeID pattern_type;
static pthread_once_t pattern_once = PTHREAD_ONCE_INIT;

static void pattern_register(void)
{
    pattern_type = _CFRuntimeRegisterClass(&pattern_class);
}

CFTypeID CGPatternGetTypeID(void)
{
    pthread_once(&pattern_once, pattern_register);
    return pattern_type;
}

CGPatternRef CGPatternRetain(CGPatternRef pattern)
{
    if (pattern != NULL)
        CFRetain(pattern);
    return pattern;
}

void CGPatternRelease(CGPatternRef pattern)
{
    if (pattern != NULL)
        CFRelease(pattern);
}

// A choice: not measured.
bool pattern_fits(const struct CGPattern *pattern, CGColorSpaceRef space)
{
    return pattern != NULL && space != NULL && space->is_pattern &&
           pattern->colored == (space->under == NULL);
}

// Steps, bounds and matrices of every kind are taken; one that cannot be painted paints nothing.
// Not measured: which of them macOS refuses here.
CGPatternRef CGPatternCreate(void *info, CGRect bounds, CGAffineTransform matrix, CGFloat xStep,
                             CGFloat yStep, CGPatternTiling tiling, bool isColored,
                             const CGPatternCallbacks *callbacks)
{
    struct CGPattern *pattern;

    if (callbacks == NULL || callbacks->version != 0) {
        REPORT_MISUSE("the callbacks are NULL or of an unknown version");
        return NULL;
    }
    pattern = object_create(CGPatternGetTypeID(), sizeof(*pattern));
    if (pattern == NULL)
        return NULL;
    pattern->info = info;
    pattern->bounds = CGRectStandardize(bounds);
    pattern->matrix = affine_from(matrix);
    pattern->x_step = xStep;
    pattern->y_step = yStep;
    pattern->tiling = tiling;
    pattern->colored = isColored;
    pattern->callbacks = *callbacks;
    return pattern;
}
