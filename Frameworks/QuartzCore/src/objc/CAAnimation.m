/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Animations as the program sees them: a set of values by key and the timing. What they do is in
   the core, which gets a record of each that is added to a layer. */

#include "QuartzCorePrivate.h"

#include <objc/runtime.h>
#include <stdlib.h>

struct own_media {
    struct ca_media media;
    bool sealed;
};

/* A class's default is nil for 0; the value of a key that is a number's is one all the same, and
   of the property's own type. */
static id typed_value(NSString *key, id value, CAAnimation *animation)
{
    static NSString *const flags[] = {@"additive", @"cumulative", @"allowsOverdamping"};
    static NSString *const doubles[] = {@"mass", @"stiffness", @"damping", @"initialVelocity"};
    static NSString *const floats[] = {@"startProgress", @"endProgress"};

    if ([animation isKindOfClass:[CAPropertyAnimation class]]) {
        for (size_t i = 0; i < 3; i++) {
            if ([key isEqualToString:flags[i]] &&
                (i < 2 || [animation isKindOfClass:[CASpringAnimation class]]))
                return [NSNumber numberWithBool:[value boolValue]];
        }
    }
    if ([animation isKindOfClass:[CASpringAnimation class]]) {
        for (size_t i = 0; i < 4; i++) {
            if ([key isEqualToString:doubles[i]])
                return [NSNumber numberWithDouble:[value doubleValue]];
        }
    }
    if ([animation isKindOfClass:[CATransition class]]) {
        for (size_t i = 0; i < 2; i++) {
            if ([key isEqualToString:floats[i]])
                return [NSNumber numberWithFloat:[value floatValue]];
        }
    }
    return value;
}

@implementation CAAnimation

+ (BOOL)resolveInstanceMethod:(SEL)selector
{
    return resolve_dynamic(self, selector) || [super resolveInstanceMethod:selector];
}

+ (instancetype)animation
{
    return [[[self alloc] init] autorelease];
}

+ (id)defaultValueForKey:(NSString *)key
{
    if ([key isEqualToString:@"removedOnCompletion"])
        return [NSNumber numberWithBool:YES];
    if ([key isEqualToString:@"speed"])
        return [NSNumber numberWithInt:1];
    return [key isEqualToString:@"fillMode"] ? kCAFillModeRemoved : nil;
}

- (instancetype)init
{
    self = [super init];
    if (self != nil) {
        _values = [[NSMutableDictionary alloc] init];
        _media = calloc(1, sizeof(struct own_media));
        if (_media == NULL || _values == nil) {
            [self release];
            raise_no_memory();
        }
        *_media = CA_MEDIA_DEFAULT;
    }
    return self;
}

- (void)dealloc
{
    [_values release];
    free(_media);
    [super dealloc];
}

- (id)copyWithZone:(NSZone *)zone
{
    CAAnimation *copy = [[[self class] allocWithZone:zone] init];

    if (copy != nil) {
        [copy->_values addEntriesFromDictionary:_values];
        *copy->_media = *_media;
    }
    return copy;
}

- (struct ca_media *)media
{
    return _media;
}

/* The one that a layer has is a copy of the one it was given, and stays as it is. */
- (struct ca_media *)change
{
    if (((struct own_media *)_media)->sealed)
        [NSException raise:@"CAAnimationImmutable"
                    format:@"%@ belongs to a layer and cannot be changed", self];
    return _media;
}

- (void)seal
{
    ((struct own_media *)_media)->sealed = true;
}

- (BOOL)shouldArchiveValueForKey:(NSString *)key
{
    return [_values objectForKey:key] != nil;
}

- (id)valueForKey:(NSString *)key
{
    id value;

    if (media_has_key(key))
        return media_get(_media, key);
    value = [_values objectForKey:key];
    if (value == nil)
        value = [[self class] defaultValueForKey:key];
    return typed_value(key, [[value retain] autorelease], self);
}

- (void)setValue:(id)value forKey:(NSString *)key
{
    if (media_set([self change], key, value))
        return;
    if (value != nil)
        [_values setObject:value forKey:key];
    else
        [_values removeObjectForKey:key];
}

/* The timing. */

- (CFTimeInterval)beginTime
{
    return _media->begin;
}

- (void)setBeginTime:(CFTimeInterval)time
{
    [self change]->begin = time;
}

- (CFTimeInterval)duration
{
    return _media->duration;
}

- (void)setDuration:(CFTimeInterval)duration
{
    [self change]->duration = duration;
}

- (float)speed
{
    return (float)_media->speed;
}

- (void)setSpeed:(float)speed
{
    [self change]->speed = speed;
}

- (CFTimeInterval)timeOffset
{
    return _media->offset;
}

- (void)setTimeOffset:(CFTimeInterval)offset
{
    [self change]->offset = offset;
}

- (float)repeatCount
{
    return (float)_media->repeat_count;
}

- (void)setRepeatCount:(float)count
{
    [self change]->repeat_count = count;
}

- (CFTimeInterval)repeatDuration
{
    return _media->repeat_duration;
}

- (void)setRepeatDuration:(CFTimeInterval)duration
{
    [self change]->repeat_duration = duration;
}

- (BOOL)autoreverses
{
    return _media->autoreverses;
}

- (void)setAutoreverses:(BOOL)flag
{
    [self change]->autoreverses = flag;
}

- (CAMediaTimingFillMode)fillMode
{
    return fill_name(_media->fill);
}

- (void)setFillMode:(CAMediaTimingFillMode)mode
{
    [self change]->fill = fill_named(mode);
}

@dynamic timingFunction, delegate;

- (BOOL)isRemovedOnCompletion
{
    return [[self valueForKey:@"removedOnCompletion"] boolValue];
}

- (void)setRemovedOnCompletion:(BOOL)flag
{
    [self setValue:[NSNumber numberWithBool:flag] forKey:@"removedOnCompletion"];
}

- (void)runActionForKey:(NSString *)event object:(id)anObject arguments:(NSDictionary *)dict
{
    (void)dict;
    [(CALayer *)anObject addAnimation:self forKey:event];
}

@end

@implementation CAPropertyAnimation

@dynamic keyPath, valueFunction;

+ (instancetype)animationWithKeyPath:(NSString *)path
{
    CAPropertyAnimation *animation = [self animation];

    [animation setKeyPath:path];
    return animation;
}

- (BOOL)isAdditive
{
    return [[self valueForKey:@"additive"] boolValue];
}

- (void)setAdditive:(BOOL)flag
{
    [self setValue:[NSNumber numberWithBool:flag] forKey:@"additive"];
}

- (BOOL)isCumulative
{
    return [[self valueForKey:@"cumulative"] boolValue];
}

- (void)setCumulative:(BOOL)flag
{
    [self setValue:[NSNumber numberWithBool:flag] forKey:@"cumulative"];
}

@end

@implementation CABasicAnimation

@dynamic fromValue, toValue, byValue;

@end

@implementation CAKeyframeAnimation

@dynamic values, keyTimes, timingFunctions, calculationMode, tensionValues, continuityValues,
    biasValues, rotationMode;

+ (id)defaultValueForKey:(NSString *)key
{
    return [key isEqualToString:@"calculationMode"] ? kCAAnimationLinear
                                                    : [super defaultValueForKey:key];
}

- (CGPathRef)path
{
    return (CGPathRef)[self valueForKey:@"path"];
}

- (void)setPath:(CGPathRef)path
{
    [self setValue:(id)path forKey:@"path"];
}

@end

@implementation CASpringAnimation

@dynamic mass, stiffness, damping, initialVelocity, allowsOverdamping;

+ (id)defaultValueForKey:(NSString *)key
{
    const struct ca_spring spring = CA_SPRING_DEFAULT;

    if ([key isEqualToString:@"mass"])
        return [NSNumber numberWithInt:(int)spring.mass];
    if ([key isEqualToString:@"stiffness"])
        return [NSNumber numberWithInt:(int)spring.stiffness];
    if ([key isEqualToString:@"damping"])
        return [NSNumber numberWithDouble:spring.damping];
    return [super defaultValueForKey:key];
}

- (instancetype)initWithPerceptualDuration:(CFTimeInterval)perceptualDuration bounce:(CGFloat)bounce
{
    self = [self init];
    if (self != nil) {
        struct ca_spring spring = ca_spring_from_duration(perceptualDuration, bounce);
        [self setMass:spring.mass];
        [self setStiffness:spring.stiffness];
        [self setDamping:spring.damping];
        [self setAllowsOverdamping:spring.allows_overdamping];
        [self setDuration:ca_spring_settling(&spring)];
    }
    return self;
}

- (struct ca_spring)spring
{
    return (struct ca_spring){
        .mass = [self mass],
        .stiffness = [self stiffness],
        .damping = [self damping],
        .velocity = [self initialVelocity],
        .allows_overdamping = [self allowsOverdamping],
    };
}

- (CFTimeInterval)settlingDuration
{
    struct ca_spring spring = [self spring];
    return ca_spring_settling(&spring);
}

- (CFTimeInterval)perceptualDuration
{
    return 2 * M_PI / sqrt([self stiffness] / [self mass]);
}

- (CGFloat)bounce
{
    /* The damping over the critical one. */
    CGFloat ratio = [self damping] / (2 * sqrt([self stiffness] * [self mass]));
    return ratio <= 1 ? 1 - ratio : 1 / ratio - 1;
}

@end

@implementation CATransition

@dynamic type, subtype, startProgress, endProgress, filter;

+ (id)defaultValueForKey:(NSString *)key
{
    if ([key isEqualToString:@"type"])
        return kCATransitionFade;
    if ([key isEqualToString:@"endProgress"])
        return [NSNumber numberWithInt:1];
    return [super defaultValueForKey:key];
}

@end

@implementation CAAnimationGroup

@dynamic animations;

@end

/* Records. */

static size_t count_of(NSArray *array)
{
    return array != nil ? [array count] : 0;
}

@implementation CAAnimationRecord

- (void)dealloc
{
    for (size_t i = 0; i < animation.child_count; i++)
        [children[i] release];
    free(children);
    free((void *)animation.children);
    free(values);
    free(numbers);
    free(curves);
    [object release];
    [super dealloc];
}

static void *array_of(size_t count, size_t size)
{
    void *memory = calloc(count != 0 ? count : 1, size);
    if (memory == NULL)
        raise_no_memory();
    return memory;
}

/* The numbers of an array that must have `want` of them; NULL for any other. */
static const double *fill_numbers(double **next, NSArray *array, size_t want)
{
    double *start = *next;

    if (array == nil || count_of(array) != want)
        return NULL;
    for (NSNumber *each in array)
        *(*next)++ = [each doubleValue];
    return start;
}

- (void)readKeyframes:(CAKeyframeAnimation *)source type:(enum ca_type)type
{
    struct ca_keyframes *k = &animation.keyframes;
    NSArray *list = [source values];
    NSArray *times = [source keyTimes];
    NSArray *functions = [source timingFunctions];
    NSString *mode = [source calculationMode];
    double *next;

    values = array_of(count_of(list), sizeof(*values));
    for (id each in list)
        values[k->count++] = value_of(each, type);
    k->values = values;
    numbers = array_of(count_of(times) + 3 * k->count, sizeof(*numbers));
    next = numbers;
    k->time_count = count_of(times);
    k->times = fill_numbers(&next, times, k->time_count);
    k->tension = fill_numbers(&next, [source tensionValues], k -> count);
    k->continuity = fill_numbers(&next, [source continuityValues], k -> count);
    k->bias = fill_numbers(&next, [source biasValues], k -> count);
    curves = array_of(count_of(functions), sizeof(*curves));
    for (CAMediaTimingFunction *each in functions)
        curves[k->curve_count++] = [each curve];
    k->curves = k->curve_count != 0 ? curves : NULL;
    if ([mode isEqualToString:kCAAnimationDiscrete])
        k->calculation = CA_CALCULATION_DISCRETE;
    else if ([mode isEqualToString:kCAAnimationPaced])
        k->calculation = CA_CALCULATION_PACED;
    else if ([mode isEqualToString:kCAAnimationCubic])
        k->calculation = CA_CALCULATION_CUBIC;
    else if ([mode isEqualToString:kCAAnimationCubicPaced])
        k->calculation = CA_CALCULATION_CUBIC_PACED;
    /* The path's elements are read once CoreGraphics' paths are there. */
    k->reversed = [[source rotationMode] isEqualToString:kCAAnimationRotateAutoReverse];
    k->rotates = k->reversed || [[source rotationMode] isEqualToString:kCAAnimationRotateAuto];
}

- (void)readProperty:(CAPropertyAnimation *)source layer:(CALayer *)layer
{
    NSString *path = [source keyPath];
    const struct layer_state *state = state_of(layer);
    enum ca_type type;
    unsigned property;
    enum ca_field field;

    if (path == nil || !ca_property_find([path UTF8String], &property, &field))
        return;
    animation.property = property;
    animation.field = field;
    animation.additive = [source isAdditive];
    animation.cumulative = [source isCumulative];
    animation.function = [[source valueFunction] function];
    type = ca_field_type(ca_property_info(property).type, field);
    if (animation.function == CA_FUNCTION_SCALE || animation.function == CA_FUNCTION_TRANSLATE)
        type = CA_VECTOR;
    else if (animation.function != CA_FUNCTION_NONE)
        type = CA_NUMBER;
    if (state->changed_key != nil && [state->changed_key isEqualToString:path])
        animation.previous = value_of(state->changed_from, type);
    if ([source isKindOfClass:[CAKeyframeAnimation class]]) {
        animation.kind = CA_ANIMATION_KEYFRAMES;
        [self readKeyframes:(CAKeyframeAnimation *)source type:type];
    }
    else if ([source isKindOfClass:[CABasicAnimation class]]) {
        CABasicAnimation *basic = (CABasicAnimation *)source;
        animation.from = value_of([basic fromValue], type);
        animation.to = value_of([basic toValue], type);
        animation.by = value_of([basic byValue], type);
        if ([source isKindOfClass:[CASpringAnimation class]]) {
            animation.kind = CA_ANIMATION_SPRING;
            animation.spring = [(CASpringAnimation *)source spring];
        }
    }
    else {
        animation.property = CA_PROPERTY_LIMIT;
    }
}

+ (CAAnimationRecord *)recordFor:(CAAnimation *)source layer:(CALayer *)layer
{
    CAAnimationRecord *record = [[[self alloc] init] autorelease];
    struct ca_animation *a = &record->animation;
    CAMediaTimingFunction *function = [source timingFunction];

    record->object = [source retain];
    a->media = *[source media];
    /* No property: what the core does not know it keeps and times, and shows nothing of it. */
    a->property = CA_PROPERTY_LIMIT;
    if (function != nil) {
        a->has_curve = true;
        a->curve = [function curve];
    }
    if ([source isKindOfClass:[CAAnimationGroup class]]) {
        NSArray *list = [(CAAnimationGroup *)source animations];
        a->kind = CA_ANIMATION_GROUP;
        record->children = array_of(count_of(list), sizeof(*record->children));
        const struct ca_animation **all = array_of(count_of(list), sizeof(*all));
        for (CAAnimation *each in list) {
            CAAnimationRecord *child = [[self recordFor:each layer:layer] retain];
            if (!(child->animation.media.duration > 0))
                child->animation.media.duration = ca_duration(this_thread());
            record->children[a->child_count] = child;
            all[a->child_count++] = &child->animation;
        }
        a->children = all;
    }
    else if ([source isKindOfClass:[CAPropertyAnimation class]]) {
        [record readProperty:(CAPropertyAnimation *)source layer:layer];
    }
    return record;
}

@end
