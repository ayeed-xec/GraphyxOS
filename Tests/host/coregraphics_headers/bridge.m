// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What Objective-C needs of the headers: the type encodings, which hold the names of the structures
// (claim 10), and under ARC the bridging of the objects. Compiled and not run.

#include <CoreGraphics/CoreGraphics.h>

// run.sh looks for the texts in the compiler's output: a static assertion cannot compare them.
const char *const encodings[] = {
    @encode(CGVector),    @encode(CGRect),           @encode(CGAffineTransform),
    @encode(CGPathRef),   @encode(CGMutablePathRef), @encode(CGColorRef),
    @encode(CGBlendMode), @encode(CGBitmapInfo),
};

id bridged(CGPathRef path);
id bridged(CGPathRef path)
{
    CGMutablePathRef copy = CGPathCreateMutableCopy(path);
    CGPathCloseSubpath(copy);
    CGPathRelease(copy);
#if __has_feature(objc_arc)
    // The headers say that functions follow the naming rule, so a "Get" needs no __bridge.
    id known = (id)CGColorGetConstantColor(kCGColorBlack);
    id made = (__bridge_transfer id)CGColorCreateSRGB(0, 0, 0, 1);
    return known ? known : made;
#else
    return (id)CGColorGetConstantColor(kCGColorBlack);
#endif
}
