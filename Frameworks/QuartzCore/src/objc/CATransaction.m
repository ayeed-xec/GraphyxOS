/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "QuartzCorePrivate.h"

static void check(enum ca_status status)
{
    unlock_layers();
    if (status == CA_NO_MEMORY)
        raise_no_memory();
}

@implementation CATransaction

+ (void)begin
{
    struct ca_thread *thread = this_thread();

    lock_layers();
    check(ca_begin(thread));
}

+ (void)commit
{
    struct ca_thread *thread = this_thread();
    enum ca_status status;

    lock_layers();
    status = ca_commit(thread, CACurrentMediaTime());
    unlock_layers();
    if (status == CA_INVALID)
        [NSException raise:NSInternalInconsistencyException
                    format:@"+[CATransaction commit] without a begin"];
    if (thread->depth == 0)
        end_turn();
}

+ (void)flush
{
    struct ca_thread *thread = this_thread();

    lock_layers();
    ca_flush(thread, CACurrentMediaTime());
    unlock_layers();
    end_turn();
}

+ (void)lock
{
    lock_layers();
}

+ (void)unlock
{
    unlock_layers();
}

+ (CFTimeInterval)animationDuration
{
    return ca_duration(this_thread());
}

+ (void)setAnimationDuration:(CFTimeInterval)dur
{
    struct ca_thread *thread = this_thread();

    lock_layers();
    check(ca_set_duration(thread, dur));
}

+ (CAMediaTimingFunction *)animationTimingFunction
{
    struct ca_curve c;

    if (!ca_curve_set(this_thread(), &c))
        return nil;
    return [CAMediaTimingFunction functionWithControlPoints:c.x1:c.y1:c.x2:c.y2];
}

+ (void)setAnimationTimingFunction:(CAMediaTimingFunction *)function
{
    struct ca_thread *thread = this_thread();
    struct ca_curve c = function != nil ? [function curve] : CA_CURVE_LINEAR;

    lock_layers();
    check(ca_set_curve(thread, function != nil ? &c : NULL));
}

+ (BOOL)disableActions
{
    return ca_disabled(this_thread());
}

+ (void)setDisableActions:(BOOL)flag
{
    struct ca_thread *thread = this_thread();

    lock_layers();
    check(ca_set_disabled(thread, flag));
}

+ (void (^)(void))completionBlock
{
    return [[(id)ca_completion_block(this_thread()) retain] autorelease];
}

+ (void)setCompletionBlock:(void (^)(void))block
{
    struct ca_thread *thread = this_thread();
    id copy = [[block copy] autorelease];

    lock_layers();
    check(ca_set_completion(thread, copy));
}

+ (id)valueForKey:(NSString *)key
{
    const struct ca_thread *thread = this_thread();

    if ([key isEqualToString:kCATransactionAnimationDuration])
        return [NSNumber numberWithDouble:[self animationDuration]];
    if ([key isEqualToString:kCATransactionDisableActions])
        return [NSNumber numberWithBool:[self disableActions]];
    if ([key isEqualToString:kCATransactionAnimationTimingFunction])
        return [self animationTimingFunction];
    if ([key isEqualToString:kCATransactionCompletionBlock])
        return [self completionBlock];
    for (uint32_t i = 0; i < thread->depth; i++) {
        id value = [(NSDictionary *)ca_values(thread, i) objectForKey:key];
        if (value != nil)
            return [[value retain] autorelease];
    }
    return nil;
}

+ (void)setValue:(id)anObject forKey:(NSString *)key
{
    struct ca_thread *thread = this_thread();
    NSMutableDictionary *values;

    if ([key isEqualToString:kCATransactionAnimationDuration]) {
        [self setAnimationDuration:[anObject doubleValue]];
        return;
    }
    if ([key isEqualToString:kCATransactionDisableActions]) {
        [self setDisableActions:[anObject boolValue]];
        return;
    }
    if ([key isEqualToString:kCATransactionAnimationTimingFunction]) {
        [self setAnimationTimingFunction:anObject];
        return;
    }
    if ([key isEqualToString:kCATransactionCompletionBlock]) {
        [self setCompletionBlock:anObject];
        return;
    }
    values = (NSMutableDictionary *)ca_values(thread, 0);
    if (values == nil) {
        values = [NSMutableDictionary dictionary];
        lock_layers();
        check(ca_set_values(thread, values));
    }
    if (anObject != nil)
        [values setObject:anObject forKey:key];
    else
        [values removeObjectForKey:key];
}

@end
