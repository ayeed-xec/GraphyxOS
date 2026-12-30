// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#import <Foundation/Foundation.h>
#include <malloc/malloc.h>
#include <math.h>
#import <objc/runtime.h>
#include <sys/wait.h>

#include "../../probe.h"

static id nothing;

static const char *text_of(NSString *string)
{
    const char *const text = [string UTF8String];

    return text != NULL ? text : "(null)";
}

static NSString *without_addresses(NSString *text)
{
    return [text stringByReplacingOccurrencesOfString:@"0x[0-9a-f]{6,}"
                                           withString:@"0xADDRESS"
                                              options:NSRegularExpressionSearch
                                                range:NSMakeRange(0, [text length])];
}

static NSString *one_line(NSString *text)
{
    return [without_addresses(text) stringByReplacingOccurrencesOfString:@"\n" withString:@"\\n"];
}

static void attempt(const char *check, const char *name, NSString * (^body)(void))
{
    @autoreleasepool {
        @try {
            probe_note(check, "case=%s value=%s", name, text_of(one_line(body())));
        }
        @catch (NSException *exception) {
            probe_note(check, "case=%s raised=%s reason=%s", name, text_of([exception name]),
                       text_of(one_line([exception reason])));
        }
    }
}

static void child(const char *check, const char *name, NSString * (^body)(void))
{
    int status = 0;
    pid_t process;

    fflush(stdout);
    process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        alarm(10);
        attempt(check, name, body);
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) != 0)
        probe_note(check, "case=%s signal=%d", name, signal_of(status));
}

static int by_name(const void *one, const void *two)
{
    return strcmp(*(const char *const *)one, *(const char *const *)two);
}

static void list_methods(const char *kind, Class class)
{
    unsigned count = 0;
    Method *const methods = class_copyMethodList(class, &count);
    const char **const names = calloc(count + 1, sizeof(*names));

    must(names != NULL, "calloc");
    for (unsigned i = 0; i < count; i++)
        names[i] = sel_getName(method_getName(methods[i]));
    qsort(names, count, sizeof(*names), by_name);
    for (unsigned i = 0; i < count; i++) {
        if (names[i][0] != '_')
            probe_note("method", "class=%s kind=%s name=%s", class_getName(class), kind, names[i]);
    }
    free(names);
    free(methods);
}

@interface PlainChild : NSAffineTransform
@end
@implementation PlainChild
@end

@interface FixedChild : NSAffineTransform
@end
@implementation FixedChild
- (NSAffineTransformStruct)transformStruct
{
    return (NSAffineTransformStruct){2, 0, 0, 2, 7, 9};
}
@end

static NSString *six(NSAffineTransformStruct value)
{
    return [NSString stringWithFormat:@"%a,%a,%a,%a,%a,%a", value.m11, value.m12, value.m21,
                                      value.m22, value.tX, value.tY];
}

static NSString *six_decimal(NSAffineTransformStruct value)
{
    return [NSString stringWithFormat:@"%.17g,%.17g,%.17g,%.17g,%.17g,%.17g", value.m11, value.m12,
                                      value.m21, value.m22, value.tX, value.tY];
}

static NSAffineTransform *make(double m11, double m12, double m21, double m22, double x, double y)
{
    NSAffineTransform *const transform = [[NSAffineTransform alloc] init];

    [transform setTransformStruct:(NSAffineTransformStruct){m11, m12, m21, m22, x, y}];
    return transform;
}

static NSAffineTransform *ordinary(void)
{
    return make(2, 3, 5, 7, 11, 13);
}

static NSString *named(id object)
{
    return [NSString stringWithFormat:@"%s", object != nil ? object_getClassName(object) : "nil"];
}

static void numbers(const char *check, const char *name, NSAffineTransform *transform)
{
    NSAffineTransformStruct const value = [transform transformStruct];

    probe_note(check, "case=%s hex=%s decimal=%s", name, text_of(six(value)),
               text_of(six_decimal(value)));
}

static void probe_classes(void)
{
    NSAffineTransformStruct const value = {1, 2, 3, 4, 5, 6};
    double fields[6];
    Class const class = [NSAffineTransform class];
    const char *const path = class_getImageName(class);
    NSAffineTransform *const transform = [NSAffineTransform transform];

    probe_note("class", "name=%s superclass=%s image=%s size=%zu allocated=%zu",
               class_getName(class), class_getName(class_getSuperclass(class)),
               path != NULL ? strrchr(path, '/') + 1 : "-", class_getInstanceSize(class),
               malloc_size((__bridge const void *)transform));
    probe_note(
        "class", "alloc=%s init=%s transform=%s", object_getClassName([NSAffineTransform alloc]),
        object_getClassName([[NSAffineTransform alloc] init]), object_getClassName(transform));
    memcpy(fields, &value, sizeof(fields));
    probe_note("layout", "size=%zu m11=%g m12=%g m21=%g m22=%g tX=%g tY=%g order=%g,%g,%g,%g,%g,%g",
               sizeof(value), value.m11, value.m12, value.m21, value.m22, value.tX, value.tY,
               fields[0], fields[1], fields[2], fields[3], fields[4], fields[5]);
    probe_note("layout", "encoding=%s", @encode(NSAffineTransformStruct));
    probe_note("protocol", "copying=%d mutable-copying=%d coding=%d secure=%d supports-secure=%d",
               [transform conformsToProtocol:@protocol(NSCopying)],
               [transform conformsToProtocol:@protocol(NSMutableCopying)],
               [transform conformsToProtocol:@protocol(NSCoding)],
               [transform conformsToProtocol:@protocol(NSSecureCoding)],
               [NSAffineTransform supportsSecureCoding]);
    probe_note("protocol", "class-for-coder=%s", class_getName([transform classForCoder]));
    for (Class each = object_getClass(transform); each != Nil && each != [NSObject class];
         each = class_getSuperclass(each)) {
        list_methods("instance", each);
        list_methods("class", object_getClass(each));
    }
    probe_note("appkit", "loaded=%d transformBezierPath=%d set=%d concat=%d",
               objc_lookUpClass("NSBezierPath") != Nil,
               [transform respondsToSelector:NSSelectorFromString(@"transformBezierPath:")],
               [transform respondsToSelector:NSSelectorFromString(@"set")],
               [transform respondsToSelector:NSSelectorFromString(@"concat")]);
}

static void probe_making(void)
{
    NSAffineTransform *const source = ordinary();
    NSAffineTransform *const from = [[NSAffineTransform alloc] initWithTransform:source];
    NSAffineTransform *const copy = [source copy];

    numbers("make", "init", [[NSAffineTransform alloc] init]);
    numbers("make", "transform", [NSAffineTransform transform]);
    numbers("make", "set", source);
    numbers("make", "with-transform", from);
    numbers("make", "copy", copy);
    probe_note("make", "copy-same=%d copy-class=%s transform-same=%d", copy == source,
               object_getClassName(copy),
               [NSAffineTransform transform] == [NSAffineTransform transform]);
    [source translateXBy:1 yBy:1];
    numbers("make", "copy-after-change-of-source", copy);
    numbers("make", "with-transform-after-change-of-source", from);
    numbers("make", "nan-kept", make(NAN, INFINITY, -INFINITY, -0.0, 0x1p-1074, 1e308));
    child("make", "with-nil", ^{
      return six([[[NSAffineTransform alloc] initWithTransform:nothing] transformStruct]);
    });
}

static void probe_translate(void)
{
    static const double pairs[][2] = {{10, 20},    {0, 0},        {0.1, 0.2},
                                      {-1, 1e300}, {INFINITY, 1}, {NAN, 1}};

    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
        char name[64];
        NSAffineTransform *const unit = [NSAffineTransform transform], *const other = ordinary();

        [unit translateXBy:pairs[i][0] yBy:pairs[i][1]];
        snprintf(name, sizeof(name), "unit-by-%g,%g", pairs[i][0], pairs[i][1]);
        numbers("translate", name, unit);
        [other translateXBy:pairs[i][0] yBy:pairs[i][1]];
        snprintf(name, sizeof(name), "ordinary-by-%g,%g", pairs[i][0], pairs[i][1]);
        numbers("translate", name, other);
    }
}

static void probe_rotate(void)
{
    static const double degrees[] = {0,    -0.0,    90,  180, 270,   360,   -90,
                                     -180, -270,    450, 720, 36000, 45,    30,
                                     60,   1,       135, 0.1, 1e10,  1e300, 89.99999999999999,
                                     NAN,  INFINITY};
    static const double radians[] = {0, M_PI_2, M_PI, 1, -1, 0.1, 1e10, NAN, INFINITY};

    for (size_t i = 0; i < sizeof(degrees) / sizeof(degrees[0]); i++) {
        char name[64];
        double const angle = degrees[i] * M_PI / 180, other_angle = degrees[i] * (M_PI / 180);
        NSAffineTransform *const unit = [NSAffineTransform transform], *const other = ordinary();
        NSAffineTransformStruct value;

        [unit rotateByDegrees:degrees[i]];
        snprintf(name, sizeof(name), "unit-by-%.17g", degrees[i]);
        numbers("degrees", name, unit);
        value = [unit transformStruct];
        probe_note("degrees-rule",
                   "by=%.17g cos-of-d*pi/180=%d cos-of-d*(pi/180)=%d sin-of-d*pi/180=%d "
                   "sin-of-d*(pi/180)=%d m21-is-minus-m12=%d m22-is-m11=%d",
                   degrees[i], value.m11 == cos(angle), value.m11 == cos(other_angle),
                   value.m12 == sin(angle), value.m12 == sin(other_angle), value.m21 == -value.m12,
                   value.m22 == value.m11);
        [other rotateByDegrees:degrees[i]];
        snprintf(name, sizeof(name), "ordinary-by-%.17g", degrees[i]);
        numbers("degrees", name, other);
    }
    for (size_t i = 0; i < sizeof(radians) / sizeof(radians[0]); i++) {
        char name[64];
        NSAffineTransform *const unit = [NSAffineTransform transform], *const other = ordinary();
        NSAffineTransformStruct value;

        [unit rotateByRadians:radians[i]];
        snprintf(name, sizeof(name), "unit-by-%.17g", radians[i]);
        numbers("radians", name, unit);
        value = [unit transformStruct];
        probe_note("radians-rule", "by=%.17g m11-is-cos=%d m12-is-sin=%d", radians[i],
                   value.m11 == cos(radians[i]), value.m12 == sin(radians[i]));
        [other rotateByRadians:radians[i]];
        snprintf(name, sizeof(name), "ordinary-by-%.17g", radians[i]);
        numbers("radians", name, other);
    }
}

static void probe_scale(void)
{
    static const double pairs[][2] = {{2, 3},  {1, 1},    {0, 0},        {0, 2},
                                      {-1, 1}, {0.1, 10}, {INFINITY, 1}, {NAN, 1}};
    static const double scales[] = {2, 0, -1, 0.1, INFINITY, NAN};

    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
        char name[64];
        NSAffineTransform *const transform = ordinary();

        [transform scaleXBy:pairs[i][0] yBy:pairs[i][1]];
        snprintf(name, sizeof(name), "ordinary-by-%g,%g", pairs[i][0], pairs[i][1]);
        numbers("scale", name, transform);
    }
    for (size_t i = 0; i < sizeof(scales) / sizeof(scales[0]); i++) {
        char name[64];
        NSAffineTransform *const transform = ordinary();

        [transform scaleBy:scales[i]];
        snprintf(name, sizeof(name), "ordinary-by-%g", scales[i]);
        numbers("scale", name, transform);
    }
}

static void invert(const char *name, NSAffineTransform *transform)
{
    NSAffineTransformStruct const before = [transform transformStruct];

    @try {
        [transform invert];
        probe_note("invert", "case=%s before=%s hex=%s decimal=%s", name, text_of(six(before)),
                   text_of(six([transform transformStruct])),
                   text_of(six_decimal([transform transformStruct])));
    }
    @catch (NSException *exception) {
        probe_note("invert", "case=%s before=%s raised=%s reason=%s after=%s", name,
                   text_of(six(before)), text_of([exception name]),
                   text_of(one_line([exception reason])),
                   text_of(six([transform transformStruct])));
    }
}

static BOOL can_invert(NSAffineTransform *transform)
{
    @autoreleasepool {
        @try {
            [transform invert];
            return YES;
        }
        @catch (NSException *exception) {
            return NO;
        }
    }
}

static void threshold(const char *name, NSAffineTransform * (^with)(double))
{
    uint64_t refused = 0, accepted;
    double const one = 1;
    double most, least;

    memcpy(&accepted, &one, sizeof(accepted));
    while (accepted - refused > 1) {
        uint64_t const middle = refused + (accepted - refused) / 2;
        double value;

        memcpy(&value, &middle, sizeof(value));
        if (can_invert(with(value)))
            accepted = middle;
        else
            refused = middle;
    }
    memcpy(&most, &refused, sizeof(most));
    memcpy(&least, &accepted, sizeof(least));
    probe_note("invert-threshold", "case=%s refused=%a (%.17g) accepted=%a (%.17g)", name, most,
               most, least, least);
}

static void probe_invert(void)
{
    invert("unit", [NSAffineTransform transform]);
    invert("ordinary", ordinary());
    invert("translate", make(1, 0, 0, 1, 10, 20));
    invert("scale", make(2, 0, 0, 4, 10, 20));
    invert("thirds", make(3, 0, 0, 7, 1, 1));
    invert("mirror", make(-1, 0, 0, 1, 5, 0));
    invert("shear", make(1, 0.5, 0, 1, 3, 4));
    invert("rounded", make(0.1, 0.2, 0.3, 0.7, 0.9, 1.1));
    invert("zero", make(0, 0, 0, 0, 5, 6));
    invert("zero-x", make(0, 0, 0, 1, 5, 6));
    invert("singular", make(1, 2, 2, 4, 5, 6));
    invert("singular-to-rounding", make(0.1, 0.3, 0.2, 0.6, 5, 6));
    invert("zero-diagonal", make(0, 2, 4, 0, 5, 6));
    invert("near-singular", make(1, 1, 1, 1 + 0x1p-52, 5, 6));
    invert("negative-near-singular", make(1, 1, 1, 1 - 0x1p-53, 5, 6));
    invert("nan", make(NAN, 0, 0, 1, 0, 0));
    invert("nan-translation", make(1, 0, 0, 1, NAN, 0));
    invert("infinity", make(INFINITY, 0, 0, 1, 0, 0));
    invert("infinity-translation", make(1, 0, 0, 1, INFINITY, 0));
    invert("huge", make(1e200, 0, 0, 1e200, 1, 1));
    invert("largest", make(0x1.fffffffffffffp+1023, 0, 0, 1, 1, 1));
    invert("both-2^-10", make(0x1p-10, 0, 0, 0x1p-10, 1, 1));
    invert("both-2^-14", make(0x1p-14, 0, 0, 0x1p-14, 1, 1));
    invert("large-with-small-determinant", make(0x1p+30, 0x1p+30, 0x1p+30, 0x1p+30, 1, 1));
    invert("tiny-translation", make(1, 0, 0, 1, 0x1p-1074, 0x1p-1074));
    threshold("diagonal", ^(double value) {
      return make(value, 0, 0, 1, 0, 0);
    });
    threshold("diagonal-negative", ^(double value) {
      return make(-value, 0, 0, 1, 0, 0);
    });
    threshold("other-diagonal", ^(double value) {
      return make(0, value, 1, 0, 0, 0);
    });
    threshold("scaled-by-2^20", ^(double value) {
      return make(value, 0, 0, 0x1p+20, 0, 0);
    });
    threshold("scaled-by-2^-10", ^(double value) {
      return make(value, 0, 0, 0x1p-10, 0, 0);
    });
    threshold("difference", ^(double value) {
      return make(1, 1, 1, 1 + value, 0, 0);
    });
}

static void probe_joining(void)
{
    NSAffineTransform *const other = make(0.1, 0.2, 0.3, 0.4, 0.5, 0.6);
    NSAffineTransform *transform = ordinary();

    [transform appendTransform:other];
    numbers("join", "append", transform);
    numbers("join", "append-argument-after", other);
    transform = ordinary();
    [transform prependTransform:other];
    numbers("join", "prepend", transform);
    transform = ordinary();
    [transform appendTransform:transform];
    numbers("join", "append-itself", transform);
    transform = ordinary();
    [transform prependTransform:transform];
    numbers("join", "prepend-itself", transform);
    transform = ordinary();
    [transform appendTransform:make(NAN, 0, 0, 1, 0, 0)];
    numbers("join", "append-nan", transform);
    transform = make(0x1.0000001p+0, 0x1.0000002p+0, 0x1.0000003p+0, 0x1.0000004p+0, 1, 1);
    [transform appendTransform:make(0x1.0000001p+0, 0x1p+0, -0x1.0000003p+0, 0x1.0000001p+0,
                                    -0x1.0000004p+0, 1)];
    numbers("join", "append-fused-or-not", transform);
    transform = make(0x1.0000001p+0, 0x1.0000002p+0, 0x1.0000003p+0, 0x1.0000004p+0, 1, 1);
    [transform prependTransform:make(0x1.0000001p+0, 0x1p+0, -0x1.0000003p+0, 0x1.0000001p+0,
                                     -0x1.0000004p+0, 1)];
    numbers("join", "prepend-fused-or-not", transform);
    child("join-nil", "append", ^{
      NSAffineTransform *const left = ordinary();
      [left appendTransform:nothing];
      return six([left transformStruct]);
    });
    child("join-nil", "prepend", ^{
      NSAffineTransform *const left = ordinary();
      [left prependTransform:nothing];
      return six([left transformStruct]);
    });
    child("join-override", "append-of-overriding-child", ^{
      NSAffineTransform *const left = [NSAffineTransform transform];
      [left appendTransform:[[FixedChild alloc] init]];
      return six([left transformStruct]);
    });
}

static void probe_points(void)
{
    static const double pairs[][2] = {{0, 0},   {1, 1},        {0.1, 0.2},    {-3, 4},
                                      {NAN, 1}, {INFINITY, 1}, {1e308, 1e308}};
    NSAffineTransform *const transform = ordinary();
    NSAffineTransform *const tight =
        make(0x1.0000001p+0, 0x1.0000002p+0, -0x1.0000003p+0, 0x1.0000004p+0, 0.1, 0.2);

    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
        NSPoint const point = [transform transformPoint:NSMakePoint(pairs[i][0], pairs[i][1])];
        NSSize const size = [transform transformSize:NSMakeSize(pairs[i][0], pairs[i][1])];

        probe_note("point", "in=%g,%g point=%a,%a (%.17g,%.17g) size=%a,%a (%.17g,%.17g)",
                   pairs[i][0], pairs[i][1], point.x, point.y, point.x, point.y, size.width,
                   size.height, size.width, size.height);
    }
    NSPoint const point = [tight transformPoint:NSMakePoint(0x1.0000003p+0, 0x1.0000001p+0)];
    NSSize const size = [tight transformSize:NSMakeSize(0x1.0000003p+0, 0x1.0000001p+0)];
    probe_note("point", "in=fused-or-not point=%a,%a size=%a,%a", point.x, point.y, size.width,
               size.height);
    NSSize const mirrored = [make(-1, 0, 0, -1, 5, 5) transformSize:NSMakeSize(2, 3)];
    probe_note("point", "in=mirrored-size size=%a,%a", mirrored.width, mirrored.height);
}

static void hash_line(const char *name, NSAffineTransform *transform)
{
    NSAffineTransformStruct const value = [transform transformStruct];
    double const fields[] = {value.m11, value.m12, value.m21, value.m22, value.tX, value.tY};
    double sum = 0;

    for (size_t i = 0; i < 6; i++)
        sum += fields[i];
    probe_note("hash", "case=%s hash=%016lx sum=%.17g same-again=%d", name,
               (unsigned long)[transform hash], sum, [transform hash] == [[transform copy] hash]);
}

static void probe_equality(void)
{
    struct {
        const char *name;
        NSAffineTransform *value;
    } const rows[] = {
        {"unit", [NSAffineTransform transform]},
        {"zero", make(0, 0, 0, 0, 0, 0)},
        {"ordinary", ordinary()},
        {"ordinary-swapped", make(3, 2, 5, 7, 11, 13)},
        {"m11=1", make(1, 0, 0, 0, 0, 0)},
        {"m12=1", make(0, 1, 0, 0, 0, 0)},
        {"m21=1", make(0, 0, 1, 0, 0, 0)},
        {"m22=1", make(0, 0, 0, 1, 0, 0)},
        {"tX=1", make(0, 0, 0, 0, 1, 0)},
        {"tY=1", make(0, 0, 0, 0, 0, 1)},
        {"tX=2", make(0, 0, 0, 0, 2, 0)},
        {"tX=0.5", make(0, 0, 0, 0, 0.5, 0)},
        {"tX=1000", make(0, 0, 0, 0, 1000, 0)},
        {"tX=nan", make(0, 0, 0, 0, NAN, 0)},
        {"minus-zero", make(-0.0, -0.0, -0.0, -0.0, -0.0, -0.0)},
        {"translate-10,20", make(1, 0, 0, 1, 10, 20)},
    };
    NSAffineTransform *const one = ordinary();
    NSAffineTransform *const not_equal = make(NAN, 0, 0, 1, 0, 0);
    CGFloat const next = nextafter(13, 14);

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++)
        hash_line(rows[i].name, rows[i].value);
    hash_line("halves", make(0.5, 0.5, 0.5, 0.5, 0.5, 0.5));
    hash_line("tX=-1", make(0, 0, 0, 0, -1, 0));
    hash_line("tX=-1,tY=3", make(0, 0, 0, 0, -1, 3));
    hash_line("tX=-10.5", make(0, 0, 0, 0, -10.5, 0));
    hash_line("tX=1e10", make(0, 0, 0, 0, 1e10, 0));
    hash_line("tX=1e19", make(0, 0, 0, 0, 1e19, 0));
    hash_line("tX=1e30", make(0, 0, 0, 0, 1e30, 0));
    hash_line("tX=-1e30", make(0, 0, 0, 0, -1e30, 0));
    hash_line("tX=infinity", make(0, 0, 0, 0, INFINITY, 0));
    probe_note("equal", "same-object=%d same-numbers=%d copy=%d next-double=%d nil=%d string=%d",
               [one isEqual:one], [one isEqual:ordinary()], [one isEqual:[one copy]],
               [one isEqual:make(2, 3, 5, 7, 11, next)], [one isEqual:nothing], [one isEqual:@"x"]);
    probe_note("equal", "minus-zero=%d nan-same-object=%d nan-copy=%d",
               [rows[1].value isEqual:rows[14].value], [not_equal isEqual:not_equal],
               [not_equal isEqual:[not_equal copy]]);
    child("equal", "plain-child", ^{
      PlainChild *const subclass = [[PlainChild alloc] init];
      NSAffineTransform *const unit = [NSAffineTransform transform];
      return [NSString
          stringWithFormat:@"to=%d from=%d", [unit isEqual:subclass], [subclass isEqual:unit]];
    });
    child("equal", "overriding-child", ^{
      NSAffineTransform *const other = make(2, 0, 0, 2, 7, 9);
      FixedChild *const subclass = [[FixedChild alloc] init];
      return [NSString
          stringWithFormat:@"to=%d from=%d", [other isEqual:subclass], [subclass isEqual:other]];
    });
}

static void probe_descriptions(void)
{
    attempt("description", "unit", ^{
      return [[NSAffineTransform transform] description];
    });
    attempt("description", "ordinary", ^{
      return [ordinary() description];
    });
    attempt("description", "fractions", ^{
      return [make(0.1, 1.0 / 3, -2.5, 1e10, 1e-10, 123456789) description];
    });
    attempt("description", "extremes", ^{
      return [make(1e300, 0x1p-1074, -0.0, 100000, 1000000, 16777217) description];
    });
    attempt("description", "not-numbers", ^{
      return [make(NAN, INFINITY, -INFINITY, 0, 0, 0) description];
    });
    attempt("debug-description", "ordinary", ^{
      return [ordinary() debugDescription];
    });
    attempt("debug-description", "fractions", ^{
      return [make(0.1, 1.0 / 3, -2.5, 1e10, 1e-10, 123456789) debugDescription];
    });
    attempt("debug-description", "extremes", ^{
      return [make(1e300, 0x1p-1074, -0.0, 100000, 1000000, 16777217) debugDescription];
    });
    attempt("debug-description", "not-numbers", ^{
      return [make(NAN, INFINITY, -INFINITY, 0, 0, 0) debugDescription];
    });
    child("debug-description", "plain-child", ^{
      return [[[PlainChild alloc] init] debugDescription];
    });
    child("debug-description", "overriding-child", ^{
      return [[[FixedChild alloc] init] debugDescription];
    });
}

static void probe_subclasses(void)
{
    child("subclass", "init", ^{
      return named([[PlainChild alloc] init]);
    });
    child("subclass", "transform", ^{
      return named([PlainChild transform]);
    });
    child("subclass", "with-transform", ^{
      PlainChild *const made = [[PlainChild alloc] initWithTransform:ordinary()];
      return [NSString stringWithFormat:@"%@ %@", named(made), six([made transformStruct])];
    });
    child("subclass", "copy", ^{
      PlainChild *const made = [[PlainChild alloc] initWithTransform:ordinary()];
      return [NSString
          stringWithFormat:@"%@ %@", named([made copy]), six([[made copy] transformStruct])];
    });
    child("subclass", "with-overriding-child", ^{
      return six([[[NSAffineTransform alloc] initWithTransform:[[FixedChild alloc] init]]
          transformStruct]);
    });
    child("subclass", "overriding-child-point", ^{
      return NSStringFromPoint([[[FixedChild alloc] init] transformPoint:NSMakePoint(1, 1)]);
    });
    child("subclass", "overriding-child-description", ^{
      return [[[FixedChild alloc] init] description];
    });
}

static void allow_classes_to_initialize_after_fork(char **argv)
{
    static const char *const setting = "OBJC_DISABLE_INITIALIZE_FORK_SAFETY";

    if (getenv(setting) != NULL)
        return;
    must(setenv(setting, "YES", 1) == 0, "setenv");
    execv(argv[0], argv);
    must(0, "execv");
}

int main(int argc, char **argv)
{
    allow_classes_to_initialize_after_fork(argv);
    probe_enter(argc, argv);
    @autoreleasepool {
        probe_classes();
        probe_making();
        probe_translate();
        probe_rotate();
        probe_scale();
        probe_invert();
        probe_joining();
        probe_points();
        probe_equality();
        probe_descriptions();
        probe_subclasses();
    }
    return 0;
}
