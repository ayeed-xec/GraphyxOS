// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Shared by the quartzcore probes: how a value of a layer or an animation is printed.
// Numbers are printed twice, as a decimal with 17 digits and as a hexadecimal double,
// so that a results file gives the bits.

#ifndef QUARTZCORE_QC_H
#define QUARTZCORE_QC_H

#include "../windowserver/ws.h"

static inline NSString *qc_number(double v)
{
    return [NSString stringWithFormat:@"%.17g(%a)", v, v];
}

static inline NSString *qc_transform(CATransform3D m)
{
    const CGFloat *v = &m.m11;
    NSMutableString *s = [NSMutableString stringWithString:@"["];
    for (int i = 0; i < 16; i++)
        [s appendFormat:@"%s%@", i ? "," : "", qc_number((double)v[i])];
    [s appendString:@"]"];
    return s;
}

static inline NSString *qc_function(CAMediaTimingFunction *f)
{
    NSMutableString *s = [NSMutableString stringWithString:@"bezier"];
    for (size_t i = 0; i < 4; i++) {
        float p[2] = {-1, -1};
        [f getControlPointAtIndex:i values:p];
        [s appendFormat:@"(%.9g,%.9g)", (double)p[0], (double)p[1]];
    }
    return s;
}

static inline NSString *qc_color(CGColorRef c)
{
    size_t n = CGColorGetNumberOfComponents(c);
    const CGFloat *v = CGColorGetComponents(c);
    NSMutableString *s = [NSMutableString
        stringWithFormat:@"color-model-%d", (int)CGColorSpaceGetModel(CGColorGetColorSpace(c))];
    for (size_t i = 0; i < n; i++)
        [s appendFormat:@",%.9g", (double)v[i]];
    return s;
}

// One word for any value: never an address, never a space.
static inline NSString *qc_describe(id value)
{
    if (value == nil)
        return @"nil";
    if (value == [NSNull null])
        return @"null";
    CFTypeID type = CFGetTypeID((__bridge CFTypeRef)value);
    if (type == CGColorGetTypeID())
        return qc_color((__bridge CGColorRef)value);
    if (type == CGPathGetTypeID()) {
        CGRect r = CGPathGetBoundingBox((__bridge CGPathRef)value);
        return [NSString stringWithFormat:@"path-box(%.17g,%.17g,%.17g,%.17g)", r.origin.x,
                                          r.origin.y, r.size.width, r.size.height];
    }
    if (type == CGImageGetTypeID())
        return [NSString stringWithFormat:@"image-%zux%zu",
                                          CGImageGetWidth((__bridge CGImageRef)value),
                                          CGImageGetHeight((__bridge CGImageRef)value)];
    if ([value isKindOfClass:[NSString class]])
        return [NSString stringWithFormat:@"\"%@\"", value];
    if ([value isKindOfClass:[NSNumber class]])
        return
            [NSString stringWithFormat:@"%s:%@", [value objCType], qc_number([value doubleValue])];
    if ([value isKindOfClass:[CAMediaTimingFunction class]])
        return qc_function(value);
    if ([value isKindOfClass:[CAValueFunction class]])
        return [NSString stringWithFormat:@"function-%@", [(CAValueFunction *)value name]];
    if ([value isKindOfClass:[NSValue class]]) {
        const char *code = [value objCType];
        if (strcmp(code, @encode(CGPoint)) == 0) {
            CGPoint p = [value pointValue];
            return [NSString stringWithFormat:@"point(%@,%@)", qc_number(p.x), qc_number(p.y)];
        }
        if (strcmp(code, @encode(CGSize)) == 0) {
            CGSize z = [value sizeValue];
            return
                [NSString stringWithFormat:@"size(%@,%@)", qc_number(z.width), qc_number(z.height)];
        }
        if (strcmp(code, @encode(CGRect)) == 0) {
            CGRect r = [value rectValue];
            return [NSString stringWithFormat:@"rect(%@,%@,%@,%@)", qc_number(r.origin.x),
                                              qc_number(r.origin.y), qc_number(r.size.width),
                                              qc_number(r.size.height)];
        }
        if (strcmp(code, @encode(CATransform3D)) == 0)
            return qc_transform([value CATransform3DValue]);
        return [NSString stringWithFormat:@"value-%s", code];
    }
    if ([value isKindOfClass:[NSArray class]]) {
        NSMutableString *s = [NSMutableString stringWithString:@"("];
        for (id item in (NSArray *)value)
            [s appendFormat:@"%@;", qc_describe(item)];
        [s appendString:@")"];
        return s;
    }
    if ([value isKindOfClass:[NSDictionary class]])
        return [NSString stringWithFormat:@"dictionary-%lu", (unsigned long)[value count]];
    return [NSString stringWithFormat:@"object-%@", NSStringFromClass([value class])];
}

// The value of a key that the object may not know: KVC raises for some.
static inline NSString *qc_key(id object, NSString *key)
{
    @try {
        return qc_describe([object valueForKeyPath:key]);
    }
    @catch (NSException *e) {
        return [NSString stringWithFormat:@"raises-%@", e.name];
    }
}

// Every key of the list, as "key=value key=value".
static inline NSString *qc_keys(id object, NSArray<NSString *> *keys)
{
    NSMutableString *s = [NSMutableString string];
    for (NSString *key in keys)
        [s appendFormat:@"%s%@=%@", s.length ? " " : "", key, qc_key(object, key)];
    return s;
}

static inline void qc_note(const char *check, NSString *text)
{
    probe_note(check, "%s", text.UTF8String);
}

#endif
