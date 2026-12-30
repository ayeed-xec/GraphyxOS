// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef ACCESSORS_H
#define ACCESSORS_H

#include <math.h>

#include "typed.h"

@interface Holder : NSObject
@property(strong) NSMutableArray *backing;
@end
@implementation Holder
@end

@interface Everything : Holder
@end
@implementation Everything
- (id)getItem
{
    return @"getItem";
}
- (id)item
{
    return @"item";
}
- (id)isItem
{
    return @"isItem";
}
- (id)_getItem
{
    return @"_getItem";
}
- (id)_item
{
    return @"_item";
}
- (id)_isItem
{
    return @"_isItem";
}
- (void)setItem:(id)value
{
    (void)value;
    event(@"setItem:");
}
- (void)_setItem:(id)value
{
    (void)value;
    event(@"_setItem:");
}
- (void)setIsItem:(id)value
{
    (void)value;
    event(@"setIsItem:");
}
- (void)_setIsItem:(id)value
{
    (void)value;
    event(@"_setIsItem:");
}
- (id)items
{
    event(@"items");
    return self.backing;
}
- (id)_items
{
    event(@"_items");
    return self.backing;
}
- (id)itemSet
{
    event(@"items");
    return [NSSet setWithArray:self.backing];
}
- (id)itemOrdered
{
    event(@"items");
    return [NSOrderedSet orderedSetWithArray:self.backing];
}
- (void)setItems:(id)value
{
    event([NSString stringWithFormat:@"setItems:(%lu)", (unsigned long)[value count]]);
    if ([value isKindOfClass:[NSArray class]])
        self.backing = [value mutableCopy];
    else if ([value isKindOfClass:[NSSet class]])
        self.backing = [[value allObjects] mutableCopy];
    else
        self.backing = [[value array] mutableCopy];
}
- (void)_setItems:(id)value
{
    event([NSString stringWithFormat:@"_setItems:(%lu)", (unsigned long)[value count]]);
    self.backing = [value mutableCopy];
}
- (NSUInteger)countOfItems
{
    event(@"countOf");
    return [self.backing count];
}
- (id)objectInItemsAtIndex:(NSUInteger)index
{
    event([NSString stringWithFormat:@"objectIn(%lu)", (unsigned long)index]);
    return [self.backing objectAtIndex:index];
}
- (NSArray *)itemsAtIndexes:(NSIndexSet *)indexes
{
    event([NSString stringWithFormat:@"atIndexes(%lu)", (unsigned long)[indexes count]]);
    return [self.backing objectsAtIndexes:indexes];
}
- (void)getItems:(id __unsafe_unretained *)buffer range:(NSRange)range
{
    event([NSString stringWithFormat:@"getRange(%lu,%lu)", (unsigned long)range.location,
                                     (unsigned long)range.length]);
    [self.backing getObjects:buffer range:range];
}
- (NSUInteger)indexInItemsOfObject:(id)object
{
    event(@"indexIn");
    return [self.backing indexOfObject:object];
}
- (NSEnumerator *)enumeratorOfItems
{
    event(@"enumeratorOf");
    return [self.backing objectEnumerator];
}
- (id)memberOfItems:(id)object
{
    event(@"memberOf");
    return [self.backing containsObject:object] ? object : nil;
}
- (void)insertObject:(id)object inItemsAtIndex:(NSUInteger)index
{
    event([NSString stringWithFormat:@"insertObject(%lu)", (unsigned long)index]);
    [self.backing insertObject:object atIndex:index];
}
- (void)removeObjectFromItemsAtIndex:(NSUInteger)index
{
    event([NSString stringWithFormat:@"removeObjectFrom(%lu)", (unsigned long)index]);
    [self.backing removeObjectAtIndex:index];
}
- (void)replaceObjectInItemsAtIndex:(NSUInteger)index withObject:(id)object
{
    event([NSString stringWithFormat:@"replaceObjectIn(%lu)", (unsigned long)index]);
    [self.backing replaceObjectAtIndex:index withObject:object];
}
- (void)insertItems:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    event([NSString stringWithFormat:@"insertItems(%lu)", (unsigned long)[indexes count]]);
    [self.backing insertObjects:objects atIndexes:indexes];
}
- (void)removeItemsAtIndexes:(NSIndexSet *)indexes
{
    event([NSString stringWithFormat:@"removeItemsAt(%lu)", (unsigned long)[indexes count]]);
    [self.backing removeObjectsAtIndexes:indexes];
}
- (void)replaceItemsAtIndexes:(NSIndexSet *)indexes withItems:(NSArray *)objects
{
    event([NSString stringWithFormat:@"replaceItemsAt(%lu)", (unsigned long)[indexes count]]);
    [self.backing replaceObjectsAtIndexes:indexes withObjects:objects];
}
- (void)addItemsObject:(id)object
{
    event(@"addItemsObject");
    if (![self.backing containsObject:object])
        [self.backing addObject:object];
}
- (void)removeItemsObject:(id)object
{
    event(@"removeItemsObject");
    [self.backing removeObject:object];
}
- (void)addItems:(NSSet *)objects
{
    event([NSString stringWithFormat:@"addItems(%lu)", (unsigned long)[objects count]]);
    for (id object in objects)
        if (![self.backing containsObject:object])
            [self.backing addObject:object];
}
- (void)removeItems:(NSSet *)objects
{
    event([NSString stringWithFormat:@"removeItems(%lu)", (unsigned long)[objects count]]);
    [self.backing removeObjectsInArray:[objects allObjects]];
}
- (void)intersectItems:(NSSet *)objects
{
    event([NSString stringWithFormat:@"intersectItems(%lu)", (unsigned long)[objects count]]);
    for (id object in [self.backing copy])
        if (![objects containsObject:object])
            [self.backing removeObject:object];
}
@end

static id ivar_value(id object, NSString *candidate)
{
    Ivar const ivar = class_getInstanceVariable(object_getClass(object),
                                                text_of([candidate substringFromIndex:5]));

    return object_getIvar(object, ivar);
}

static Holder *holder_with(NSArray *names)
{
    static int made;
    char class_name[40];
    Class class;
    Holder *holder;

    snprintf(class_name, sizeof(class_name), "Made%d", made++);
    class = objc_allocateClassPair([Holder class], class_name, 0);
    for (NSString *name in names) {
        if ([name isEqualToString:@"no-ivars"]) {
            Method const original =
                class_getClassMethod([NSObject class], @selector(accessInstanceVariablesDirectly));
            class_addMethod(object_getClass(class), @selector(accessInstanceVariablesDirectly),
                            imp_implementationWithBlock(^BOOL(id receiver) {
                              (void)receiver;
                              return NO;
                            }),
                            method_getTypeEncoding(original));
        }
        else if ([name hasPrefix:@"ivar:"]) {
            class_addIvar(class, text_of([name substringFromIndex:5]), sizeof(id), 3, "@");
        }
        else {
            Method const method =
                class_getInstanceMethod([Everything class], NSSelectorFromString(name));
            BOOL const reads_set =
                [name isEqualToString:@"itemSet"] || [name isEqualToString:@"itemOrdered"];
            must(method != NULL, text_of(name));
            class_addMethod(class, reads_set ? @selector(items) : method_getName(method),
                            method_getImplementation(method), method_getTypeEncoding(method));
        }
    }
    objc_registerClassPair(class);
    holder = [class new];
    holder.backing = [NSMutableArray arrayWithObjects:@"a", @"b", @"c", nil];
    for (NSString *name in names) {
        if ([name hasPrefix:@"ivar:"]) {
            Ivar const ivar =
                class_getInstanceVariable(class, text_of([name substringFromIndex:5]));
            object_setIvarWithStrongDefault(holder, ivar,
                                            [name isEqualToString:@"ivar:_items"] ? nil : name);
        }
    }
    [events removeAllObjects];
    return holder;
}

@interface Plain : NSObject {
    id list;
}
@property(strong) Plain *next;
@property(strong) Plain *none;
@property(copy) NSString *text;
@property(strong) NSNumber *number;
@property(strong) id other;
+ (NSString *)classText;
@end
@implementation Plain
+ (NSString *)classText
{
    return @"class-text";
}
@end

static Plain *linked(void)
{
    Plain *const one = [Plain new];

    one.text = @"first";
    one.next = [Plain new];
    one.next.next = [Plain new];
    one.next.next.text = @"deep";
    return one;
}

@interface Described : NSObject
@end
@implementation Described
- (NSString *)description
{
    return @"own-description";
}
@end

@interface Lenient : NSObject
@property int number;
@end
@implementation Lenient
- (id)valueForUndefinedKey:(NSString *)key
{
    event([@"undefined-get:" stringByAppendingString:key]);
    return @"made-up";
}
- (void)setValue:(id)value forUndefinedKey:(NSString *)key
{
    event([NSString stringWithFormat:@"undefined-set:%@=%@", key, value]);
}
- (void)setNilValueForKey:(NSString *)key
{
    event([@"nil-for:" stringByAppendingString:key]);
}
@end

@interface Odd : NSObject
+ (id)classOnly;
@end
@implementation Odd
+ (id)classOnly
{
    return @"class-only";
}
- (void)nothingAtAll
{
}
- (id)withArgument:(id)argument
{
    return argument;
}
- (int)setReturning:(int)value
{
    event([NSString stringWithFormat:@"set:%d", value]);
    return value;
}
- (void)setTwo:(id)one and:(id)two
{
    (void)one;
    (void)two;
}
- (id)forwardingTargetForSelector:(SEL)selector
{
    return sel_isEqual(selector, NSSelectorFromString(@"forwarded")) ? [Described new] : nil;
}
@end

@interface Checked : NSObject
@property(copy) NSString *name;
@property int total;
@end
@implementation Checked
- (BOOL)validateName:(id *)value error:(NSError **)error
{
    event([NSString stringWithFormat:@"validate:%s", kind(*value)]);
    if (*value != nil && [*value length] == 0) {
        *error = [NSError errorWithDomain:@"probe" code:1 userInfo:nil];
        return NO;
    }
    *value = [*value uppercaseString];
    return YES;
}
- (BOOL)validateTotal:(id *)value error:(NSError **)error
{
    (void)error;
    event([NSString stringWithFormat:@"validate:%s", kind(*value)]);
    return YES;
}
@end

@interface NSArray (HalfOfAll)
- (id)_halfOfAllForKeyPath:(NSString *)path;
@end
@implementation NSArray (HalfOfAll)
- (id)_halfOfAllForKeyPath:(NSString *)path
{
    return [@"custom-operator:" stringByAppendingString:path];
}
@end

#endif
