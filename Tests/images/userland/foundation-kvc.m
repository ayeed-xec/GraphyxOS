/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Key-value coding as a program uses it: the search for accessors and instance variables,
 * every value type, undefined keys, key paths, validation, collection operators, the
 * collections' own valueForKey:, and the proxies of valueForKey: and mutable...ValueForKey:.
 *
 * "measured, R68" is a line of probe foundation/kvc on macOS 26.3 (request R68 of
 * Tests/probes/REQUESTS.md names the result file), with its case in brackets; "documented" is
 * Apple's Key-Value Coding Programming Guide; "assumed" is neither, and a Mac has to be asked.
 */

#include "foundation.h"

#include <objc/message.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>

static NSMutableArray *notes;

/* A nil the compiler does not see, for the methods that are declared to take none. */
static id nothing;

/* Set while several threads call the accessors: the list of notes is for one thread. */
static atomic_bool quiet;

static void note(NSString *text)
{
    if (!atomic_load(&quiet))
        [notes addObject:text];
}

static NSString *notes_taken(void)
{
    NSString *const text = [notes componentsJoinedByString:@" "];

    [notes removeAllObjects];
    return text;
}

static NSException *raised_by(void (^body)(void))
{
    @try {
        body();
    }
    @catch (NSException *exception) {
        return exception;
    }
    return nil;
}

static BOOL raises_named(NSString *name, void (^body)(void))
{
    return [[raised_by(body) name] isEqualToString:name];
}

static NSString *joined(id collection)
{
    NSMutableString *const text = [NSMutableString string];

    for (id object in collection)
        [text appendString:[object description]];
    return text;
}

static NSSet *set_of(NSString *letters)
{
    NSMutableSet *const set = [NSMutableSet set];

    for (NSUInteger i = 0; i < [letters length]; i++)
        [set addObject:[letters substringWithRange:NSMakeRange(i, 1)]];
    return set;
}

static NSSet *members_of(id collection)
{
    NSMutableSet *const set = [NSMutableSet set];

    for (id object in collection)
        [set addObject:object];
    return set;
}

static BOOL is_class(id object, const char *name)
{
    return strcmp(object_getClassName(object), name) == 0;
}

#pragma mark Classes made at run time

static int holders_gone;

/* The root of the classes made below: a list the accessors work on. */
@interface KeyedHolder : NSObject {
  @public
    NSMutableArray *backing;
}
/* Here and not in KeyedEverything: the classes made() builds are under this one and get only
   the accessors named, and those send this. */
- (void)replaceBacking:(id)value;
@end

@implementation KeyedHolder

- (instancetype)init
{
    self = [super init];
    backing = [[NSMutableArray alloc] initWithObjects:@"a", @"b", @"c", nil];
    return self;
}

- (void)replaceBacking:(id)value
{
    NSMutableArray *const members = [[NSMutableArray alloc] init];

    for (id object in value)
        [members addObject:object];
    [backing release];
    backing = members;
}

- (void)dealloc
{
    holders_gone++;
    [backing release];
    [super dealloc];
}

@end

/* Every accessor key-value coding looks for, for the keys item and items, and some it does not
   look for. A class made by made() takes the ones a case wants. They note their calls in the
   words of probe foundation/kvc, so that a line of its result can be compared as it is. */
@interface KeyedEverything : KeyedHolder
@end

@implementation KeyedEverything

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
    note([@"setItem:" stringByAppendingString:value]);
}

- (void)_setItem:(id)value
{
    note([@"_setItem:" stringByAppendingString:value]);
}

- (void)setIsItem:(id)value
{
    note([@"setIsItem:" stringByAppendingString:value]);
}

- (void)_setIsItem:(id)value
{
    note([@"_setIsItem:" stringByAppendingString:value]);
}

- (id)items
{
    note(@"items");
    return backing;
}

- (id)_items
{
    note(@"_items");
    return backing;
}

- (id)itemSet
{
    note(@"items");
    return [NSSet setWithArray:backing];
}

- (id)itemOrdered
{
    note(@"items");
    return [NSOrderedSet orderedSetWithArray:backing];
}

- (void)setItems:(id)value
{
    note([NSString stringWithFormat:@"setItems:(%lu)", (unsigned long)[value count]]);
    [self replaceBacking:value];
}

- (void)_setItems:(id)value
{
    note([NSString stringWithFormat:@"_setItems:(%lu)", (unsigned long)[value count]]);
    [self replaceBacking:value];
}

- (NSUInteger)countOfItems
{
    note(@"countOf");
    return [backing count];
}

- (id)objectInItemsAtIndex:(NSUInteger)index
{
    note([NSString stringWithFormat:@"objectIn(%lu)", (unsigned long)index]);
    return [backing objectAtIndex:index];
}

- (NSArray *)itemsAtIndexes:(NSIndexSet *)indexes
{
    note([NSString stringWithFormat:@"atIndexes(%lu)", (unsigned long)[indexes count]]);
    return [backing objectsAtIndexes:indexes];
}

- (void)getItems:(id *)buffer range:(NSRange)range
{
    note([NSString stringWithFormat:@"getRange(%lu,%lu)", (unsigned long)range.location,
                                    (unsigned long)range.length]);
    [backing getObjects:buffer range:range];
}

- (NSUInteger)indexInItemsOfObject:(id)object
{
    note(@"indexIn");
    return [backing indexOfObject:object];
}

- (NSEnumerator *)enumeratorOfItems
{
    note(@"enumeratorOf");
    return [backing objectEnumerator];
}

- (id)memberOfItems:(id)object
{
    note(@"memberOf");
    return [backing containsObject:object] ? object : nil;
}

- (void)insertObject:(id)object inItemsAtIndex:(NSUInteger)index
{
    note([NSString stringWithFormat:@"insertObject(%lu)", (unsigned long)index]);
    [backing insertObject:object atIndex:index];
}

- (void)removeObjectFromItemsAtIndex:(NSUInteger)index
{
    note([NSString stringWithFormat:@"removeObjectFrom(%lu)", (unsigned long)index]);
    [backing removeObjectAtIndex:index];
}

- (void)replaceObjectInItemsAtIndex:(NSUInteger)index withObject:(id)object
{
    note([NSString stringWithFormat:@"replaceObjectIn(%lu)", (unsigned long)index]);
    [backing replaceObjectAtIndex:index withObject:object];
}

- (void)insertItems:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    note([NSString stringWithFormat:@"insertItems(%lu)", (unsigned long)[indexes count]]);
    [backing insertObjects:objects atIndexes:indexes];
}

- (void)removeItemsAtIndexes:(NSIndexSet *)indexes
{
    note([NSString stringWithFormat:@"removeItemsAt(%lu)", (unsigned long)[indexes count]]);
    [backing removeObjectsAtIndexes:indexes];
}

- (void)replaceItemsAtIndexes:(NSIndexSet *)indexes withItems:(NSArray *)objects
{
    note([NSString stringWithFormat:@"replaceItemsAt(%lu)", (unsigned long)[indexes count]]);
    [backing replaceObjectsAtIndexes:indexes withObjects:objects];
}

- (void)addItemsObject:(id)object
{
    note(@"addItemsObject");
    if (![backing containsObject:object])
        [backing addObject:object];
}

- (void)removeItemsObject:(id)object
{
    note(@"removeItemsObject");
    [backing removeObject:object];
}

- (void)addItems:(NSSet *)objects
{
    note([NSString stringWithFormat:@"addItems(%lu)", (unsigned long)[objects count]]);
    for (id object in objects) {
        if (![backing containsObject:object])
            [backing addObject:object];
    }
}

- (void)removeItems:(NSSet *)objects
{
    note([NSString stringWithFormat:@"removeItems(%lu)", (unsigned long)[objects count]]);
    for (id object in objects)
        [backing removeObject:object];
}

- (void)intersectItems:(NSSet *)objects
{
    note([NSString stringWithFormat:@"intersectItems(%lu)", (unsigned long)[objects count]]);
    for (id object in [NSArray arrayWithArray:backing]) {
        if (![objects containsObject:object])
            [backing removeObject:object];
    }
}

@end

static BOOL answer_no(id receiver, SEL command)
{
    (void)receiver;
    (void)command;
    return NO;
}

static Ivar variable_named(id object, NSString *name)
{
    return class_getInstanceVariable(object_getClass(object), [name UTF8String]);
}

/* An object of a new class with the named accessors of KeyedEverything. "ivar:name" adds an
   object instance variable, "no-ivars" makes accessInstanceVariablesDirectly answer NO, and
   itemSet and itemOrdered become the getter "items". */
static KeyedHolder *made(NSArray *names)
{
    static int count;
    char className[40];
    Class cls;

    snprintf(className, sizeof className, "KeyedMade%d", count++);
    cls = objc_allocateClassPair([KeyedHolder class], className, 0);
    for (NSString *name in names) {
        if ([name isEqualToString:@"no-ivars"]) {
            class_addMethod(object_getClass(cls), @selector(accessInstanceVariablesDirectly),
                            (IMP)answer_no, "c@:");
        }
        else if ([name hasPrefix:@"ivar:"]) {
            class_addIvar(cls, [[name substringFromIndex:5] UTF8String], sizeof(id), 3, "@");
        }
        else {
            Method const method =
                class_getInstanceMethod([KeyedEverything class], NSSelectorFromString(name));
            BOOL const reads =
                [name isEqualToString:@"itemSet"] || [name isEqualToString:@"itemOrdered"];

            class_addMethod(cls, reads ? @selector(items) : method_getName(method),
                            method_getImplementation(method), method_getTypeEncoding(method));
        }
    }
    objc_registerClassPair(cls);
    [notes removeAllObjects];
    return [[[cls alloc] init] autorelease];
}

#pragma mark The search for a key

static void getter_order(void)
{
    /* documented; measured, R68 (get-order): the accessors in this order, then the instance
       variables in this order. */
    NSMutableArray *const left = [NSMutableArray
        arrayWithObjects:@"getItem", @"item", @"isItem", @"_getItem", @"_item", @"ivar:_item",
                         @"ivar:_isItem", @"ivar:item", @"ivar:isItem", nil];
    /* measured, R68 (get-order all, never=): these are never used. */
    NSArray *const never =
        [NSArray arrayWithObjects:@"_isItem", @"ivar:__item", @"ivar:item_", nil];

    while ([left count] != 0) {
        KeyedHolder *const holder = made([left arrayByAddingObjectsFromArray:never]);
        NSString *const first = [left objectAtIndex:0];

        for (NSString *name in left) {
            if ([name hasPrefix:@"ivar:"])
                object_setIvarWithStrongDefault(
                    holder, variable_named(holder, [name substringFromIndex:5]), name);
        }
        CHECK([[holder valueForKey:@"item"] isEqual:first]);
        /* The second time the answer comes from the table. */
        CHECK([[holder valueForKey:@"item"] isEqual:first]);
        [left removeObjectAtIndex:0];
    }

    KeyedHolder *const none = made(never);
    object_setIvarWithStrongDefault(none, variable_named(none, @"__item"), @"never");
    object_setIvarWithStrongDefault(none, variable_named(none, @"item_"), @"never");
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [none valueForKey:@"item"];
    }));
    /* measured, R68 (get-order no-direct-ivars): the methods all the same, no variable. */
    KeyedHolder *const methods =
        made([NSArray arrayWithObjects:@"_item", @"ivar:_item", @"no-ivars", nil]);
    CHECK([[methods valueForKey:@"item"] isEqual:@"_item"]);
    /* An entry is made for a class, not for a key: the class above found nothing, this one
       has the getter. */
    CHECK([[made([NSArray arrayWithObject:@"item"]) valueForKey:@"item"] isEqual:@"item"]);

    /* documented: instance variables are not searched when the class says so. */
    KeyedHolder *const closed =
        made([NSArray arrayWithObjects:@"ivar:_item", @"ivar:item", @"no-ivars", nil]);
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [closed valueForKey:@"item"];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [closed setValue:@"v" forKey:@"item"];
    }));

    /* A key that is equal but another object finds the same entry. */
    KeyedHolder *const holder = made([NSArray arrayWithObject:@"item"]);
    NSMutableString *const key = [NSMutableString stringWithString:@"it"];
    [key appendString:@"em"];
    CHECK([[holder valueForKey:@"item"] isEqual:@"item"]);
    CHECK([[holder valueForKey:key] isEqual:@"item"]);
}

static void setter_order(void)
{
    /* documented; measured, R68 (set-order). */
    NSMutableArray *const left =
        [NSMutableArray arrayWithObjects:@"setItem:", @"_setItem:", @"setIsItem:", @"ivar:_item",
                                         @"ivar:_isItem", @"ivar:item", @"ivar:isItem", nil];

    /* measured, R68 (set-order all, never=). */
    NSArray *const never = [NSArray arrayWithObjects:@"_setIsItem:", @"ivar:__item", nil];

    while ([left count] != 0) {
        KeyedHolder *const holder = made([left arrayByAddingObjectsFromArray:never]);
        NSString *const first = [left objectAtIndex:0];

        [holder setValue:@"v" forKey:@"item"];
        if ([first hasPrefix:@"ivar:"]) {
            CHECK([notes count] == 0);
            for (NSString *name in left) {
                id const stored =
                    object_getIvar(holder, variable_named(holder, [name substringFromIndex:5]));

                CHECK(name == first ? [stored isEqual:@"v"] : stored == nil);
            }
        }
        else {
            CHECK([notes_taken() isEqual:[first stringByAppendingString:@"v"]]);
        }
        [left removeObjectAtIndex:0];
    }
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [made(never) setValue:@"v" forKey:@"item"];
    }));
    CHECK([notes count] == 0);
    /* measured, R68 (direct-ivars default). */
    CHECK([NSObject accessInstanceVariablesDirectly]);
}

static int odd_calls;

@interface KeyedOdd : NSObject
@end

@implementation KeyedOdd

- (void)refresh
{
    odd_calls++;
}

- (id)withArgument:(id)argument
{
    return argument;
}

- (void *)pointer
{
    return NULL;
}

- (int)setReturning:(int)value
{
    odd_calls += value;
    return value;
}

- (void)setTwo:(id)one and:(id)two
{
    (void)one;
    (void)two;
}

+ (id)classOnly
{
    return @"class";
}

@end

static void odd_accessors(void)
{
    KeyedOdd *const odd = [[[KeyedOdd alloc] init] autorelease];

    /* measured, R68 (getter-form void-getter): nil. assumed: the method is called, each time
       (entry void-getter-called). */
    odd_calls = 0;
    CHECK([odd valueForKey:@"refresh"] == nil);
    CHECK(odd_calls == 1);
    CHECK([odd valueForKey:@"refresh"] == nil);
    CHECK(odd_calls == 2);
    /* measured, R68 (getter-form): a getter with an argument, one that returns a pointer and a
       class method are no getters. */
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [odd valueForKey:@"withArgument"];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [odd valueForKey:@"pointer"];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [odd valueForKey:@"classOnly"];
    }));
    /* measured, R68: a setter may return something; one with two arguments is none. */
    odd_calls = 0;
    [odd setValue:[NSNumber numberWithInt:5] forKey:@"returning"];
    CHECK(odd_calls == 5);
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [odd setValue:@"v" forKey:@"two"];
    }));
    /* measured, R68: self and class are ordinary getters. */
    CHECK([odd valueForKey:@"self"] == odd);
    CHECK([odd valueForKey:@"class"] == [KeyedOdd class]);
}

#pragma mark Types

typedef struct {
    int a;
    int c;
    double b;
} Mixed;

/* Larger than the buffer key-value coding keeps on its stack. */
typedef struct {
    double values[20];
} Wide;

#define NUMBER_FIELDS(FIELD)                                                                       \
    FIELD(char, aChar, -5)                                                                         \
    FIELD(unsigned char, aUnsignedChar, 200)                                                       \
    FIELD(short, aShort, -300)                                                                     \
    FIELD(unsigned short, aUnsignedShort, 60000)                                                   \
    FIELD(int, aInt, -70000)                                                                       \
    FIELD(unsigned int, aUnsignedInt, 4000000000U)                                                 \
    FIELD(long, aLong, -5000000000L)                                                               \
    FIELD(unsigned long, aUnsignedLong, 18000000000000000000UL)                                    \
    FIELD(long long, aLongLong, -6000000000LL)                                                     \
    FIELD(unsigned long long, aUnsignedLongLong, 18000000000000000001ULL)                          \
    FIELD(BOOL, aBOOL, YES)                                                                        \
    FIELD(bool, aBool, true)

#define STRUCT_FIELDS(FIELD)                                                                       \
    FIELD(NSRange, aRange)                                                                         \
    FIELD(NSPoint, aPoint)                                                                         \
    FIELD(NSSize, aSize)                                                                           \
    FIELD(NSRect, aRect)                                                                           \
    FIELD(Mixed, aMixed)                                                                           \
    FIELD(Wide, aWide)

#define DECLARE_NUMBER_PROPERTY(type, name, value) @property(nonatomic) type name;
#define DECLARE_NUMBER_IVAR(type, name, value) type name;
#define DECLARE_STRUCT_PROPERTY(type, name) @property(nonatomic) type name;
#define DECLARE_STRUCT_IVAR(type, name) type name;

@interface KeyedTyped : NSObject
NUMBER_FIELDS(DECLARE_NUMBER_PROPERTY)
STRUCT_FIELDS(DECLARE_STRUCT_PROPERTY)
@property(nonatomic) float aFloat;
@property(nonatomic) double aDouble;
@property(nonatomic) long double aLongDouble;
@property(nonatomic, retain) id aObject;
@property(nonatomic, assign) Class aClass;
@end

@implementation KeyedTyped

- (void)dealloc
{
    [_aObject release];
    [super dealloc];
}

@end

@interface KeyedTypedIvars : NSObject {
  @public
    NUMBER_FIELDS(DECLARE_NUMBER_IVAR)
    STRUCT_FIELDS(DECLARE_STRUCT_IVAR)
    float aFloat;
    double aDouble;
    long double aLongDouble;
    id aObject;
    Class aClass;
}
@end

@implementation KeyedTypedIvars

- (void)dealloc
{
    [aObject release];
    [super dealloc];
}

@end

static Wide wide_from(double first)
{
    Wide wide;

    for (int i = 0; i < 20; i++)
        wide.values[i] = first + i;
    return wide;
}

static void number_types(void)
{
    KeyedTyped *const typed = [[[KeyedTyped alloc] init] autorelease];
    KeyedTypedIvars *const ivars = [[[KeyedTypedIvars alloc] init] autorelease];

    /* measured, R68 (type-get, type-get-ivar): every number type comes back as an NSNumber of its
       value. Compared as unsigned long long, which every integer converts to the same way. */
#define CHECK_NUMBER(type, name, value)                                                            \
    typed.name = (type)(value);                                                                    \
    ivars->name = (type)(value);                                                                   \
    CHECK([[typed valueForKey:@ #name] isKindOfClass:[NSNumber class]]);                           \
    CHECK([[typed valueForKey:@ #name] unsignedLongLongValue] ==                                   \
          (unsigned long long)(type)(value));                                                      \
    CHECK([[ivars valueForKey:@ #name] unsignedLongLongValue] ==                                   \
          (unsigned long long)(type)(value));                                                      \
    for (int round = 0; round < 2; round++) {                                                      \
        [typed setValue:[NSNumber numberWithInt:round] forKey:@ #name];                            \
        [ivars setValue:[NSNumber numberWithInt:round] forKey:@ #name];                            \
        CHECK(typed.name == (type)round);                                                          \
        CHECK(ivars->name == (type)round);                                                         \
    }
    NUMBER_FIELDS(CHECK_NUMBER)
#undef CHECK_NUMBER

    typed.aFloat = 1.5F;
    ivars->aFloat = 1.5F;
    typed.aDouble = 2.25;
    ivars->aDouble = 2.25;
    CHECK([[typed valueForKey:@"aFloat"] floatValue] == 1.5F);
    CHECK([[ivars valueForKey:@"aFloat"] floatValue] == 1.5F);
    CHECK([[typed valueForKey:@"aDouble"] doubleValue] == 2.25);
    CHECK([[ivars valueForKey:@"aDouble"] doubleValue] == 2.25);
    [typed setValue:[NSNumber numberWithDouble:3.75] forKey:@"aFloat"];
    [ivars setValue:[NSNumber numberWithDouble:3.75] forKey:@"aFloat"];
    [typed setValue:[NSNumber numberWithDouble:-0.125] forKey:@"aDouble"];
    [ivars setValue:[NSNumber numberWithDouble:-0.125] forKey:@"aDouble"];
    CHECK(typed.aFloat == 3.75F && ivars->aFloat == 3.75F);
    CHECK(typed.aDouble == -0.125 && ivars->aDouble == -0.125);

    /* measured, R68 (type-set-number): a double into an integer is truncated by the conversion
       method of the integer's type. */
    [typed setValue:[NSNumber numberWithDouble:3.75] forKey:@"aInt"];
    CHECK(typed.aInt == 3);
    /* measured, R68 (type-set-string): a string is asked the same conversion. */
    [typed setValue:@"12" forKey:@"aInt"];
    [ivars setValue:@"12" forKey:@"aLongLong"];
    CHECK(typed.aInt == 12 && ivars->aLongLong == 12);

    /* measured, R68: long double is no type key-value coding carries, as a method or a variable. */
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [typed valueForKey:@"aLongDouble"];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [ivars setValue:[NSNumber numberWithInt:1] forKey:@"aLongDouble"];
    }));

    /* measured, R68 (type-set-wrong): an object without the conversion method raises for it. */
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [typed setValue:[[[NSObject alloc] init] autorelease] forKey:@"aInt"];
    }));
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [ivars setValue:[NSNull null] forKey:@"aInt"];
    }));

    /* Objects and classes go through as they are; nil is a value for them. */
    [typed setValue:@"object" forKey:@"aObject"];
    [ivars setValue:@"object" forKey:@"aObject"];
    [typed setValue:[NSString class] forKey:@"aClass"];
    [ivars setValue:[NSString class] forKey:@"aClass"];
    CHECK([typed valueForKey:@"aObject"] == (id) @"object");
    CHECK([ivars valueForKey:@"aObject"] == (id) @"object");
    CHECK([typed valueForKey:@"aClass"] == [NSString class]);
    CHECK([ivars valueForKey:@"aClass"] == [NSString class]);
    [typed setValue:nil forKey:@"aObject"];
    [ivars setValue:nil forKey:@"aObject"];
    [ivars setValue:nil forKey:@"aClass"];
    CHECK(typed.aObject == nil && ivars->aObject == nil && ivars->aClass == Nil);
}

static void struct_types(void)
{
    KeyedTyped *const typed = [[[KeyedTyped alloc] init] autorelease];
    KeyedTypedIvars *const ivars = [[[KeyedTypedIvars alloc] init] autorelease];
    Mixed const mixed = {1, 2, 3.5};
    Wide const wide = wide_from(10);
    Mixed gotMixed;
    Wide gotWide;
    NSValue *value;

    typed.aRange = ivars->aRange = NSMakeRange(1, 2);
    typed.aPoint = ivars->aPoint = NSMakePoint(1, 2);
    typed.aSize = ivars->aSize = NSMakeSize(3, 4);
    typed.aRect = ivars->aRect = NSMakeRect(1, 2, 3, 4);
    typed.aMixed = ivars->aMixed = mixed;
    typed.aWide = ivars->aWide = wide;

    /* measured, R68 (type-get): a struct is an NSValue whose type has no field names, from a
       method and from a variable alike. */
    for (int form = 0; form < 2; form++) {
        id const object = form == 0 ? (id)typed : (id)ivars;

        value = [object valueForKey:@"aRange"];
        CHECK(strcmp([value objCType], @encode(NSRange)) == 0);
        CHECK(NSEqualRanges([value rangeValue], NSMakeRange(1, 2)));
        value = [object valueForKey:@"aPoint"];
        CHECK(strcmp([value objCType], @encode(NSPoint)) == 0);
        CHECK(NSEqualPoints([value pointValue], NSMakePoint(1, 2)));
        value = [object valueForKey:@"aSize"];
        CHECK(strcmp([value objCType], @encode(NSSize)) == 0);
        CHECK([value sizeValue].width == 3 && [value sizeValue].height == 4);
        value = [object valueForKey:@"aRect"];
        CHECK(strcmp([value objCType], @encode(NSRect)) == 0);
        CHECK(NSEqualRects([value rectValue], NSMakeRect(1, 2, 3, 4)));
        value = [object valueForKey:@"aMixed"];
        CHECK(strcmp([value objCType], @encode(Mixed)) == 0);
        [value getValue:&gotMixed];
        CHECK(gotMixed.a == 1 && gotMixed.c == 2 && gotMixed.b == 3.5);
        value = [object valueForKey:@"aWide"];
        CHECK(strcmp([value objCType], @encode(Wide)) == 0);
        [value getValue:&gotWide];
        CHECK(memcmp(&gotWide, &wide, sizeof wide) == 0);

        [object setValue:[NSValue valueWithRange:NSMakeRange(7, 8)] forKey:@"aRange"];
        [object setValue:[NSValue valueWithPoint:NSMakePoint(7, 8)] forKey:@"aPoint"];
        [object setValue:[NSValue valueWithSize:NSMakeSize(7, 8)] forKey:@"aSize"];
        [object setValue:[NSValue valueWithRect:NSMakeRect(5, 6, 7, 8)] forKey:@"aRect"];
        gotMixed = (Mixed){7, 8, 9.5};
        [object setValue:[NSValue valueWithBytes:&gotMixed objCType:@encode(Mixed)]
                  forKey:@"aMixed"];
        gotWide = wide_from(50);
        [object setValue:[NSValue valueWithBytes:&gotWide objCType:@encode(Wide)] forKey:@"aWide"];
    }
    CHECK(NSEqualRanges(typed.aRange, NSMakeRange(7, 8)));
    CHECK(NSEqualRanges(ivars->aRange, NSMakeRange(7, 8)));
    CHECK(NSEqualPoints(typed.aPoint, NSMakePoint(7, 8)));
    CHECK(NSEqualPoints(ivars->aPoint, NSMakePoint(7, 8)));
    CHECK(typed.aSize.width == 7 && typed.aSize.height == 8);
    CHECK(ivars->aSize.width == 7 && ivars->aSize.height == 8);
    CHECK(NSEqualRects(typed.aRect, NSMakeRect(5, 6, 7, 8)));
    CHECK(NSEqualRects(ivars->aRect, NSMakeRect(5, 6, 7, 8)));
    CHECK(typed.aMixed.a == 7 && typed.aMixed.c == 8 && typed.aMixed.b == 9.5);
    CHECK(ivars->aMixed.a == 7 && ivars->aMixed.c == 8 && ivars->aMixed.b == 9.5);
    gotWide = typed.aWide;
    CHECK(gotWide.values[0] == 50 && gotWide.values[19] == 69);
    CHECK(ivars->aWide.values[0] == 50 && ivars->aWide.values[19] == 69);
}

/* A point with something after it that a copy of the wrong size would destroy. */
@interface KeyedGuarded : NSObject {
  @public
    NSPoint aPoint;
    id after;
    NSRect aRect;
}
@property(nonatomic) NSPoint bPoint;
@end

@implementation KeyedGuarded
@end

static void struct_sizes(void)
{
    KeyedGuarded *const guarded = [[[KeyedGuarded alloc] init] autorelease];
    NSValue *const rect = [NSValue valueWithRect:NSMakeRect(5, 6, 7, 8)];
    NSException *exception;

    guarded->aPoint = NSMakePoint(1, 2);
    guarded->after = @"after";
    guarded.bPoint = NSMakePoint(3, 4);

    /* A value larger than the variable: NSInvalidArgumentException, nothing written
       (documented for -getValue:size: with a size that does not match; assumed for
       key-value coding, entry struct-size). */
    exception = raised_by(^{
      [guarded setValue:rect forKey:@"aPoint"];
    });
    CHECK([[exception name] isEqual:NSInvalidArgumentException]);
    CHECK(guarded->after == (id) @"after");
    CHECK(NSEqualPoints(guarded->aPoint, NSMakePoint(1, 2)));
    /* The same through a setter method. */
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [guarded setValue:rect forKey:@"bPoint"];
    }));
    CHECK(NSEqualPoints(guarded.bPoint, NSMakePoint(3, 4)));

    /* measured, R68 (type-set-wrong range-into-point, range-into-rect, number-into-point): a value
       of the same size or a smaller one is accepted without an exception. assumed: the bytes
       the value does not have are zero. */
    [guarded setValue:[NSValue valueWithRange:NSMakeRange(1, 2)] forKey:@"aRect"];
    NSRange front;
    memcpy(&front, &guarded->aRect, sizeof front);
    CHECK(NSEqualRanges(front, NSMakeRange(1, 2)));
    CHECK(guarded->aRect.size.width == 0 && guarded->aRect.size.height == 0);
    CHECK(raised_by(^{
            [guarded setValue:[NSNumber numberWithInt:1] forKey:@"bPoint"];
          }) == nil);

    /* measured, R68 (string-into-custom): something that is no value raises for getValue:. The
       variable keeps what it had. */
    guarded->aPoint = NSMakePoint(1, 2);
    exception = raised_by(^{
      [guarded setValue:@"text" forKey:@"aPoint"];
    });
    CHECK([[exception name] isEqual:NSInvalidArgumentException]);
    CHECK([[exception reason] rangeOfString:@"getValue:"].location != NSNotFound);
    CHECK(NSEqualPoints(guarded->aPoint, NSMakePoint(1, 2)));
}

static int nil_keys;

@interface KeyedLenient : NSObject
@property(nonatomic) int number;
@end

@implementation KeyedLenient

- (id)valueForUndefinedKey:(NSString *)key
{
    return [@"made-up:" stringByAppendingString:key];
}

- (void)setValue:(id)value forUndefinedKey:(NSString *)key
{
    note([NSString stringWithFormat:@"undefined:%@=%@", key, value]);
}

- (void)setNilValueForKey:(NSString *)key
{
    nil_keys++;
    note([@"nil:" stringByAppendingString:key]);
}

@end

static void nil_and_undefined(void)
{
    KeyedTyped *const typed = [[[KeyedTyped alloc] init] autorelease];
    KeyedTypedIvars *const ivars = [[[KeyedTypedIvars alloc] init] autorelease];
    KeyedLenient *const lenient = [[[KeyedLenient alloc] init] autorelease];
    NSException *exception;

    /* documented; measured, R68 (type-set-nil): nil for a number or a struct goes to
       setNilValueForKey:, which raises NSInvalidArgumentException. */
    typed.aInt = 4;
    exception = raised_by(^{
      [typed setValue:nil forKey:@"aInt"];
    });
    CHECK([[exception name] isEqual:NSInvalidArgumentException]);
    CHECK([[exception reason] hasSuffix:@"could not set nil as the value for the key aInt."]);
    CHECK(typed.aInt == 4);
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [ivars setValue:nil forKey:@"aDouble"];
    }));
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [typed setValue:nil forKey:@"aPoint"];
    }));
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [ivars setValue:nil forKey:@"aRect"];
    }));
    nil_keys = 0;
    [lenient setValue:nil forKey:@"number"];
    CHECK(nil_keys == 1);
    CHECK([notes_taken() isEqual:@"nil:number"]);

    /* documented: NSUndefinedKeyException, with the receiver and the key in the userInfo.
       measured, R68: its name and reason. */
    CHECK([NSUndefinedKeyException isEqual:@"NSUnknownKeyException"]);
    exception = raised_by(^{
      [typed valueForKey:@"missing"];
    });
    CHECK([[exception name] isEqual:NSUndefinedKeyException]);
    CHECK([[exception userInfo] objectForKey:NSTargetObjectUserInfoKey] == typed);
    CHECK([[[exception userInfo] objectForKey:NSUnknownUserInfoKey] isEqual:@"missing"]);
    CHECK([[exception userInfo] count] == 2);
    CHECK([[exception reason] hasPrefix:@"[<KeyedTyped 0x"]);
    CHECK([[exception reason]
        hasSuffix:@" valueForUndefinedKey:]: this class is not key value coding-compliant for "
                  @"the key missing."]);
    exception = raised_by(^{
      [typed setValue:@"v" forKey:@"missing"];
    });
    CHECK([[exception name] isEqual:NSUndefinedKeyException]);
    CHECK([[exception userInfo] objectForKey:NSTargetObjectUserInfoKey] == typed);
    CHECK([[[exception userInfo] objectForKey:NSUnknownUserInfoKey] isEqual:@"missing"]);
    CHECK([[exception reason]
        hasSuffix:@" setValue:forUndefinedKey:]: this class is not key value coding-compliant "
                  @"for the key missing."]);

    /* A class may answer for its undefined keys, every time it is asked. */
    CHECK([[lenient valueForKey:@"any"] isEqual:@"made-up:any"]);
    CHECK([[lenient valueForKey:@"any"] isEqual:@"made-up:any"]);
    [lenient setValue:@"v" forKey:@"other"];
    CHECK([notes_taken() isEqual:@"undefined:other=v"]);

    /* measured, R68: a nil key raises NSInvalidArgumentException; the empty key is undefined. */
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [typed valueForKey:nothing];
    }));
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [typed setValue:@"v" forKey:nothing];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [typed valueForKey:@""];
    }));
    /* A key with no UTF-8 form names no method and no variable. */
    unichar const half = 0xD800;
    NSString *const broken = [NSString stringWithCharacters:&half length:1];
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [typed valueForKey:broken];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [typed setValue:@"v" forKey:broken];
    }));
}

#pragma mark Key paths, validation, dictionaries

static int routed;

@interface KeyedNode : NSObject
@property(nonatomic, retain) KeyedNode *next;
@property(nonatomic, retain) KeyedNode *none;
@property(nonatomic, copy) NSString *text;
@property(nonatomic, retain) NSNumber *number;
@property(nonatomic, retain) id other;
@property(nonatomic) int total;
@end

@implementation KeyedNode

- (void)dealloc
{
    [_next release];
    [_none release];
    [_text release];
    [_number release];
    [_other release];
    [super dealloc];
}

- (BOOL)validateText:(id *)value error:(NSError **)error
{
    if (*value != nil && [*value length] == 0) {
        if (error != NULL)
            *error = [NSError errorWithDomain:@"keyed" code:1 userInfo:nil];
        return NO;
    }
    *value = [*value stringByAppendingString:@"!"];
    return YES;
}

- (BOOL)validateTotal:(id *)value error:(NSError **)error
{
    (void)error;
    note([NSString stringWithFormat:@"validateTotal:%@", *value != nil ? *value : @"nil"]);
    return YES;
}

@end

/* An object in the middle of a path that answers key paths its own way. */
@interface KeyedRouter : KeyedNode
@end

@implementation KeyedRouter

- (id)valueForKeyPath:(NSString *)keyPath
{
    routed++;
    return [@"routed:" stringByAppendingString:keyPath];
}

- (void)setValue:(id)value forKeyPath:(NSString *)keyPath
{
    note([NSString stringWithFormat:@"route:%@=%@", keyPath, value]);
}

@end

static KeyedNode *node(NSString *text, double number)
{
    KeyedNode *const made = [[[KeyedNode alloc] init] autorelease];

    made.text = text;
    made.number = [NSNumber numberWithDouble:number];
    return made;
}

static KeyedNode *chain(void)
{
    KeyedNode *const one = node(@"first", 1);

    one.next = node(@"second", 2);
    one.next.next = node(@"deep", 3);
    return one;
}

static void key_paths(void)
{
    KeyedNode *const one = chain();

    /* measured, R68 (path-get, path-set). */
    CHECK([[one valueForKeyPath:@"text"] isEqual:@"first"]);
    CHECK([[one valueForKeyPath:@"next.next.text"] isEqual:@"deep"]);
    CHECK([[one valueForKeyPath:@"text.length"] intValue] == 5);
    CHECK([one valueForKeyPath:@"next.none.text"] == nil);
    CHECK([one valueForKeyPath:@"none.text"] == nil);
    [one setValue:@"v" forKeyPath:@"next.next.text"];
    CHECK([one.next.next.text isEqual:@"v"]);
    [one setValue:@"w" forKeyPath:@"text"];
    CHECK([one.text isEqual:@"w"]);
    [one setValue:@"lost" forKeyPath:@"none.text"];
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [one valueForKeyPath:@"next.missing"];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [one setValue:@"v" forKeyPath:@"next.missing"];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [one valueForKeyPath:@""];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [one valueForKeyPath:@"next."];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [one valueForKeyPath:@".next"];
    }));
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [one valueForKeyPath:nothing];
    }));
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [one setValue:@"v" forKeyPath:nothing];
    }));

    /* documented: the rest of a path belongs to the object the first key answers. */
    KeyedRouter *const router = [[[KeyedRouter alloc] init] autorelease];
    one.other = router;
    routed = 0;
    CHECK([[one valueForKeyPath:@"other.a.b"] isEqual:@"routed:a.b"]);
    CHECK(routed == 1);
    [one setValue:@"v" forKeyPath:@"other.a.b"];
    CHECK([notes_taken() isEqual:@"route:a.b=v"]);

    /* documented: a collection operator in the middle of a path, with a path after it. */
    KeyedNode *const order = node(@"order", 0);
    NSArray *const lines = [NSArray arrayWithObjects:node(@"x", 1.5), node(@"y", 2.5), nil];
    [[lines objectAtIndex:0] setNext:node(@"inner", 10)];
    [[lines objectAtIndex:1] setNext:node(@"inner", 30)];
    order.other = lines;
    one.next = order;
    CHECK([[order valueForKeyPath:@"other.@sum.number"] doubleValue] == 4);
    CHECK([[order valueForKeyPath:@"other.@avg.number"] doubleValue] == 2);
    CHECK([[order valueForKeyPath:@"other.@max.number"] doubleValue] == 2.5);
    CHECK([[order valueForKeyPath:@"other.@min.number"] doubleValue] == 1.5);
    CHECK([[order valueForKeyPath:@"other.@count"] intValue] == 2);
    CHECK([joined([order valueForKeyPath:@"other.@unionOfObjects.text"]) isEqual:@"xy"]);
    CHECK([[one valueForKeyPath:@"next.other.@avg.next.number"] doubleValue] == 20);
    CHECK([[one valueForKeyPath:@"next.other.@max.next.number"] doubleValue] == 30);
    CHECK([joined([order valueForKeyPath:@"other.text"]) isEqual:@"xy"]);
    CHECK([joined([order valueForKeyPath:@"other.next.text"]) isEqual:@"innerinner"]);
}

static void validation(void)
{
    KeyedNode *const one = chain();
    NSError *error = nil;
    id value = @"low";

    /* documented; measured, R68 (validate). */
    CHECK([one validateValue:&value forKey:@"text" error:&error]);
    CHECK([value isEqual:@"low!"]);
    value = @"";
    CHECK(![one validateValue:&value forKey:@"text" error:&error]);
    CHECK([[error domain] isEqual:@"keyed"]);
    value = @"kept";
    CHECK([one validateValue:&value forKey:@"number" error:&error]);
    CHECK([one validateValue:&value forKey:@"missing" error:&error]);
    CHECK([value isEqual:@"kept"]);
    value = [NSNumber numberWithInt:3];
    CHECK([one validateValue:&value forKey:@"total" error:NULL]);
    CHECK([notes_taken() isEqual:@"validateTotal:3"]);
    value = @"deep";
    CHECK([one validateValue:&value forKeyPath:@"next.next.text" error:&error]);
    CHECK([value isEqual:@"deep!"]);
    /* measured, R68 (not-called-by-set): setting a value validates nothing. */
    [one setValue:[NSNumber numberWithInt:4] forKey:@"total"];
    CHECK([notes count] == 0 && one.total == 4);
    CHECK(raises_named(NSInvalidArgumentException, ^{
      id absent = nil;
      [one validateValue:&absent forKeyPath:nothing error:NULL];
    }));
}

static void dictionaries_of_values(void)
{
    KeyedNode *const one = node(@"t", 1);
    NSDictionary *values =
        [one dictionaryWithValuesForKeys:[NSArray arrayWithObjects:@"text", @"none", nil]];

    /* documented: NSNull stands for nil, both ways. */
    CHECK([values count] == 2);
    CHECK([[values objectForKey:@"text"] isEqual:@"t"]);
    CHECK([values objectForKey:@"none"] == [NSNull null]);
    CHECK([[one dictionaryWithValuesForKeys:[NSArray array]] count] == 0);
    [one setValuesForKeysWithDictionary:[NSDictionary dictionaryWithObjectsAndKeys:@"u", @"text",
                                                                                   [NSNull null],
                                                                                   @"number", nil]];
    CHECK([one.text isEqual:@"u"]);
    CHECK(one.number == nil);
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [one dictionaryWithValuesForKeys:[NSArray arrayWithObject:@"missing"]];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [one setValuesForKeysWithDictionary:[NSDictionary dictionaryWithObject:@"v"
                                                                      forKey:@"missing"]];
    }));
}

#pragma mark Collection operators

/* A value of a program's own that has an order. */
@interface KeyedRank : NSObject {
  @public
    int rank;
}
@end

@implementation KeyedRank

- (NSComparisonResult)compare:(KeyedRank *)other
{
    return rank < other->rank   ? NSOrderedAscending
           : rank > other->rank ? NSOrderedDescending
                                : NSOrderedSame;
}

@end

static KeyedRank *rank(int value)
{
    KeyedRank *const made = [[[KeyedRank alloc] init] autorelease];

    made->rank = value;
    return made;
}

static void operators(void)
{
    /* number 1.5, 2, 3, 3 and text t0..t3; other is an array. */
    NSMutableArray *const nodes = [NSMutableArray array];
    double const numbers[] = {1.5, 2, 3, 3};

    for (int i = 0; i < 4; i++) {
        KeyedNode *const one = node([NSString stringWithFormat:@"t%d", i], numbers[i]);

        one.other = [NSArray
            arrayWithObjects:[NSNumber numberWithInt:i], [NSNumber numberWithInt:i + 1], nil];
        [nodes addObject:one];
    }
    NSArray *const empty = [NSArray array];
    NSMutableArray *const withNil = [NSMutableArray arrayWithArray:nodes];
    KeyedNode *const blank = [[[KeyedNode alloc] init] autorelease];
    [withNil replaceObjectAtIndex:0 withObject:blank];

    /* measured, R68 (operator-array, operator-empty, operator-with-nil). */
    CHECK([[nodes valueForKeyPath:@"@count"] intValue] == 4);
    CHECK([[empty valueForKeyPath:@"@count"] intValue] == 0);
    CHECK([[nodes valueForKeyPath:@"@count.number"] intValue] == 4);
    CHECK([[nodes valueForKey:@"@count"] intValue] == 4);
    CHECK([[nodes valueForKeyPath:@"@sum.number"] isKindOfClass:[NSDecimalNumber class]]);
    CHECK([[nodes valueForKeyPath:@"@sum.number"] doubleValue] == 9.5);
    CHECK([[empty valueForKeyPath:@"@sum.number"] doubleValue] == 0);
    CHECK([empty valueForKeyPath:@"@sum.number"] != nil);
    CHECK([[withNil valueForKeyPath:@"@sum.number"] doubleValue] == 8);
    CHECK([[nodes valueForKeyPath:@"@avg.number"] doubleValue] == 2.375);
    CHECK([empty valueForKeyPath:@"@avg.number"] == nil);
    /* The average divides by the count of the collection, nil members included. */
    CHECK([[withNil valueForKeyPath:@"@avg.number"] doubleValue] == 2);
    CHECK([[nodes valueForKeyPath:@"@min.number"] doubleValue] == 1.5);
    CHECK([[nodes valueForKeyPath:@"@max.number"] doubleValue] == 3);
    CHECK([empty valueForKeyPath:@"@min.number"] == nil);
    CHECK([empty valueForKeyPath:@"@max.number"] == nil);
    CHECK([[withNil valueForKeyPath:@"@min.number"] doubleValue] == 2);
    CHECK([[nodes valueForKeyPath:@"@min.text"] isEqual:@"t0"]);
    CHECK([[nodes valueForKeyPath:@"@max.text"] isEqual:@"t3"]);
    /* The first of equal values is kept. */
    CHECK([nodes valueForKeyPath:@"@max.number"] == [(KeyedNode *)[nodes objectAtIndex:2] number]);
    /* measured, R68: the sum of texts that are no numbers is not a number. */
    CHECK([[[nodes valueForKeyPath:@"@sum.text"] description] isEqual:@"NaN"]);

    /* documented: @min and @max compare with compare:, whatever the values are. */
    NSArray *const ranks = [NSArray arrayWithObjects:rank(2), rank(9), rank(1), nil];
    CHECK([ranks valueForKeyPath:@"@max.self"] == [ranks objectAtIndex:1]);
    CHECK([ranks valueForKeyPath:@"@min.self"] == [ranks objectAtIndex:2]);
    NSArray *const paths = [NSArray arrayWithObjects:[NSIndexPath indexPathWithIndex:4],
                                                     [NSIndexPath indexPathWithIndex:7],
                                                     [NSIndexPath indexPathWithIndex:2], nil];
    CHECK([paths valueForKeyPath:@"@max.self"] == [paths objectAtIndex:1]);
    CHECK([paths valueForKeyPath:@"@min.self"] == [paths objectAtIndex:2]);
    NSArray *const words = [NSArray arrayWithObjects:@"pear", @"apple", @"quince", nil];
    CHECK([[words valueForKeyPath:@"@max.self"] isEqual:@"quince"]);
    CHECK([[words valueForKeyPath:@"@min.self"] isEqual:@"apple"]);
    CHECK([[words valueForKeyPath:@"@max.length"] intValue] == 6);

    /* measured, R68: unions keep the order and leave nil out; distinct ones have each value once.
     */
    CHECK([joined([nodes valueForKeyPath:@"@unionOfObjects.number"]) isEqual:@"1.5233"]);
    CHECK([joined([withNil valueForKeyPath:@"@unionOfObjects.number"]) isEqual:@"233"]);
    CHECK([[empty valueForKeyPath:@"@unionOfObjects.number"] count] == 0);
    id distinct = [nodes valueForKeyPath:@"@distinctUnionOfObjects.number"];
    CHECK([distinct isKindOfClass:[NSArray class]] && [distinct count] == 3);
    CHECK([joined([nodes valueForKeyPath:@"@unionOfArrays.other"]) isEqual:@"01122334"]);
    CHECK([joined([withNil valueForKeyPath:@"@unionOfArrays.other"]) isEqual:@"122334"]);
    distinct = [nodes valueForKeyPath:@"@distinctUnionOfArrays.other"];
    CHECK([distinct count] == 5);
    CHECK([[empty valueForKeyPath:@"@distinctUnionOfArrays.other"] count] == 0);
    CHECK([joined([nodes valueForKeyPath:@"@unionOfSets.other"]) isEqual:@"01122334"]);
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [nodes valueForKeyPath:@"@unionOfArrays.number"];
    }));
    NSArray *const sets = [NSArray arrayWithObjects:set_of(@"ab"), set_of(@"bc"), nil];
    distinct = [sets valueForKeyPath:@"@distinctUnionOfSets.self"];
    CHECK([[NSSet setWithArray:distinct] isEqual:set_of(@"abc")] && [distinct count] == 3);

    /* measured, R68: an operator without a path is a key of the collection itself. */
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [nodes valueForKeyPath:@"@sum"];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [nodes valueForKey:@"@unionOfObjects"];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [nodes valueForKeyPath:@"@"];
    }));
    /* assumed (entry at-name-without-path): so a method of the collection answers. */
    CHECK([nodes valueForKey:@"@lastObject"] == [nodes lastObject]);
    CHECK([nodes valueForKeyPath:@"@firstObject"] == [nodes objectAtIndex:0]);
    CHECK([[NSSet setWithObject:@"only"] valueForKey:@"@anyObject"] == (id) @"only");
    /* measured, R68: an unknown operator with a path raises NSInvalidArgumentException. */
    NSException *const exception = raised_by(^{
      [nodes valueForKeyPath:@"@bogus.number"];
    });
    CHECK([[exception name] isEqual:NSInvalidArgumentException]);
    CHECK([[exception reason]
        hasSuffix:@" valueForKeyPath:]: this class does not implement the bogus operation."]);

    /* measured, R68 (container cases): sets and ordered sets. */
    NSSet *const set = [NSSet setWithArray:nodes];
    NSOrderedSet *const ordered = [NSOrderedSet orderedSetWithArray:nodes];
    CHECK([[set valueForKeyPath:@"@count"] intValue] == 4);
    CHECK([[set valueForKeyPath:@"@sum.number"] doubleValue] == 9.5);
    CHECK([[set valueForKeyPath:@"@avg.number"] doubleValue] == 2.375);
    CHECK([[set valueForKeyPath:@"@min.number"] doubleValue] == 1.5);
    CHECK([[set valueForKeyPath:@"@max.text"] isEqual:@"t3"]);
    CHECK([[NSSet set] valueForKeyPath:@"@avg.number"] == nil);
    CHECK([[[NSSet set] valueForKeyPath:@"@sum.number"] doubleValue] == 0);
    distinct = [set valueForKeyPath:@"@distinctUnionOfObjects.number"];
    CHECK([distinct isKindOfClass:[NSSet class]] && [distinct count] == 3);
    CHECK([[set valueForKeyPath:@"@distinctUnionOfArrays.other"] count] == 5);
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [set valueForKeyPath:@"@unionOfObjects.number"];
    }));
    CHECK([[ordered valueForKeyPath:@"@count"] intValue] == 4);
    CHECK([[ordered valueForKeyPath:@"@sum.number"] doubleValue] == 9.5);
    CHECK([[ordered valueForKeyPath:@"@avg.number"] doubleValue] == 2.375);
    CHECK([[ordered valueForKeyPath:@"@min.text"] isEqual:@"t0"]);
    CHECK([[ordered valueForKeyPath:@"@max.number"] doubleValue] == 3);
    CHECK([[NSOrderedSet orderedSet] valueForKeyPath:@"@max.number"] == nil);
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [ordered valueForKeyPath:@"@unionOfObjects.number"];
    }));
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [ordered valueForKeyPath:@"@distinctUnionOfObjects.number"];
    }));
}

static void collections(void)
{
    KeyedNode *const one = node(@"t", 1);
    KeyedNode *const two = node(@"t", 2);
    KeyedNode *const blank = [[[KeyedNode alloc] init] autorelease];
    NSArray *const array = [NSArray arrayWithObjects:one, blank, two, nil];
    id values;

    /* measured, R68 (array, set, ordered-set): an array keeps NSNull for nil; a set and an ordered
       set leave nil out and hold equal values once. */
    values = [array valueForKey:@"text"];
    CHECK([values isKindOfClass:[NSArray class]] && [values count] == 3);
    CHECK([[values objectAtIndex:0] isEqual:@"t"] && [values objectAtIndex:1] == [NSNull null]);
    CHECK([[[NSArray array] valueForKey:@"text"] count] == 0);
    values = [[NSSet setWithArray:array] valueForKey:@"text"];
    CHECK([values isKindOfClass:[NSSet class]] && [values isEqual:[NSSet setWithObject:@"t"]]);
    values = [[NSOrderedSet orderedSetWithArray:array] valueForKey:@"number"];
    CHECK([values isKindOfClass:[NSOrderedSet class]] && [values count] == 2);
    CHECK([[values objectAtIndex:0] intValue] == 1 && [[values objectAtIndex:1] intValue] == 2);
    CHECK([joined([array valueForKeyPath:@"text.length"]) hasPrefix:@"1"]);
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [array valueForKey:@"missing"];
    }));
    /* documented: setValue:forKey: on a collection sets every member. */
    [array setValue:@"all" forKey:@"text"];
    CHECK([one.text isEqual:@"all"] && [blank.text isEqual:@"all"]);
    [[NSSet setWithObject:one] setValue:@"set" forKey:@"text"];
    CHECK([one.text isEqual:@"set"]);
    [[NSOrderedSet orderedSetWithObject:one] setValue:@"ordered" forKey:@"text"];
    CHECK([one.text isEqual:@"ordered"]);

    /* measured, R68 (dictionary): a key is an entry, @name is the dictionary's own key, and a key
       path walks into the entries. */
    NSDictionary *const inner = [NSDictionary dictionaryWithObject:@"deep" forKey:@"leaf"];
    NSMutableDictionary *const dictionary =
        [NSMutableDictionary dictionaryWithObjectsAndKeys:@"mine", @"count", inner, @"in", nil];
    CHECK([[dictionary valueForKey:@"count"] isEqual:@"mine"]);
    CHECK([dictionary valueForKey:@"missing"] == nil);
    CHECK([[dictionary valueForKey:@"@count"] intValue] == 2);
    CHECK([[dictionary valueForKeyPath:@"@count"] intValue] == 2);
    CHECK([[dictionary valueForKeyPath:@"in.leaf"] isEqual:@"deep"]);
    CHECK([[dictionary valueForKeyPath:@"in.@count"] intValue] == 1);
    CHECK([[dictionary valueForKey:@"@allKeys"] count] == 2);
    /* assumed (entry at-name-without-path): the same through valueForKeyPath:. */
    CHECK([[dictionary valueForKeyPath:@"@allKeys"] count] == 2);
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [dictionary valueForKeyPath:@"@sum.leaf"];
    }));
    [dictionary setValue:@"new" forKey:@"added"];
    CHECK([[dictionary objectForKey:@"added"] isEqual:@"new"]);
    [dictionary setValue:nil forKey:@"added"];
    CHECK([dictionary objectForKey:@"added"] == nil);
}

#pragma mark Instance variables and their objects

static int counted_gone;

@interface KeyedCounted : NSObject
@end

@implementation KeyedCounted

- (void)dealloc
{
    counted_gone++;
    [super dealloc];
}

@end

@interface KeyedOwner : NSObject {
  @public
    id held;
}
@end

@implementation KeyedOwner

- (void)dealloc
{
    [held release];
    [super dealloc];
}

@end

static void variable_ownership(void)
{
    KeyedOwner *const owner = [[[KeyedOwner alloc] init] autorelease];
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    KeyedCounted *first = [[KeyedCounted alloc] init];
    KeyedCounted *second = [[KeyedCounted alloc] init];

    /* A set retains the new value and releases the old one. */
    counted_gone = 0;
    [owner setValue:first forKey:@"held"];
    [first release];
    CHECK(counted_gone == 0 && owner->held == first);
    [owner setValue:second forKey:@"held"];
    [pool drain];
    CHECK(counted_gone == 1 && owner->held == second);
    [second release];
    CHECK(counted_gone == 1);

    /* A read gives a reference of its own: the value outlives a set that follows. */
    pool = [[NSAutoreleasePool alloc] init];
    id const read = [owner valueForKey:@"held"];
    CHECK(read == second);
    [owner setValue:nil forKey:@"held"];
    CHECK(counted_gone == 1);
    CHECK([read retainCount] == 1);
    [pool drain];
    CHECK(counted_gone == 2 && owner->held == nil);

    /* A class made at run time records nothing about its variable; it is strong there too, as
       the runtime's own object_setIvarWithStrongDefault has it (documented for both). */
    Class const grown = objc_allocateClassPair([NSObject class], "KeyedGrown", 0);
    class_addIvar(grown, "held", sizeof(id), 3, "@");
    objc_registerClassPair(grown);
    Ivar const variable = class_getInstanceVariable(grown, "held");
    id const keeper = [[grown alloc] init];

    pool = [[NSAutoreleasePool alloc] init];
    first = [[KeyedCounted alloc] init];
    second = [[KeyedCounted alloc] init];
    counted_gone = 0;
    [keeper setValue:first forKey:@"held"];
    [first release];
    [pool drain];
    CHECK(counted_gone == 0 && object_getIvar(keeper, variable) == first);
    /* The runtime's set releases what key-value coding stored, and the other way round. */
    object_setIvarWithStrongDefault(keeper, variable, second);
    [second release];
    CHECK(counted_gone == 1 && object_getIvar(keeper, variable) == second);
    pool = [[NSAutoreleasePool alloc] init];
    CHECK([keeper valueForKey:@"held"] == second);
    [keeper setValue:nil forKey:@"held"];
    CHECK(counted_gone == 1);
    [pool drain];
    CHECK(counted_gone == 2 && object_getIvar(keeper, variable) == nil);
    [keeper release];
    objc_disposeClassPair(grown);
}

#pragma mark Collection proxies

static void reading_proxies(void)
{
    NSArray *const countAndObject =
        [NSArray arrayWithObjects:@"countOfItems", @"objectInItemsAtIndex:", nil];
    KeyedHolder *holder = made(countAndObject);
    id proxy = [holder valueForKey:@"items"];
    id buffer[3];

    /* measured, R68 (collection-get, array-proxy). */
    CHECK(is_class(proxy, "NSKeyValueArray"));
    CHECK([proxy isKindOfClass:[NSArray class]]);
    CHECK([proxy count] == 3);
    CHECK([[proxy objectAtIndex:1] isEqual:@"b"]);
    CHECK([joined(proxy) isEqual:@"abc"]);
    CHECK([proxy isEqual:[NSArray arrayWithObjects:@"a", @"b", @"c", nil]]);
    [proxy getObjects:buffer range:NSMakeRange(1, 2)];
    CHECK(buffer[0] == (id) @"b" && buffer[1] == (id) @"c");
    CHECK(
        [joined([proxy objectsAtIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)]])
            isEqual:@"ab"]);
    CHECK([proxy indexOfObject:@"c"] == 2);
    CHECK([proxy lastObject] == (id) @"c");
    id *const into = buffer;
    CHECK(raises_named(NSRangeException, ^{
      [proxy getObjects:into range:NSMakeRange(2, 2)];
    }));
    CHECK(raises_named(NSRangeException, ^{
      [proxy objectsAtIndexes:[NSIndexSet indexSetWithIndex:3]];
    }));
    /* The proxy shows the object as it is now. */
    [holder->backing addObject:@"d"];
    CHECK([proxy count] == 4);
    /* measured, R68 (same-proxy-twice): the same proxy while it is alive. */
    CHECK([holder valueForKey:@"items"] == proxy);

    holder = made([NSArray arrayWithObjects:@"countOfItems", @"itemsAtIndexes:", nil]);
    proxy = [holder valueForKey:@"items"];
    CHECK(is_class(proxy, "NSKeyValueArray"));
    CHECK([joined(proxy) isEqual:@"abc"] && [[proxy objectAtIndex:2] isEqual:@"c"]);
    [proxy getObjects:buffer range:NSMakeRange(0, 3)];
    CHECK(buffer[2] == (id) @"c");

    holder = made([NSArray
        arrayWithObjects:@"countOfItems", @"objectInItemsAtIndex:", @"getItems:range:", nil]);
    proxy = [holder valueForKey:@"items"];
    [notes removeAllObjects];
    [proxy getObjects:buffer range:NSMakeRange(0, 3)];
    CHECK([notes_taken() isEqual:@"getRange(0,3)"] && buffer[0] == (id) @"a");

    holder = made([NSArray
        arrayWithObjects:@"countOfItems", @"indexInItemsOfObject:", @"objectInItemsAtIndex:", nil]);
    proxy = [holder valueForKey:@"items"];
    CHECK(is_class(proxy, "NSKeyValueOrderedSet"));
    CHECK([proxy isKindOfClass:[NSOrderedSet class]]);
    CHECK([proxy count] == 3 && [proxy indexOfObject:@"b"] == 1);
    CHECK([proxy indexOfObject:@"z"] == NSNotFound);
    CHECK([[proxy objectAtIndex:0] isEqual:@"a"]);
    CHECK([proxy containsObject:@"c"]);

    holder = made(
        [NSArray arrayWithObjects:@"countOfItems", @"enumeratorOfItems", @"memberOfItems:", nil]);
    proxy = [holder valueForKey:@"items"];
    CHECK(is_class(proxy, "NSKeyValueSet"));
    CHECK([proxy isKindOfClass:[NSSet class]]);
    CHECK([proxy count] == 3 && [proxy member:@"a"] != nil && [proxy member:@"z"] == nil);
    CHECK([proxy isEqual:set_of(@"abc")]);

    /* measured, R68: the array accessors win over the set ones; a getter wins over both; countOf
       alone is nothing. */
    holder = made([NSArray arrayWithObjects:@"countOfItems", @"objectInItemsAtIndex:",
                                            @"enumeratorOfItems", @"memberOfItems:", nil]);
    CHECK(is_class([holder valueForKey:@"items"], "NSKeyValueArray"));
    holder =
        made([NSArray arrayWithObjects:@"countOfItems", @"objectInItemsAtIndex:", @"items", nil]);
    CHECK([holder valueForKey:@"items"] == holder->backing);
    holder = made([NSArray arrayWithObjects:@"countOfItems", @"enumeratorOfItems", nil]);
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [holder valueForKey:@"items"];
    }));
    /* measured, R68 (array-and-ivar): the proxy comes before an instance variable. */
    holder = made(
        [NSArray arrayWithObjects:@"countOfItems", @"objectInItemsAtIndex:", @"ivar:_items", nil]);
    CHECK(is_class([holder valueForKey:@"items"], "NSKeyValueArray"));
}

static void proxy_lifetime(void)
{
    NSArray *const reading =
        [NSArray arrayWithObjects:@"countOfItems", @"objectInItemsAtIndex:", nil];
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    KeyedHolder *holder;
    id proxy, second;
    int before = holders_gone;

    /* An object that gave out proxies is freed like any other. */
    holder = [made(reading) retain];
    (void)[holder valueForKey:@"items"];
    (void)[holder mutableArrayValueForKey:@"items"];
    (void)[holder mutableSetValueForKey:@"items"];
    (void)[holder mutableOrderedSetValueForKey:@"items"];
    [holder release];
    CHECK(holders_gone == before);
    [pool drain];
    CHECK(holders_gone == before + 1);

    /* measured, R68 (retains-owner): a proxy keeps its object alive. */
    pool = [[NSAutoreleasePool alloc] init];
    before = holders_gone;
    holder = made(reading);
    proxy = [[holder valueForKey:@"items"] retain];
    second = [[holder mutableArrayValueForKey:@"items"] retain];
    CHECK([holder mutableArrayValueForKey:@"items"] == second);
    CHECK(proxy != second);
    [pool drain];
    CHECK(holders_gone == before);
    /* Reading through the second proxy asks for the first one again, into this pool. */
    pool = [[NSAutoreleasePool alloc] init];
    CHECK([proxy count] == 3 && [second count] == 3);
    [pool drain];
    [proxy release];
    CHECK(holders_gone == before);
    [second release];
    CHECK(holders_gone == before + 1);

    /* After a proxy is gone a new one is made, and it works. */
    pool = [[NSAutoreleasePool alloc] init];
    holder = [made(reading) retain];
    [pool drain];
    for (int round = 0; round < 3; round++) {
        pool = [[NSAutoreleasePool alloc] init];
        proxy = [holder valueForKey:@"items"];
        CHECK([proxy count] == 3 && [holder valueForKey:@"items"] == proxy);
        [pool drain];
    }
    [holder release];
}

struct sharing {
    KeyedHolder *holder;
    id proxy;
    atomic_int different;
};

static void *share_proxy(void *context)
{
    struct sharing *const sharing = context;

    for (int i = 0; i < 2000; i++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

        if ([sharing->holder valueForKey:@"items"] != sharing->proxy)
            atomic_fetch_add(&sharing->different, 1);
        /* A proxy nobody else holds: made and freed by several threads at once. */
        if ([[sharing->holder mutableArrayValueForKey:@"items"] count] != 3)
            atomic_fetch_add(&sharing->different, 1);
        [pool drain];
    }
    return NULL;
}

static void proxy_threads(void)
{
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
    struct sharing sharing;
    pthread_t threads[8];
    int started = 0;

    sharing.holder =
        made([NSArray arrayWithObjects:@"countOfItems", @"objectInItemsAtIndex:", nil]);
    sharing.proxy = [sharing.holder valueForKey:@"items"];
    atomic_init(&sharing.different, 0);
    atomic_store(&quiet, true);
    for (int i = 0; i < 8; i++)
        started += pthread_create(&threads[i], NULL, share_proxy, &sharing) == 0;
    for (int i = 0; i < started; i++)
        pthread_join(threads[i], NULL);
    atomic_store(&quiet, false);
    CHECK(started == 8);
    CHECK(atomic_load(&sharing.different) == 0);
    [pool drain];
}

static id backing_of(KeyedHolder *holder)
{
    return holder->backing;
}

static id variable_of(KeyedHolder *holder)
{
    return object_getIvar(holder, variable_named(holder, @"_items"));
}

/* Every change a mutable array takes, with what the object holds after each. */
static void drive_array(KeyedHolder *holder, id (*contents)(KeyedHolder *))
{
    NSMutableArray *const proxy = [holder mutableArrayValueForKey:@"items"];
    NSIndexSet *const firstTwo = [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)];

    CHECK([proxy count] == 3);
    CHECK([joined(proxy) isEqual:@"abc"]);
    [proxy addObject:@"x"];
    CHECK([joined(contents(holder)) isEqual:@"abcx"]);
    [proxy insertObject:@"y" atIndex:0];
    CHECK([joined(contents(holder)) isEqual:@"yabcx"]);
    [proxy insertObjects:[NSArray arrayWithObjects:@"m", @"n", nil] atIndexes:firstTwo];
    CHECK([joined(contents(holder)) isEqual:@"mnyabcx"]);
    [proxy addObjectsFromArray:[NSArray arrayWithObjects:@"p", @"q", nil]];
    CHECK([joined(contents(holder)) isEqual:@"mnyabcxpq"]);
    [proxy replaceObjectAtIndex:0 withObject:@"z"];
    CHECK([joined(contents(holder)) isEqual:@"znyabcxpq"]);
    [proxy replaceObjectsAtIndexes:firstTwo withObjects:[NSArray arrayWithObjects:@"r", @"s", nil]];
    CHECK([joined(contents(holder)) isEqual:@"rsyabcxpq"]);
    [proxy exchangeObjectAtIndex:0 withObjectAtIndex:1];
    CHECK([joined(contents(holder)) isEqual:@"sryabcxpq"]);
    [proxy removeObjectAtIndex:0];
    CHECK([joined(contents(holder)) isEqual:@"ryabcxpq"]);
    [proxy removeObjectsAtIndexes:firstTwo];
    CHECK([joined(contents(holder)) isEqual:@"abcxpq"]);
    [proxy removeLastObject];
    CHECK([joined(contents(holder)) isEqual:@"abcxp"]);
    [proxy removeObject:@"b"];
    CHECK([joined(contents(holder)) isEqual:@"acxp"]);
    CHECK([[proxy objectAtIndex:1] isEqual:@"c"] && [proxy count] == 4);
    /* measured, R68: counts that differ and an index past the end raise. */
    CHECK(raised_by(^{
            [proxy insertObjects:[NSArray arrayWithObject:@"one"] atIndexes:firstTwo];
          }) != nil);
    CHECK(raises_named(NSRangeException, ^{
      [proxy insertObject:@"far" atIndex:99];
    }));
    CHECK([joined(contents(holder)) isEqual:@"acxp"]);
    [proxy setArray:[NSArray arrayWithObjects:@"1", @"2", nil]];
    CHECK([joined(contents(holder)) isEqual:@"12"]);
    [proxy removeAllObjects];
    CHECK([contents(holder) count] == 0);
    CHECK([holder mutableArrayValueForKey:@"items"] == proxy);
}

static void mutable_arrays(void)
{
    NSArray *const reading =
        [NSArray arrayWithObjects:@"countOfItems", @"objectInItemsAtIndex:", nil];
    KeyedHolder *holder;
    id proxy;

    /* measured, R68 (mutable-array): the class of the proxy for each set of accessors. */
    holder = made([reading
        arrayByAddingObjectsFromArray:[NSArray
                                          arrayWithObjects:@"insertObject:inItemsAtIndex:",
                                                           @"removeObjectFromItemsAtIndex:", nil]]);
    CHECK(is_class([holder mutableArrayValueForKey:@"items"], "NSKeyValueFastMutableArray1"));
    drive_array(holder, backing_of);

    holder = made([reading
        arrayByAddingObjectsFromArray:
            [NSArray
                arrayWithObjects:@"insertObject:inItemsAtIndex:", @"removeObjectFromItemsAtIndex:",
                                 @"replaceObjectInItemsAtIndex:withObject:", nil]]);
    proxy = [holder mutableArrayValueForKey:@"items"];
    [notes removeAllObjects];
    [proxy replaceObjectAtIndex:0 withObject:@"z"];
    CHECK([notes_taken() isEqual:@"replaceObjectIn(0)"]);
    drive_array(
        made([reading
            arrayByAddingObjectsFromArray:
                [NSArray arrayWithObjects:@"insertObject:inItemsAtIndex:",
                                          @"removeObjectFromItemsAtIndex:",
                                          @"replaceObjectInItemsAtIndex:withObject:", nil]]),
        backing_of);

    holder = made([reading
        arrayByAddingObjectsFromArray:[NSArray arrayWithObjects:@"insertItems:atIndexes:",
                                                                @"removeItemsAtIndexes:", nil]]);
    proxy = [holder mutableArrayValueForKey:@"items"];
    CHECK(is_class(proxy, "NSKeyValueFastMutableArray1"));
    [notes removeAllObjects];
    [proxy addObject:@"x"];
    [proxy removeObjectAtIndex:3];
    /* measured, R68: without the one-object forms the index-set forms are used. */
    CHECK([notes_taken() isEqual:@"countOf insertItems(1) removeItemsAt(1)"]);
    drive_array(holder, backing_of);

    holder = made([reading
        arrayByAddingObjectsFromArray:[NSArray arrayWithObjects:@"insertItems:atIndexes:",
                                                                @"removeItemsAtIndexes:",
                                                                @"replaceItemsAtIndexes:withItems:",
                                                                nil]]);
    proxy = [holder mutableArrayValueForKey:@"items"];
    [notes removeAllObjects];
    [proxy replaceObjectAtIndex:0 withObject:@"a"];
    CHECK([notes_taken() isEqual:@"replaceItemsAt(1)"]);
    drive_array(holder, backing_of);

    /* measured, R68 (setter-and-indexed): no reading accessors, so the value is read by its key. */
    holder = made([NSArray arrayWithObjects:@"items", @"setItems:", @"insertObject:inItemsAtIndex:",
                                            @"removeObjectFromItemsAtIndex:", nil]);
    CHECK(is_class([holder mutableArrayValueForKey:@"items"], "NSKeyValueFastMutableArray2"));
    drive_array(holder, backing_of);

    /* measured, R68 (setter, insert-only-and-setter): a changed copy is set. */
    holder = made([NSArray arrayWithObjects:@"items", @"setItems:", nil]);
    proxy = [holder mutableArrayValueForKey:@"items"];
    CHECK(is_class(proxy, "NSKeyValueSlowMutableArray"));
    [notes removeAllObjects];
    [proxy addObject:@"x"];
    CHECK([notes_taken() isEqual:@"items setItems:(4)"]);
    [proxy removeLastObject];
    drive_array(holder, backing_of);
    holder = made(
        [NSArray arrayWithObjects:@"items", @"setItems:", @"insertObject:inItemsAtIndex:", nil]);
    CHECK(is_class([holder mutableArrayValueForKey:@"items"], "NSKeyValueSlowMutableArray"));

    /* measured, R68 (ivar): the collection in the variable is changed in place. */
    holder = made([NSArray arrayWithObject:@"ivar:_items"]);
    proxy = [holder mutableArrayValueForKey:@"items"];
    CHECK(is_class(proxy, "NSKeyValueIvarMutableArray"));
    /* measured, R68 (nil-ivar): an empty variable gets a new array. */
    CHECK([proxy count] == 0);
    [proxy addObject:@"x"];
    CHECK([joined(variable_of(holder)) isEqual:@"x"]);
    NSMutableArray *const stored = [NSMutableArray arrayWithObjects:@"a", @"b", @"c", nil];
    object_setIvarWithStrongDefault(holder, variable_named(holder, @"_items"), stored);
    drive_array(holder, variable_of);
    CHECK(variable_of(holder) == stored);
    /* measured, R68 (immutable-in-ivar): what is in the variable is not replaced. */
    object_setIvarWithStrongDefault(holder, variable_named(holder, @"_items"),
                                    [NSArray arrayWithObject:@"a"]);
    CHECK(raised_by(^{
            [[holder mutableArrayValueForKey:@"items"] addObject:@"x"];
          }) != nil);
    CHECK([variable_of(holder) count] == 1);

    /* documented; assumed against a Mac (entry ivar-proxy-with-getter): a getter does not keep
       the variable from being used, a setter does. */
    holder = made([NSArray arrayWithObjects:@"items", @"ivar:_items", nil]);
    CHECK(is_class([holder mutableArrayValueForKey:@"items"], "NSKeyValueIvarMutableArray"));
    holder = made([NSArray arrayWithObjects:@"setItems:", @"ivar:_items", nil]);
    CHECK(is_class([holder mutableArrayValueForKey:@"items"], "NSKeyValueSlowMutableArray"));

    /* measured, R68 (ivar-without-access, getter-only, nothing): the proxy is made; using it
       raises for the key. */
    holder = made([NSArray arrayWithObjects:@"ivar:_items", @"no-ivars", nil]);
    proxy = [holder mutableArrayValueForKey:@"items"];
    CHECK(is_class(proxy, "NSKeyValueSlowMutableArray"));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [proxy count];
    }));
    holder = made([NSArray arrayWithObject:@"items"]);
    proxy = [holder mutableArrayValueForKey:@"items"];
    CHECK([proxy count] == 3);
    NSException *exception = raised_by(^{
      [proxy addObject:@"x"];
    });
    CHECK([[exception name] isEqual:NSUndefinedKeyException]);
    CHECK([[exception reason] rangeOfString:@"setValue:forUndefinedKey:"].location != NSNotFound);
    CHECK([joined(holder->backing) isEqual:@"abc"]);
    holder = made([NSArray array]);
    proxy = [holder mutableArrayValueForKey:@"items"];
    CHECK(is_class(proxy, "NSKeyValueSlowMutableArray"));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [proxy addObject:@"x"];
    }));

    /* measured, R68 (nil-value-with-setter). */
    holder = made([NSArray arrayWithObjects:@"items", @"setItems:", nil]);
    [holder->backing release];
    holder->backing = nil;
    proxy = [holder mutableArrayValueForKey:@"items"];
    CHECK(raises_named(NSInternalInconsistencyException, ^{
      [proxy count];
    }));

    /* A key with no UTF-8 form: a proxy, and the undefined-key exception when it is used. */
    unichar const half = 0xD800;
    NSString *const broken = [NSString stringWithCharacters:&half length:1];
    holder = made([NSArray array]);
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [[holder mutableArrayValueForKey:broken] addObject:@"x"];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [[holder mutableSetValueForKey:broken] addObject:@"x"];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [[holder mutableOrderedSetValueForKey:broken] addObject:@"x"];
    }));
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [holder mutableArrayValueForKey:nothing];
    }));

    /* measured, R68 (key-path). */
    KeyedNode *const outer = node(@"outer", 0);
    KeyedNode *const inner = node(@"inner", 0);
    outer.next = inner;
    inner.other = [NSMutableArray array];
    [[outer mutableArrayValueForKeyPath:@"next.other"] addObject:@"x"];
    CHECK([joined(inner.other) isEqual:@"x"]);
    outer.next = nil;
    CHECK([outer mutableArrayValueForKeyPath:@"next.other"] == nil);
}

static void drive_set(KeyedHolder *holder, id (*contents)(KeyedHolder *))
{
    NSMutableSet *const proxy = [holder mutableSetValueForKey:@"items"];

#define HOLDS(letters) [members_of(contents(holder)) isEqual:set_of(letters)]
    CHECK([proxy count] == 3 && [proxy member:@"a"] != nil && [proxy member:@"x"] == nil);
    CHECK([proxy isEqual:set_of(@"abc")]);
    [proxy addObject:@"x"];
    CHECK(HOLDS(@"abcx"));
    [proxy addObject:@"x"];
    CHECK(HOLDS(@"abcx") && [contents(holder) count] == 4);
    [proxy addObjectsFromArray:[NSArray arrayWithObjects:@"p", @"q", nil]];
    CHECK(HOLDS(@"abcxpq"));
    [proxy unionSet:set_of(@"u")];
    CHECK(HOLDS(@"abcxpqu"));
    [proxy minusSet:set_of(@"u")];
    CHECK(HOLDS(@"abcxpq"));
    [proxy intersectSet:set_of(@"xa")];
    CHECK(HOLDS(@"ax"));
    [proxy removeObject:@"x"];
    CHECK(HOLDS(@"a"));
    [proxy removeObject:@"never"];
    CHECK(HOLDS(@"a"));
    [proxy setSet:set_of(@"1a2")];
    CHECK(HOLDS(@"12a"));
    [proxy removeAllObjects];
    CHECK([contents(holder) count] == 0);
#undef HOLDS
}

static void mutable_sets(void)
{
    NSArray *const reading =
        [NSArray arrayWithObjects:@"countOfItems", @"enumeratorOfItems", @"memberOfItems:", nil];
    KeyedHolder *holder;
    id proxy;

    /* measured, R68 (mutable-set). */
    holder = made([reading
        arrayByAddingObjectsFromArray:[NSArray arrayWithObjects:@"addItemsObject:",
                                                                @"removeItemsObject:", nil]]);
    proxy = [holder mutableSetValueForKey:@"items"];
    CHECK(is_class(proxy, "NSKeyValueFastMutableSet1"));
    [notes removeAllObjects];
    [proxy unionSet:set_of(@"a")];
    [proxy minusSet:set_of(@"z")];
    CHECK([notes_taken() isEqual:@"addItemsObject removeItemsObject"]);
    drive_set(holder, backing_of);

    holder = made([reading
        arrayByAddingObjectsFromArray:[NSArray
                                          arrayWithObjects:@"addItems:", @"removeItems:", nil]]);
    proxy = [holder mutableSetValueForKey:@"items"];
    CHECK(is_class(proxy, "NSKeyValueFastMutableSet1"));
    [notes removeAllObjects];
    [proxy addObject:@"a"];
    [proxy removeObject:@"z"];
    CHECK([notes_taken() isEqual:@"addItems(1) removeItems(1)"]);
    drive_set(holder, backing_of);

    holder = made([reading
        arrayByAddingObjectsFromArray:[NSArray arrayWithObjects:@"addItemsObject:",
                                                                @"removeItemsObject:", @"addItems:",
                                                                @"removeItems:", @"intersectItems:",
                                                                @"setItems:", nil]]);
    proxy = [holder mutableSetValueForKey:@"items"];
    [notes removeAllObjects];
    [proxy addObject:@"a"];
    [proxy unionSet:set_of(@"a")];
    [proxy minusSet:set_of(@"z")];
    [proxy intersectSet:set_of(@"abc")];
    [proxy setSet:set_of(@"abc")];
    CHECK([notes_taken()
        isEqual:@"addItemsObject addItems(1) removeItems(1) intersectItems(3) setItems:(3)"]);
    drive_set(holder, backing_of);

    /* Add and remove accessors without the reading ones: the value is read by its key. */
    holder =
        made([NSArray arrayWithObjects:@"itemSet", @"addItemsObject:", @"removeItemsObject:", nil]);
    CHECK(is_class([holder mutableSetValueForKey:@"items"], "NSKeyValueFastMutableSet2"));
    drive_set(holder, backing_of);

    holder = made([NSArray arrayWithObjects:@"itemSet", @"setItems:", nil]);
    CHECK(is_class([holder mutableSetValueForKey:@"items"], "NSKeyValueSlowMutableSet"));
    drive_set(holder, backing_of);
    holder = made([NSArray arrayWithObjects:@"itemSet", @"addItemsObject:", @"setItems:", nil]);
    CHECK(is_class([holder mutableSetValueForKey:@"items"], "NSKeyValueSlowMutableSet"));

    holder = made([NSArray arrayWithObject:@"ivar:_items"]);
    proxy = [holder mutableSetValueForKey:@"items"];
    CHECK(is_class(proxy, "NSKeyValueIvarMutableSet"));
    CHECK([proxy count] == 0);
    [proxy addObject:@"x"];
    CHECK([variable_of(holder) isEqual:set_of(@"x")]);
    object_setIvarWithStrongDefault(holder, variable_named(holder, @"_items"),
                                    [NSMutableSet setWithSet:set_of(@"abc")]);
    drive_set(holder, variable_of);

    /* measured, R68 (nothing): reading raises for the get, setSet: for the set. */
    holder = made([NSArray array]);
    proxy = [holder mutableSetValueForKey:@"items"];
    CHECK(is_class(proxy, "NSKeyValueSlowMutableSet"));
    NSException *exception = raised_by(^{
      [proxy addObject:@"x"];
    });
    CHECK([[exception reason] rangeOfString:@"valueForUndefinedKey:"].location != NSNotFound);
    exception = raised_by(^{
      [proxy setSet:set_of(@"a")];
    });
    CHECK([[exception name] isEqual:NSUndefinedKeyException]);
    CHECK([[exception reason] rangeOfString:@"setValue:forUndefinedKey:"].location != NSNotFound);
}

static void drive_ordered(KeyedHolder *holder, id (*contents)(KeyedHolder *))
{
    NSMutableOrderedSet *const proxy = [holder mutableOrderedSetValueForKey:@"items"];
    id buffer[2];

    CHECK([proxy count] == 3 && [proxy indexOfObject:@"b"] == 1);
    CHECK([[proxy objectAtIndex:2] isEqual:@"c"]);
    [proxy getObjects:buffer range:NSMakeRange(1, 2)];
    CHECK([buffer[0] isEqual:@"b"] && [buffer[1] isEqual:@"c"]);
    [proxy addObject:@"x"];
    CHECK([joined(contents(holder)) isEqual:@"abcx"]);
    [proxy addObjectsFromArray:[NSArray arrayWithObjects:@"p", @"q", nil]];
    CHECK([joined(contents(holder)) isEqual:@"abcxpq"]);
    [proxy unionSet:set_of(@"u")];
    CHECK([joined(contents(holder)) isEqual:@"abcxpqu"]);
    [proxy minusSet:set_of(@"u")];
    CHECK([joined(contents(holder)) isEqual:@"abcxpq"]);
    [proxy intersectSet:set_of(@"xa")];
    CHECK([joined(contents(holder)) isEqual:@"ax"]);
    [proxy removeObject:@"x"];
    [proxy removeObject:@"never"];
    CHECK([joined(contents(holder)) isEqual:@"a"]);
    [proxy insertObject:@"y" atIndex:0];
    CHECK([joined(contents(holder)) isEqual:@"ya"]);
    [proxy insertObjects:[NSArray arrayWithObjects:@"m", @"n", nil]
               atIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)]];
    CHECK([joined(contents(holder)) isEqual:@"mnya"]);
    [proxy replaceObjectAtIndex:0 withObject:@"z"];
    CHECK([joined(contents(holder)) isEqual:@"znya"]);
    [proxy exchangeObjectAtIndex:0 withObjectAtIndex:3];
    CHECK([joined(contents(holder)) isEqual:@"anyz"]);
    [proxy removeObjectsAtIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(1, 2)]];
    CHECK([joined(contents(holder)) isEqual:@"az"]);
    [proxy removeObjectAtIndex:[proxy count] - 1];
    CHECK([joined(contents(holder)) isEqual:@"a"]);
    [proxy removeAllObjects];
    CHECK([contents(holder) count] == 0);
}

static void mutable_ordered_sets(void)
{
    NSArray *const reading = [NSArray
        arrayWithObjects:@"countOfItems", @"objectInItemsAtIndex:", @"indexInItemsOfObject:", nil];
    KeyedHolder *holder;
    id proxy;

    /* measured, R68 (mutable-ordered-set). */
    holder = made([reading
        arrayByAddingObjectsFromArray:[NSArray
                                          arrayWithObjects:@"insertObject:inItemsAtIndex:",
                                                           @"removeObjectFromItemsAtIndex:", nil]]);
    CHECK(is_class([holder mutableOrderedSetValueForKey:@"items"],
                   "NSKeyValueFastMutableOrderedSet1"));
    drive_ordered(holder, backing_of);

    holder = made([reading
        arrayByAddingObjectsFromArray:[NSArray arrayWithObjects:@"insertItems:atIndexes:",
                                                                @"removeItemsAtIndexes:", nil]]);
    proxy = [holder mutableOrderedSetValueForKey:@"items"];
    [notes removeAllObjects];
    [proxy insertObject:@"x" atIndex:0];
    [proxy removeObjectAtIndex:0];
    CHECK([notes_taken() isEqual:@"insertItems(1) removeItemsAt(1)"]);
    drive_ordered(holder, backing_of);

    holder = made([NSArray arrayWithObjects:@"itemOrdered", @"insertObject:inItemsAtIndex:",
                                            @"removeObjectFromItemsAtIndex:", nil]);
    CHECK(is_class([holder mutableOrderedSetValueForKey:@"items"],
                   "NSKeyValueFastMutableOrderedSet2"));
    drive_ordered(holder, backing_of);

    holder = made([NSArray arrayWithObjects:@"itemOrdered", @"setItems:", nil]);
    CHECK(is_class([holder mutableOrderedSetValueForKey:@"items"],
                   "NSKeyValueSlowMutableOrderedSet"));
    drive_ordered(holder, backing_of);

    holder = made([NSArray arrayWithObject:@"ivar:_items"]);
    proxy = [holder mutableOrderedSetValueForKey:@"items"];
    CHECK(is_class(proxy, "NSKeyValueIvarMutableOrderedSet"));
    CHECK([proxy count] == 0 && [proxy indexOfObject:@"a"] == NSNotFound);
    [proxy addObject:@"x"];
    CHECK([joined(variable_of(holder)) isEqual:@"x"]);
    object_setIvarWithStrongDefault(
        holder, variable_named(holder, @"_items"),
        [NSMutableOrderedSet orderedSetWithArray:[NSArray arrayWithObjects:@"a", @"b", @"c", nil]]);
    drive_ordered(holder, variable_of);

    holder = made([NSArray array]);
    proxy = [holder mutableOrderedSetValueForKey:@"items"];
    CHECK(is_class(proxy, "NSKeyValueSlowMutableOrderedSet"));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [proxy addObject:@"x"];
    }));
}

#pragma mark The calls macOS makes

static NSArray *names_in(const char *list)
{
    NSMutableArray *const names = [NSMutableArray array];

    while (*list != '\0') {
        const char *const comma = strchr(list, ',');
        size_t const length = comma != NULL ? (size_t)(comma - list) : strlen(list);
        char name[80];

        memcpy(name, list, length);
        name[length] = '\0';
        [names addObject:[NSString stringWithUTF8String:name]];
        list += length + (comma != NULL ? 1 : 0);
    }
    return names;
}

/* One step of a trace: its label, the accessors the object was sent, and how it ended when it
   raised: "!get" and "!set" for the two undefined-key methods. */
static void step(NSMutableString *text, NSString *label, void (^body)(void))
{
    NSException *const exception = raised_by(body);
    NSString *const calls = notes_taken();

    [text appendFormat:@" %@:%@", label, [calls length] != 0 ? calls : @"-"];
    if (exception == nil)
        return;
    if ([[exception reason] rangeOfString:@" valueForUndefinedKey:]"].location != NSNotFound)
        [text appendString:@"!get"];
    else if ([[exception reason] rangeOfString:@" setValue:forUndefinedKey:]"].location !=
             NSNotFound)
        [text appendString:@"!set"];
    else
        [text appendFormat:@"!%@", [exception name]];
}

/* The steps probe foundation/kvc takes with a mutable proxy, in its order and with its
   arguments. */
static NSString *traced(KeyedHolder *holder, int family, id *made)
{
    NSMutableString *const text = [NSMutableString string];
    NSIndexSet *const firstTwo = [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)];
    id const proxy = family == 0   ? (id)[holder mutableArrayValueForKey:@"items"]
                     : family == 1 ? (id)[holder mutableSetValueForKey:@"items"]
                                   : (id)[holder mutableOrderedSetValueForKey:@"items"];
    NSString *const calls = notes_taken();

    *made = proxy;
    [text appendFormat:@"made:%@", [calls length] != 0 ? calls : @"-"];
    step(text, @"count", ^{
      (void)[proxy count];
    });
    step(text, @"add", ^{
      [proxy addObject:@"x"];
    });
    if (family == 0) {
        step(text, @"insert", ^{
          [proxy insertObject:@"y" atIndex:0];
        });
        step(text, @"insertMany", ^{
          [proxy insertObjects:[NSArray arrayWithObjects:@"m", @"n", nil] atIndexes:firstTwo];
        });
        step(text, @"addMany", ^{
          [proxy addObjectsFromArray:[NSArray arrayWithObjects:@"p", @"q", nil]];
        });
        step(text, @"replace", ^{
          [proxy replaceObjectAtIndex:0 withObject:@"z"];
        });
        step(text, @"replaceMany", ^{
          [proxy replaceObjectsAtIndexes:firstTwo
                             withObjects:[NSArray arrayWithObjects:@"r", @"s", nil]];
        });
        step(text, @"exchange", ^{
          [proxy exchangeObjectAtIndex:0 withObjectAtIndex:1];
        });
        step(text, @"removeAt", ^{
          [proxy removeObjectAtIndex:0];
        });
        step(text, @"removeMany", ^{
          [proxy removeObjectsAtIndexes:firstTwo];
        });
        step(text, @"removeLast", ^{
          [proxy removeLastObject];
        });
        step(text, @"removeObject", ^{
          [proxy removeObject:@"b"];
        });
        step(text, @"setArray", ^{
          [proxy setArray:[NSArray arrayWithObjects:@"1", @"2", nil]];
        });
    }
    else {
        step(text, @"add-present", ^{
          [proxy addObject:@"x"];
        });
        step(text, @"addMany", ^{
          [proxy addObjectsFromArray:[NSArray arrayWithObjects:@"p", @"q", nil]];
        });
        step(text, @"union", ^{
          [proxy unionSet:[NSSet setWithObject:@"u"]];
        });
        step(text, @"minus", ^{
          [proxy minusSet:[NSSet setWithObject:@"u"]];
        });
        step(text, @"intersect", ^{
          [proxy intersectSet:[NSSet setWithObjects:@"x", @"a", nil]];
        });
        step(text, @"remove", ^{
          [proxy removeObject:@"x"];
        });
        step(text, @"remove-absent", ^{
          [proxy removeObject:@"never"];
        });
        if (family == 1)
            step(text, @"setSet", ^{
              [proxy setSet:[NSSet setWithObject:@"1"]];
            });
    }
    step(text, @"removeAll", ^{
      [proxy removeAllObjects];
    });
    return text;
}

/* measured, R68: the lines mutable-array, mutable-set and mutable-ordered-set of the result,
   one for each set of accessors: the class of the proxy and every accessor it sends for every
   step, in order. The probe's exception texts are "!get" and "!set" here. */
static const struct {
    int family;
    const char *names;
    const char *proxyClass;
    const char *calls;
} measured_changes[] = {
    /* mutable-array one-by-one */
    {0,
     "countOfItems,objectInItemsAtIndex:,insertObject:inItemsAtIndex:,"
     "removeObjectFromItemsAtIndex:",
     "NSKeyValueFastMutableArray1",
     "made:- count:countOf add:countOf insertObject(3) insert:insertObject(0) "
     "insertMany:countOf countOf insertObject(0) insertObject(1) addMany:countOf "
     "countOf countOf insertObject(7) insertObject(8) replace:removeObjectFrom(0) "
     "insertObject(0) replaceMany:countOf countOf removeObjectFrom(0) "
     "insertObject(0) removeObjectFrom(1) insertObject(1) exchange:countOf countOf "
     "objectIn(0) objectIn(1) removeObjectFrom(0) insertObject(0) "
     "removeObjectFrom(1) insertObject(1) removeAt:removeObjectFrom(0) "
     "removeMany:countOf countOf removeObjectFrom(0) removeObjectFrom(0) "
     "removeLast:countOf removeObjectFrom(5) removeObject:countOf objectIn(4) "
     "objectIn(3) objectIn(2) objectIn(1) removeObjectFrom(1) objectIn(0) "
     "setArray:countOf removeObjectFrom(3) removeObjectFrom(2) removeObjectFrom(1) "
     "removeObjectFrom(0) countOf countOf countOf insertObject(0) insertObject(1) "
     "removeAll:countOf removeObjectFrom(1) removeObjectFrom(0)"},
    /* mutable-array one-by-one-and-replace */
    {0,
     "countOfItems,objectInItemsAtIndex:,insertObject:inItemsAtIndex:,removeObjectFromItemsAtIndex:"
     ",replaceObjectInItemsAtIndex:withObject:",
     "NSKeyValueFastMutableArray1",
     "made:- count:countOf add:countOf insertObject(3) insert:insertObject(0) "
     "insertMany:countOf countOf insertObject(0) insertObject(1) addMany:countOf "
     "countOf countOf insertObject(7) insertObject(8) replace:replaceObjectIn(0) "
     "replaceMany:countOf countOf replaceObjectIn(0) replaceObjectIn(1) "
     "exchange:countOf countOf objectIn(0) objectIn(1) replaceObjectIn(0) "
     "replaceObjectIn(1) removeAt:removeObjectFrom(0) removeMany:countOf countOf "
     "removeObjectFrom(0) removeObjectFrom(0) removeLast:countOf removeObjectFrom(5)"
     " removeObject:countOf objectIn(4) objectIn(3) objectIn(2) objectIn(1) "
     "removeObjectFrom(1) objectIn(0) setArray:countOf removeObjectFrom(3) "
     "removeObjectFrom(2) removeObjectFrom(1) removeObjectFrom(0) countOf countOf "
     "countOf insertObject(0) insertObject(1) removeAll:countOf removeObjectFrom(1) "
     "removeObjectFrom(0)"},
    /* mutable-array by-indexes */
    {0, "countOfItems,objectInItemsAtIndex:,insertItems:atIndexes:,removeItemsAtIndexes:",
     "NSKeyValueFastMutableArray1",
     "made:- count:countOf add:countOf insertItems(1) insert:insertItems(1) "
     "insertMany:insertItems(2) addMany:countOf countOf countOf insertItems(1) "
     "insertItems(1) replace:removeItemsAt(1) insertItems(1) replaceMany:countOf "
     "countOf removeItemsAt(1) insertItems(1) removeItemsAt(1) insertItems(1) "
     "exchange:countOf countOf objectIn(0) objectIn(1) removeItemsAt(1) "
     "insertItems(1) removeItemsAt(1) insertItems(1) removeAt:removeItemsAt(1) "
     "removeMany:removeItemsAt(2) removeLast:countOf removeItemsAt(1) "
     "removeObject:countOf objectIn(4) objectIn(3) objectIn(2) objectIn(1) "
     "removeItemsAt(1) objectIn(0) setArray:countOf removeItemsAt(1) "
     "removeItemsAt(1) removeItemsAt(1) removeItemsAt(1) countOf countOf countOf "
     "insertItems(1) insertItems(1) removeAll:countOf removeItemsAt(1) "
     "removeItemsAt(1)"},
    /* mutable-array by-indexes-and-replace */
    {0,
     "countOfItems,objectInItemsAtIndex:,insertItems:atIndexes:,removeItemsAtIndexes:,"
     "replaceItemsAtIndexes:withItems:",
     "NSKeyValueFastMutableArray1",
     "made:- count:countOf add:countOf insertItems(1) insert:insertItems(1) "
     "insertMany:insertItems(2) addMany:countOf countOf countOf insertItems(1) "
     "insertItems(1) replace:replaceItemsAt(1) replaceMany:replaceItemsAt(2) "
     "exchange:countOf countOf objectIn(0) objectIn(1) replaceItemsAt(1) "
     "replaceItemsAt(1) removeAt:removeItemsAt(1) removeMany:removeItemsAt(2) "
     "removeLast:countOf removeItemsAt(1) removeObject:countOf objectIn(4) "
     "objectIn(3) objectIn(2) objectIn(1) removeItemsAt(1) objectIn(0) "
     "setArray:countOf removeItemsAt(1) removeItemsAt(1) removeItemsAt(1) "
     "removeItemsAt(1) countOf countOf countOf insertItems(1) insertItems(1) "
     "removeAll:countOf removeItemsAt(1) removeItemsAt(1)"},
    /* mutable-array both-forms */
    {0,
     "countOfItems,objectInItemsAtIndex:,insertObject:inItemsAtIndex:,removeObjectFromItemsAtIndex:"
     ",replaceObjectInItemsAtIndex:withObject:,insertItems:atIndexes:,removeItemsAtIndexes:,"
     "replaceItemsAtIndexes:withItems:",
     "NSKeyValueFastMutableArray1",
     "made:- count:countOf add:countOf insertObject(3) insert:insertObject(0) "
     "insertMany:insertItems(2) addMany:countOf countOf countOf insertObject(7) "
     "insertObject(8) replace:replaceObjectIn(0) replaceMany:replaceItemsAt(2) "
     "exchange:countOf countOf objectIn(0) objectIn(1) replaceObjectIn(0) "
     "replaceObjectIn(1) removeAt:removeObjectFrom(0) removeMany:removeItemsAt(2) "
     "removeLast:countOf removeObjectFrom(5) removeObject:countOf objectIn(4) "
     "objectIn(3) objectIn(2) objectIn(1) removeObjectFrom(1) objectIn(0) "
     "setArray:countOf removeObjectFrom(3) removeObjectFrom(2) removeObjectFrom(1) "
     "removeObjectFrom(0) countOf countOf countOf insertObject(0) insertObject(1) "
     "removeAll:countOf removeObjectFrom(1) removeObjectFrom(0)"},
    /* mutable-array insert-only-and-setter */
    {0, "items,insertObject:inItemsAtIndex:,setItems:", "NSKeyValueSlowMutableArray",
     "made:- count:items add:items setItems:(4) insert:items setItems:(5) "
     "insertMany:items setItems:(7) addMany:items items items items setItems:(8) "
     "items setItems:(9) replace:items setItems:(9) replaceMany:items setItems:(9) "
     "exchange:items items items items items setItems:(9) items setItems:(9) "
     "removeAt:items setItems:(8) removeMany:items setItems:(6) removeLast:items "
     "setItems:(5) removeObject:items items items items items items setItems:(4) "
     "items setArray:items items setItems:(3) items setItems:(2) items setItems:(1) "
     "items setItems:(0) items items items items setItems:(1) items setItems:(2) "
     "removeAll:items items setItems:(1) items setItems:(0)"},
    /* mutable-array setter */
    {0, "items,setItems:", "NSKeyValueSlowMutableArray",
     "made:- count:items add:items setItems:(4) insert:items setItems:(5) "
     "insertMany:items setItems:(7) addMany:items items items items setItems:(8) "
     "items setItems:(9) replace:items setItems:(9) replaceMany:items setItems:(9) "
     "exchange:items items items items items setItems:(9) items setItems:(9) "
     "removeAt:items setItems:(8) removeMany:items setItems:(6) removeLast:items "
     "setItems:(5) removeObject:items items items items items items setItems:(4) "
     "items setArray:items items setItems:(3) items setItems:(2) items setItems:(1) "
     "items setItems:(0) items items items items setItems:(1) items setItems:(2) "
     "removeAll:items items setItems:(1) items setItems:(0)"},
    /* mutable-array setter-and-indexed */
    {0, "items,setItems:,insertObject:inItemsAtIndex:,removeObjectFromItemsAtIndex:",
     "NSKeyValueFastMutableArray2",
     "made:- count:items add:items insertObject(3) insert:insertObject(0) "
     "insertMany:items items insertObject(0) insertObject(1) addMany:items items "
     "items insertObject(7) insertObject(8) replace:removeObjectFrom(0) "
     "insertObject(0) replaceMany:items items removeObjectFrom(0) insertObject(0) "
     "removeObjectFrom(1) insertObject(1) exchange:items items items items "
     "removeObjectFrom(0) insertObject(0) removeObjectFrom(1) insertObject(1) "
     "removeAt:removeObjectFrom(0) removeMany:items items removeObjectFrom(0) "
     "removeObjectFrom(0) removeLast:items removeObjectFrom(5) removeObject:items "
     "items items items items removeObjectFrom(1) items setArray:items "
     "removeObjectFrom(3) removeObjectFrom(2) removeObjectFrom(1) "
     "removeObjectFrom(0) items items items insertObject(0) insertObject(1) "
     "removeAll:items removeObjectFrom(1) removeObjectFrom(0)"},
    /* mutable-array underscore-setter */
    {0, "items,_setItems:", "NSKeyValueSlowMutableArray",
     "made:- count:items add:items _setItems:(4) insert:items _setItems:(5) "
     "insertMany:items _setItems:(7) addMany:items items items items _setItems:(8) "
     "items _setItems:(9) replace:items _setItems:(9) replaceMany:items "
     "_setItems:(9) exchange:items items items items items _setItems:(9) items "
     "_setItems:(9) removeAt:items _setItems:(8) removeMany:items _setItems:(6) "
     "removeLast:items _setItems:(5) removeObject:items items items items items "
     "items _setItems:(4) items setArray:items items _setItems:(3) items "
     "_setItems:(2) items _setItems:(1) items _setItems:(0) items items items items "
     "_setItems:(1) items _setItems:(2) removeAll:items items _setItems:(1) items "
     "_setItems:(0)"},
    /* mutable-array ivar */
    {0, "ivar:_items", "NSKeyValueIvarMutableArray",
     "made:- count:- add:- insert:- insertMany:- addMany:- replace:- replaceMany:- "
     "exchange:- removeAt:- removeMany:- removeLast:- removeObject:- setArray:- "
     "removeAll:-"},
    /* mutable-array ivar-without-access */
    {0, "ivar:_items,no-ivars", "NSKeyValueSlowMutableArray",
     "made:- count:-!get add:-!get insert:-!get insertMany:-!get addMany:-!get "
     "replace:-!get replaceMany:-!get exchange:-!get removeAt:-!get removeMany:-!get"
     " removeLast:-!get removeObject:-!get setArray:-!get removeAll:-!get"},
    /* mutable-array getter-only */
    {0, "items", "NSKeyValueSlowMutableArray",
     "made:- count:items add:items!set insert:items!set insertMany:items!set "
     "addMany:items items items items!set replace:items!set replaceMany:items!set "
     "exchange:items items items items items!set removeAt:items!set "
     "removeMany:items!set removeLast:items!set removeObject:items items items "
     "items!set setArray:items items!set removeAll:items items!set"},
    /* mutable-array nothing */
    {0, "", "NSKeyValueSlowMutableArray",
     "made:- count:-!get add:-!get insert:-!get insertMany:-!get addMany:-!get "
     "replace:-!get replaceMany:-!get exchange:-!get removeAt:-!get removeMany:-!get"
     " removeLast:-!get removeObject:-!get setArray:-!get removeAll:-!get"},
    /* mutable-set objects */
    {1, "countOfItems,enumeratorOfItems,memberOfItems:,addItemsObject:,removeItemsObject:",
     "NSKeyValueFastMutableSet1",
     "made:- count:countOf add:addItemsObject add-present:addItemsObject "
     "addMany:addItemsObject addItemsObject union:addItemsObject "
     "minus:removeItemsObject intersect:countOf enumeratorOf memberOf memberOf "
     "memberOf memberOf memberOf memberOf countOf enumeratorOf memberOf memberOf "
     "memberOf memberOf memberOf memberOf removeItemsObject removeItemsObject "
     "removeItemsObject removeItemsObject remove:removeItemsObject remove-"
     "absent:removeItemsObject setSet:countOf countOf enumeratorOf memberOf "
     "removeItemsObject addItemsObject removeAll:countOf countOf enumeratorOf "
     "memberOf removeItemsObject"},
    /* mutable-set sets */
    {1, "countOfItems,enumeratorOfItems,memberOfItems:,addItems:,removeItems:",
     "NSKeyValueFastMutableSet1",
     "made:- count:countOf add:addItems(1) add-present:addItems(1) "
     "addMany:addItems(2) union:addItems(1) minus:removeItems(1) intersect:countOf "
     "enumeratorOf memberOf memberOf memberOf memberOf memberOf memberOf countOf "
     "enumeratorOf memberOf memberOf memberOf memberOf memberOf memberOf "
     "removeItems(1) removeItems(1) removeItems(1) removeItems(1) "
     "remove:removeItems(1) remove-absent:removeItems(1) setSet:countOf countOf "
     "enumeratorOf memberOf removeItems(1) addItems(1) removeAll:countOf countOf "
     "enumeratorOf memberOf removeItems(1)"},
    /* mutable-set all */
    {1,
     "countOfItems,enumeratorOfItems,memberOfItems:,addItemsObject:,removeItemsObject:,addItems:,"
     "removeItems:,intersectItems:,setItems:",
     "NSKeyValueFastMutableSet1",
     "made:- count:countOf add:addItemsObject add-present:addItemsObject "
     "addMany:addItems(2) union:addItems(1) minus:removeItems(1) "
     "intersect:intersectItems(2) remove:removeItemsObject remove-"
     "absent:removeItemsObject setSet:setItems:(1) removeAll:setItems:(0)"},
    /* mutable-set add-only-and-setter */
    {1, "itemSet,addItemsObject:,setItems:", "NSKeyValueSlowMutableSet",
     "made:- count:items add:items setItems:(4) add-present:items setItems:(4) "
     "addMany:items setItems:(6) union:items setItems:(7) minus:items setItems:(6) "
     "intersect:items setItems:(2) remove:items setItems:(1) remove-absent:items "
     "setItems:(1) setSet:items setItems:(1) removeAll:items setItems:(0)"},
    /* mutable-set setter */
    {1, "itemSet,setItems:", "NSKeyValueSlowMutableSet",
     "made:- count:items add:items setItems:(4) add-present:items setItems:(4) "
     "addMany:items setItems:(6) union:items setItems:(7) minus:items setItems:(6) "
     "intersect:items setItems:(2) remove:items setItems:(1) remove-absent:items "
     "setItems:(1) setSet:items setItems:(1) removeAll:items setItems:(0)"},
    /* mutable-set ivar */
    {1, "ivar:_items", "NSKeyValueIvarMutableSet",
     "made:- count:- add:- add-present:- addMany:- union:- minus:- intersect:- "
     "remove:- remove-absent:- setSet:- removeAll:-"},
    /* mutable-set nothing */
    {1, "", "NSKeyValueSlowMutableSet",
     "made:- count:-!get add:-!get add-present:-!get addMany:-!get union:-!get "
     "minus:-!get intersect:-!get remove:-!get remove-absent:-!get setSet:-!set "
     "removeAll:-!set"},
    /* mutable-ordered-set one-by-one */
    {2,
     "countOfItems,objectInItemsAtIndex:,indexInItemsOfObject:,insertObject:inItemsAtIndex:,"
     "removeObjectFromItemsAtIndex:",
     "NSKeyValueFastMutableOrderedSet1",
     "made:- count:countOf add:countOf insertObject(3) add-present:countOf "
     "insertObject(4) addMany:countOf countOf countOf countOf countOf "
     "insertObject(5) countOf insertObject(6) union:countOf insertObject(7) "
     "minus:indexIn removeObjectFrom(7) intersect:countOf countOf countOf "
     "objectIn(0) objectIn(1) objectIn(2) objectIn(3) objectIn(4) objectIn(5) "
     "objectIn(6) indexIn removeObjectFrom(1) indexIn removeObjectFrom(1) indexIn "
     "removeObjectFrom(3) indexIn removeObjectFrom(3) remove:indexIn "
     "removeObjectFrom(1) remove-absent:indexIn removeAll:countOf "
     "removeObjectFrom(1) removeObjectFrom(0)"},
    /* mutable-ordered-set by-indexes */
    {2,
     "countOfItems,objectInItemsAtIndex:,indexInItemsOfObject:,insertItems:atIndexes:,"
     "removeItemsAtIndexes:",
     "NSKeyValueFastMutableOrderedSet1",
     "made:- count:countOf add:countOf insertItems(1) add-present:countOf "
     "insertItems(1) addMany:countOf countOf countOf countOf countOf insertItems(1) "
     "countOf insertItems(1) union:countOf insertItems(1) minus:indexIn "
     "removeItemsAt(1) intersect:countOf countOf countOf objectIn(0) objectIn(1) "
     "objectIn(2) objectIn(3) objectIn(4) objectIn(5) objectIn(6) indexIn "
     "removeItemsAt(1) indexIn removeItemsAt(1) indexIn removeItemsAt(1) indexIn "
     "removeItemsAt(1) remove:indexIn removeItemsAt(1) remove-absent:indexIn "
     "removeAll:countOf removeItemsAt(1) removeItemsAt(1)"},
    /* mutable-ordered-set setter */
    {2, "itemOrdered,setItems:", "NSKeyValueSlowMutableOrderedSet",
     "made:- count:items add:items items setItems:(4) add-present:items items "
     "setItems:(4) addMany:items items items items items items setItems:(5) items "
     "items setItems:(6) union:items items setItems:(7) minus:items items "
     "setItems:(6) intersect:items items items items items setItems:(5) items items "
     "setItems:(4) items items setItems:(3) items items setItems:(2) remove:items "
     "items setItems:(1) remove-absent:items removeAll:items items setItems:(0)"},
    /* mutable-ordered-set ivar */
    {2, "ivar:_items", "NSKeyValueIvarMutableOrderedSet",
     "made:- count:- add:- add-present:- addMany:- union:- minus:- intersect:- "
     "remove:- remove-absent:- removeAll:-"},
    /* mutable-ordered-set nothing */
    {2, "", "NSKeyValueSlowMutableOrderedSet",
     "made:- count:-!get add:-!get add-present:-!get addMany:-!get union:-!get "
     "minus:-!get intersect:-!get remove:-!get remove-absent:-!get removeAll:-!get"},
};

static void measured_mutable_proxies(void)
{
    for (size_t i = 0; i < sizeof measured_changes / sizeof measured_changes[0]; i++) {
        KeyedHolder *const holder = made(names_in(measured_changes[i].names));
        id proxy = nil;
        NSString *const calls = traced(holder, measured_changes[i].family, &proxy);

        CHECK(is_class(proxy, measured_changes[i].proxyClass));
        CHECK([calls isEqual:[NSString stringWithUTF8String:measured_changes[i].calls]]);
    }
}

/* measured, R68 (array-proxy objectIn, atIndexes, both, both-and-range; set-proxy calls): what
   the proxies of valueForKey: send for the methods they have themselves. */
static NSString *read_trace(const char *names)
{
    KeyedHolder *const holder = made(names_in(names));
    NSArray *const proxy = [holder valueForKey:@"items"];
    NSMutableString *const text = [NSMutableString string];
    id buffer[3];
    id *const objects = buffer;

    (void)notes_taken();
    (void)[proxy count];
    [text appendFormat:@"count:%@", notes_taken()];
    (void)[proxy objectAtIndex:1];
    [text appendFormat:@" objectAtIndex:%@", notes_taken()];
    (void)[proxy objectsAtIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)]];
    [text appendFormat:@" objectsAtIndexes:%@", notes_taken()];
    [proxy getObjects:objects range:NSMakeRange(0, 3)];
    [text appendFormat:@" getObjects:%@", notes_taken()];
    return text;
}

static void measured_reading_proxies(void)
{
    CHECK([read_trace("countOfItems,objectInItemsAtIndex:")
        isEqual:@"count:countOf objectAtIndex:objectIn(1) objectsAtIndexes:countOf countOf "
                @"objectIn(0) objectIn(1) getObjects:countOf objectIn(0) objectIn(1) objectIn(2)"]);
    CHECK([read_trace("countOfItems,itemsAtIndexes:")
        isEqual:@"count:countOf objectAtIndex:atIndexes(1) objectsAtIndexes:atIndexes(2) "
                @"getObjects:countOf atIndexes(1) atIndexes(1) atIndexes(1)"]);
    CHECK([read_trace("countOfItems,objectInItemsAtIndex:,itemsAtIndexes:")
        isEqual:@"count:countOf objectAtIndex:objectIn(1) objectsAtIndexes:atIndexes(2) "
                @"getObjects:countOf objectIn(0) objectIn(1) objectIn(2)"]);
    CHECK([read_trace("countOfItems,objectInItemsAtIndex:,itemsAtIndexes:,getItems:range:")
        isEqual:@"count:countOf objectAtIndex:objectIn(1) objectsAtIndexes:atIndexes(2) "
                @"getObjects:getRange(0,3)"]);

    KeyedHolder *holder = made(names_in("countOfItems,enumeratorOfItems,memberOfItems:"));
    NSSet *const set = [holder valueForKey:@"items"];
    NSMutableString *const text = [NSMutableString string];
    (void)notes_taken();
    (void)[set count];
    [text appendFormat:@"count:%@", notes_taken()];
    (void)[set member:@"a"];
    [text appendFormat:@" member:%@", notes_taken()];
    (void)[set objectEnumerator];
    [text appendFormat:@" enumerator:%@", notes_taken()];
    CHECK([text isEqual:@"count:countOf member:memberOf enumerator:enumeratorOf"]);

    /* measured, R68 (collection-get): which proxy valueForKey: answers, and that making it
       sends the object nothing. */
    static const struct {
        const char *names;
        const char *proxyClass;
    } gets[] = {
        {"countOfItems,objectInItemsAtIndex:", "NSKeyValueArray"},
        {"countOfItems,itemsAtIndexes:", "NSKeyValueArray"},
        {"countOfItems", NULL},
        {"objectInItemsAtIndex:", NULL},
        {"countOfItems,indexInItemsOfObject:,objectInItemsAtIndex:", "NSKeyValueOrderedSet"},
        {"countOfItems,indexInItemsOfObject:,itemsAtIndexes:", "NSKeyValueOrderedSet"},
        {"countOfItems,enumeratorOfItems,memberOfItems:", "NSKeyValueSet"},
        {"countOfItems,enumeratorOfItems", NULL},
        {"countOfItems,objectInItemsAtIndex:,enumeratorOfItems,memberOfItems:", "NSKeyValueArray"},
        {"countOfItems,objectInItemsAtIndex:,itemsAtIndexes:,indexInItemsOfObject:,"
         "enumeratorOfItems,memberOfItems:,getItems:range:",
         "NSKeyValueOrderedSet"},
        {"countOfItems,objectInItemsAtIndex:,ivar:_items", "NSKeyValueArray"},
    };
    for (size_t i = 0; i < sizeof gets / sizeof gets[0]; i++) {
        holder = made(names_in(gets[i].names));
        __block id value = nil;
        NSException *const exception = raised_by(^{
          value = [holder valueForKey:@"items"];
        });

        if (gets[i].proxyClass == NULL)
            CHECK([[exception name] isEqual:NSUndefinedKeyException]);
        else
            CHECK(exception == nil && is_class(value, gets[i].proxyClass));
        CHECK([notes count] == 0);
    }
    /* measured, R68 (array-and-items, array-and-underscore-items): a getter comes first. */
    holder = made(names_in("countOfItems,objectInItemsAtIndex:,items"));
    CHECK([holder valueForKey:@"items"] == holder->backing && [notes_taken() isEqual:@"items"]);
    holder = made(names_in("countOfItems,objectInItemsAtIndex:,_items"));
    CHECK([holder valueForKey:@"items"] == holder->backing && [notes_taken() isEqual:@"_items"]);
    /* measured, R68 (array-proxy bounds): the proxy checks no index; the object's accessor
       raises what it raises. */
    holder = made(names_in("countOfItems,objectInItemsAtIndex:"));
    CHECK(raises_named(NSRangeException, ^{
      [[holder valueForKey:@"items"] objectAtIndex:9];
    }));
}

#pragma mark More of what was measured

@interface KeyedForwarding : NSObject
+ (id)classText;
@end

@implementation KeyedForwarding

+ (id)classText
{
    return @"class-text";
}

- (id)forwardingTargetForSelector:(SEL)selector
{
    return sel_isEqual(selector, sel_registerName("forwarded")) ? (id) @"target" : nil;
}

@end

static NSString *reason_of(void (^body)(void))
{
    return [raised_by(body) reason];
}

static BOOL reason_has(NSString *part, void (^body)(void))
{
    NSString *const reason = reason_of(body);

    return reason != nil && [reason rangeOfString:part].location != NSNotFound;
}

static void measured_values(void)
{
    KeyedTyped *const typed = [[[KeyedTyped alloc] init] autorelease];
    KeyedTypedIvars *const ivars = [[[KeyedTypedIvars alloc] init] autorelease];

    /* measured, R68 (type-get, type-get-ivar): an unsigned value is a number of the next longer
       signed type, up to unsigned long long, and a bool is the boolean number. */
    static const struct {
        NSString *key;
        const char *type;
    } kinds[] = {
        {@"aChar", "c"},     {@"aUnsignedChar", "s"},
        {@"aShort", "s"},    {@"aUnsignedShort", "i"},
        {@"aInt", "i"},      {@"aUnsignedInt", "q"},
        {@"aLong", "q"},     {@"aUnsignedLong", "Q"},
        {@"aLongLong", "q"}, {@"aUnsignedLongLong", "Q"},
        {@"aFloat", "f"},    {@"aDouble", "d"},
    };
    typed.aUnsignedLong = ivars->aUnsignedLong = 18000000000000000000UL;
    typed.aUnsignedLongLong = ivars->aUnsignedLongLong = 18000000000000000001ULL;
    for (size_t i = 0; i < sizeof kinds / sizeof kinds[0]; i++) {
        CHECK(strcmp([[typed valueForKey:kinds[i].key] objCType], kinds[i].type) == 0);
        CHECK(strcmp([[ivars valueForKey:kinds[i].key] objCType], kinds[i].type) == 0);
    }
    typed.aBool = true;
    ivars->aBool = true;
    CHECK([typed valueForKey:@"aBool"] == [NSNumber numberWithBool:YES]);
    CHECK([ivars valueForKey:@"aBool"] == [NSNumber numberWithBool:YES]);

    /* measured, R68 (type-set-number, type-set-number-ivar): 3.75, -1, 300, 70000 and YES into
       each type, through the conversion method of that type. */
    static const struct {
        NSString *key;
        NSString *results;
    } sets[] = {
        {@"aChar", @"3,-1,44,112,1"},
        {@"aUnsignedChar", @"3,255,44,112,1"},
        {@"aShort", @"3,-1,300,4464,1"},
        {@"aUnsignedShort", @"3,65535,300,4464,1"},
        {@"aInt", @"3,-1,300,70000,1"},
        {@"aUnsignedInt", @"3,4294967295,300,70000,1"},
        {@"aLong", @"3,-1,300,70000,1"},
        {@"aUnsignedLong", @"3,18446744073709551615,300,70000,1"},
        {@"aLongLong", @"3,-1,300,70000,1"},
        {@"aUnsignedLongLong", @"3,18446744073709551615,300,70000,1"},
        {@"aBool", @"1,1,1,1,1"},
        {@"aFloat", @"3.75,-1,300,70000,1"},
        {@"aDouble", @"3.75,-1,300,70000,1"},
    };
    NSArray *const numbers =
        [NSArray arrayWithObjects:[NSNumber numberWithDouble:3.75], [NSNumber numberWithInt:-1],
                                  [NSNumber numberWithInt:300], [NSNumber numberWithInt:70000],
                                  [NSNumber numberWithBool:YES], nil];
    for (size_t i = 0; i < sizeof sets / sizeof sets[0]; i++) {
        for (int form = 0; form < 2; form++) {
            id const object = form == 0 ? (id)typed : (id)ivars;
            NSMutableArray *const got = [NSMutableArray array];

            for (NSNumber *number in numbers) {
                [object setValue:number forKey:sets[i].key];
                [got addObject:[[object valueForKey:sets[i].key] description]];
            }
            CHECK([[got componentsJoinedByString:@","] isEqual:sets[i].results]);
        }
    }
    /* measured, R68 (type-set-string): a string has intValue, longLongValue, floatValue,
       doubleValue and boolValue; for the other types it raises for the method it lacks. */
    static NSString *const fromString[] = {@"aInt", @"aLong", @"aLongLong", @"aFloat", @"aDouble"};
    for (size_t i = 0; i < sizeof fromString / sizeof fromString[0]; i++) {
        [typed setValue:@"12" forKey:fromString[i]];
        [ivars setValue:@"12" forKey:fromString[i]];
        CHECK([[[typed valueForKey:fromString[i]] description] isEqual:@"12"]);
        CHECK([[[ivars valueForKey:fromString[i]] description] isEqual:@"12"]);
    }
    typed.aBool = false;
    [typed setValue:@"12" forKey:@"aBool"];
    CHECK(typed.aBool);
    static const struct {
        NSString *key;
        NSString *method;
    } lacking[] = {
        {@"aChar", @" charValue]"},
        {@"aUnsignedChar", @" unsignedCharValue]"},
        {@"aShort", @" shortValue]"},
        {@"aUnsignedShort", @" unsignedShortValue]"},
        {@"aUnsignedInt", @" unsignedIntValue]"},
        {@"aUnsignedLong", @" unsignedLongLongValue]"},
        {@"aUnsignedLongLong", @" unsignedLongLongValue]"},
    };
    for (size_t i = 0; i < sizeof lacking / sizeof lacking[0]; i++) {
        NSException *exception = raised_by(^{
          [typed setValue:@"12" forKey:lacking[i].key];
        });
        CHECK([[exception name] isEqual:NSInvalidArgumentException]);
        CHECK([[exception reason] rangeOfString:lacking[i].method].location != NSNotFound);
        exception = raised_by(^{
          [ivars setValue:@"12" forKey:lacking[i].key];
        });
        CHECK([[exception reason] rangeOfString:lacking[i].method].location != NSNotFound);
    }
    /* measured, R68 (type-set-wrong object-into-int, value-into-int, null-into-int). */
    CHECK(reason_has(@" intValue]", ^{
      [typed setValue:[[[NSObject alloc] init] autorelease] forKey:@"aInt"];
    }));
    CHECK(reason_has(@" intValue]", ^{
      [typed setValue:[NSValue valueWithRange:NSMakeRange(1, 2)] forKey:@"aInt"];
    }));
    CHECK(reason_has(@" intValue]", ^{
      [typed setValue:[NSNull null] forKey:@"aInt"];
    }));
    /* measured, R68 (type-set-same): what a key gives can be set again. */
    static NSString *const same[] = {@"aChar",  @"aUnsignedLongLong",
                                     @"aBool",  @"aFloat",
                                     @"aPoint", @"aRange",
                                     @"aRect",  @"aSize",
                                     @"aMixed", @"aWide",
                                     @"aClass", @"aObject"};
    for (size_t i = 0; i < sizeof same / sizeof same[0]; i++) {
        for (int form = 0; form < 2; form++) {
            id const object = form == 0 ? (id)typed : (id)ivars;
            id const value = [object valueForKey:same[i]];

            [object setValue:value forKey:same[i]];
            CHECK(value == [object valueForKey:same[i]] ||
                  [value isEqual:[object valueForKey:same[i]]]);
        }
    }
    /* measured, R68 (type-set-nil): the text of the exception. */
    NSString *reason = reason_of(^{
      [ivars setValue:nil forKey:@"aChar"];
    });
    CHECK([reason hasPrefix:@"[<KeyedTypedIvars 0x"]);
    CHECK([reason hasSuffix:@"> setNilValueForKey]: could not set nil as the value for the key "
                            @"aChar."]);

    /* measured, R68 (undefined-get, undefined-set): keys no class has, each with the key in
       the text and in the userInfo. */
    KeyedNode *const plain = node(@"four", 1);
    static NSString *const keys[] = {@"missing", @"",       @" ",     @"a b",
                                     @"1",       @"_plain", @"Plain", @"next.text",
                                     @"@count",  @"@",      @"text:"};
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        NSString *const ending =
            [NSString stringWithFormat:@"]: this class is not key value coding-compliant for "
                                       @"the key %@.",
                                       keys[i]];
        NSException *exception = raised_by(^{
          [plain valueForKey:keys[i]];
        });

        CHECK([[exception name] isEqual:NSUndefinedKeyException]);
        CHECK([[exception reason] hasPrefix:@"[<KeyedNode 0x"]);
        CHECK([[exception reason]
            hasSuffix:[@"> valueForUndefinedKey:" stringByAppendingString:ending]]);
        CHECK([[[exception userInfo] objectForKey:NSUnknownUserInfoKey] isEqual:keys[i]]);
        exception = raised_by(^{
          [plain setValue:@"v" forKey:keys[i]];
        });
        CHECK([[exception name] isEqual:NSUndefinedKeyException]);
        CHECK([[exception reason]
            hasSuffix:[@"> setValue:forUndefinedKey:" stringByAppendingString:ending]]);
        CHECK([[exception userInfo] objectForKey:NSTargetObjectUserInfoKey] == plain);
    }
    /* measured, R68 (undefined-get nil, undefined-set nil, nil-key-path). */
    CHECK([reason_of(^{
      [plain valueForKey:nothing];
    }) isEqual:@"*** -[KeyedNode valueForKey:]: attempt to retrieve a value for a nil key"]);
    CHECK([reason_of(^{
      [plain setValue:@"v" forKey:nothing];
    }) isEqual:@"*** -[KeyedNode setValue:forKey:]: attempt to set a value for a nil key"]);
    CHECK([reason_of(^{
      [plain valueForKeyPath:nothing];
    }) isEqual:@"*** -[KeyedNode valueForKey:]: attempt to retrieve a value for a nil key"]);
    /* measured, R68 (class-object, class-object-method, forwarded-only): a class is an object
       with the keys of its class methods; a method the object only forwards is no getter. */
    CHECK([[(id)[KeyedForwarding class] valueForKey:@"classText"] isEqual:@"class-text"]);
    CHECK(reason_has(@"[<KeyedForwarding 0x", ^{
      [(id)[KeyedForwarding class] valueForKey:@"missing"];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [[[[KeyedForwarding alloc] init] autorelease] valueForKey:@"forwarded"];
    }));
    /* measured, R68 (self): set-self, string-length, null, array. */
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [plain setValue:plain forKey:@"self"];
    }));
    CHECK([[@"four" valueForKey:@"length"] intValue] == 4);
    CHECK([[NSNull null] valueForKey:@"text"] == [NSNull null]);
    NSArray *const oneTwo =
        [NSArray arrayWithObjects:[NSNumber numberWithInt:1], [NSNumber numberWithInt:2], nil];
    CHECK([[oneTwo valueForKey:@"self"] isEqual:oneTwo]);

    /* measured, R68 (path-get, path-set): where an empty key in a path is looked up. */
    KeyedNode *const one = chain();
    CHECK(reason_has(@" valueForUndefinedKey:]", ^{
      [one setValue:@"v" forKeyPath:@"."];
    }));
    CHECK(reason_has(@" setValue:forUndefinedKey:]", ^{
      [one setValue:@"v" forKeyPath:@"next."];
    }));
    CHECK(reason_has(@" valueForUndefinedKey:]", ^{
      [one setValue:@"v" forKeyPath:@".next"];
    }));
    CHECK(reason_has(@" valueForUndefinedKey:]", ^{
      [one setValue:@"v" forKeyPath:@"next..text"];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [one valueForKeyPath:@"next..text"];
    }));
    CHECK(raises_named(NSUndefinedKeyException, ^{
      [one valueForKeyPath:@"."];
    }));
    CHECK(reason_has(@"the key length.", ^{
      [one setValue:@"v" forKeyPath:@"text.length"];
    }));
    [one setValue:@"v" forKeyPath:@"next.none.text"];
    CHECK([one.next.next.text isEqual:@"deep"]);
    /* measured, R68 (path-get through-override): the answer of valueForUndefinedKey: is an
       object like another in a path. */
    KeyedLenient *const lenient = [[[KeyedLenient alloc] init] autorelease];
    CHECK([[lenient valueForKeyPath:@"any.length"] intValue] == 11);

    /* measured, R68 (validate nil-value, nil-key, key-path; operator-plain). */
    id value = nil;
    CHECK([one validateValue:&value forKey:@"total" error:NULL]);
    CHECK([notes_taken() isEqual:@"validateTotal:nil"]);
    value = @"v";
    CHECK([one validateValue:&value forKey:nothing error:NULL]);
    CHECK(reason_has(@"the key @count.", ^{
      [one valueForKeyPath:@"@count"];
    }));
    CHECK(reason_has(@"the key @sum.", ^{
      [one valueForKeyPath:@"@sum.number"];
    }));
}

/* measured, R68 (operator-array, operator-empty, operator-with-nil, operator-numbers): the
   people of the probe: number 3, 1.5, 2, 3; text t0, t1, t2, t0; other (i, i + 1). */
static void measured_operators(void)
{
    NSMutableArray *const people = [NSMutableArray array];
    NSMutableArray *const mixed = [NSMutableArray array];
    NSArray *const empty = [NSArray array];
    double const numbers[] = {3, 1.5, 2, 3};

    for (int i = 0; i < 4; i++) {
        for (int copy = 0; copy < 2; copy++) {
            KeyedNode *const one = node([NSString stringWithFormat:@"t%d", i % 3], numbers[i]);

            one.other = [NSArray
                arrayWithObjects:[NSNumber numberWithInt:i], [NSNumber numberWithInt:i + 1], nil];
            if (copy == 1 && i == 1) {
                one.number = nil;
                one.text = nil;
                one.other = nil;
            }
            [copy == 0 ? people : mixed addObject:one];
        }
    }
#define SHOWN(collection, path) [[collection valueForKeyPath:path] description]
    CHECK([SHOWN(people, @"@count.missing") isEqual:@"4"]);
    CHECK([SHOWN(empty, @"@count.missing") isEqual:@"0"]);
    CHECK([SHOWN(people, @"@sum.number") isEqual:@"9.5"]);
    CHECK([SHOWN(mixed, @"@sum.number") isEqual:@"8"]);
    CHECK([SHOWN(empty, @"@sum.number") isEqual:@"0"]);
    CHECK([SHOWN(people, @"@avg.number") isEqual:@"2.375"]);
    CHECK([SHOWN(mixed, @"@avg.number") isEqual:@"2"]);
    CHECK([SHOWN(people, @"@min.number") isEqual:@"1.5"]);
    CHECK([SHOWN(mixed, @"@min.number") isEqual:@"2"]);
    CHECK([SHOWN(people, @"@max.number") isEqual:@"3"]);
    CHECK([SHOWN(people, @"@min.text") isEqual:@"t0"]);
    CHECK([SHOWN(people, @"@max.text") isEqual:@"t2"]);
    CHECK([SHOWN(mixed, @"@max.text") isEqual:@"t2"]);
    CHECK([SHOWN(people, @"@sum.text") isEqual:@"NaN"]);
    CHECK([SHOWN(empty, @"@sum.text") isEqual:@"0"]);
    CHECK([SHOWN(people, @"@sum.other.@count") isEqual:@"8"]);
    CHECK([SHOWN(mixed, @"@sum.other.@count") isEqual:@"6"]);
    CHECK([SHOWN(people, @"number.@count") isEqual:@"4"]);
    CHECK([SHOWN(mixed, @"number.@count") isEqual:@"4"]);
    CHECK([SHOWN(empty, @"number.@count") isEqual:@"0"]);
    CHECK([SHOWN(people, @"@max.number.stringValue") isEqual:@"3"]);
    CHECK([empty valueForKeyPath:@"@max.number.stringValue"] == nil);
    CHECK([joined([people valueForKeyPath:@"@unionOfObjects.number"]) isEqual:@"31.523"]);
    CHECK([joined([mixed valueForKeyPath:@"@unionOfObjects.number"]) isEqual:@"323"]);
    CHECK([joined([people valueForKeyPath:@"@unionOfObjects.other.@count"]) isEqual:@"2222"]);
    CHECK([joined([mixed valueForKeyPath:@"@unionOfObjects.other.@count"]) isEqual:@"222"]);
    CHECK([joined([people valueForKeyPath:@"@unionOfArrays.other"]) isEqual:@"01122334"]);
    CHECK([joined([mixed valueForKeyPath:@"@unionOfArrays.other"]) isEqual:@"012334"]);
    CHECK([joined([people valueForKeyPath:@"@unionOfSets.other"]) isEqual:@"01122334"]);
    CHECK([[people valueForKeyPath:@"@distinctUnionOfObjects.number"] count] == 3);
    CHECK([[mixed valueForKeyPath:@"@distinctUnionOfObjects.number"] count] == 2);
    CHECK([[people valueForKeyPath:@"@distinctUnionOfArrays.other"] count] == 5);
    CHECK([[empty valueForKeyPath:@"@distinctUnionOfSets.other"] count] == 0);
    CHECK([[empty valueForKeyPath:@"@unionOfArrays.number"] count] == 0);
    CHECK([[empty valueForKeyPath:@"@unionOfObjects.number"] isKindOfClass:[NSMutableArray class]]);
    /* A member of the wrong kind raises from the method that gathers. */
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [people valueForKeyPath:@"@unionOfArrays.number"];
    }));
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [people valueForKeyPath:@"@distinctUnionOfSets.other"];
    }));
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [[NSSet setWithArray:people] valueForKeyPath:@"@distinctUnionOfSets.other"];
    }));
    CHECK(reason_has(@"the key missing.", ^{
      [people valueForKeyPath:@"@sum.missing"];
    }));
    CHECK([SHOWN(empty, @"@sum.missing") isEqual:@"0"]);
    static NSString *const alone[] = {@"@sum", @"@avg", @"@max", @"@unionOfObjects", @"@bogus"};
    for (size_t i = 0; i < sizeof alone / sizeof alone[0]; i++) {
        NSString *const ending =
            [NSString stringWithFormat:@"the key %@.", [alone[i] substringFromIndex:1]];

        CHECK(reason_has(ending, ^{
          [people valueForKeyPath:alone[i]];
        }));
        CHECK(reason_has(ending, ^{
          [empty valueForKeyPath:alone[i]];
        }));
    }
    CHECK(reason_has(@" valueForUndefinedKey:]: this class is not key value coding-compliant for "
                     @"the key .",
                     ^{
                       [people valueForKeyPath:@"@"];
                     }));
    CHECK(reason_has(@"> valueForKeyPath:]: this class does not implement the bogus operation.", ^{
      [empty valueForKeyPath:@"@bogus.number"];
    }));

    /* operator-numbers */
    NSArray *list =
        [NSArray arrayWithObjects:[NSNumber numberWithInt:1], [NSNumber numberWithInt:2],
                                  [NSNumber numberWithInt:3], nil];
    CHECK([SHOWN(list, @"@sum.self") isEqual:@"6"]);
    CHECK([[list valueForKeyPath:@"@sum.self"] isKindOfClass:[NSDecimalNumber class]]);
    list = [NSArray arrayWithObjects:[NSNumber numberWithInt:1], [NSNumber numberWithInt:2], nil];
    CHECK([SHOWN(list, @"@avg.self") isEqual:@"1.5"]);
    list = [NSArray
        arrayWithObjects:[NSNumber numberWithDouble:0.1], [NSNumber numberWithDouble:0.2], nil];
    CHECK([SHOWN(list, @"@sum.self") isEqual:@"0.3"]);
    list = [NSArray arrayWithObjects:[NSNumber numberWithInt:1], [NSNumber numberWithInt:1],
                                     [NSNumber numberWithInt:2], nil];
    CHECK([SHOWN(list, @"@avg.intValue") isEqual:@"1.33333333333333333333333333333333333333"]);
    list = [NSArray arrayWithObjects:[NSNumber numberWithLongLong:(1LL << 53) + 1],
                                     [NSNumber numberWithInt:0], nil];
    CHECK([SHOWN(list, @"@sum.self") isEqual:@"9007199254740993"]);
    list = [NSArray arrayWithObjects:[NSNumber numberWithLongLong:1LL << 62],
                                     [NSNumber numberWithLongLong:1LL << 62], nil];
    CHECK([SHOWN(list, @"@sum.self") isEqual:@"9223372036854775808"]);
    list = [NSArray arrayWithObjects:[NSNumber numberWithDouble:__builtin_nan("")],
                                     [NSNumber numberWithInt:1], nil];
    CHECK([SHOWN(list, @"@sum.self") isEqual:@"NaN"]);
    list = [NSArray arrayWithObjects:[NSDecimalNumber decimalNumberWithString:@"0.1"],
                                     [NSDecimalNumber decimalNumberWithString:@"0.2"], nil];
    CHECK([SHOWN(list, @"@sum.self") isEqual:@"0.3"]);
    list = [NSArray arrayWithObjects:@"1.5", @"2", nil];
    CHECK([SHOWN(list, @"@sum.self") isEqual:@"3.5"]);
    list = [NSArray arrayWithObjects:[NSNumber numberWithInt:1], [NSNull null], nil];
    CHECK(reason_has(@" decimalValue]", ^{
      [list valueForKeyPath:@"@sum.self"];
    }));
    /* A number compares with what has an objCType; the comparison is compare:. */
    CHECK(reason_has(@" objCType]", ^{
      [list valueForKeyPath:@"@max.self"];
    }));
    NSArray *const unlike = [NSArray arrayWithObjects:[NSNumber numberWithInt:1], @"2", nil];
    CHECK(reason_has(@" objCType]", ^{
      [unlike valueForKeyPath:@"@max.self"];
    }));
    NSArray *const equal =
        [NSArray arrayWithObjects:[NSNumber numberWithInt:1], [NSNumber numberWithDouble:1.0], nil];
    CHECK([equal valueForKeyPath:@"@min.self"] == [equal objectAtIndex:0]);
    CHECK([equal valueForKeyPath:@"@max.self"] == [equal objectAtIndex:0]);

    /* operator-set, operator-ordered-set */
    NSSet *const set = [NSSet setWithArray:people];
    NSOrderedSet *const ordered = [NSOrderedSet orderedSetWithArray:people];
    CHECK([SHOWN(set, @"@count") isEqual:@"4"] && [SHOWN(ordered, @"@count") isEqual:@"4"]);
    CHECK([SHOWN(set, @"@sum.number") isEqual:@"9.5"]);
    CHECK([SHOWN(ordered, @"@sum.number") isEqual:@"9.5"]);
    CHECK([[set valueForKeyPath:@"number"] isKindOfClass:[NSSet class]]);
    CHECK([[set valueForKeyPath:@"number"] count] == 3);
    CHECK([joined([ordered valueForKeyPath:@"number"]) isEqual:@"31.52"]);
    CHECK([[set valueForKeyPath:@"@distinctUnionOfObjects.number"]
        isKindOfClass:[NSMutableSet class]]);
    static NSString *const arraysOnly[] = {@"unionOfObjects", @"distinctUnionOfObjects",
                                           @"distinctUnionOfSets", @"distinctUnionOfArrays"};
    for (size_t i = 0; i < sizeof arraysOnly / sizeof arraysOnly[0]; i++) {
        NSString *const path = [NSString stringWithFormat:@"@%@.number", arraysOnly[i]];
        NSString *const ending =
            [NSString stringWithFormat:@"> valueForKeyPath:]: this class does not implement the "
                                       @"%@ operation.",
                                       arraysOnly[i]];

        CHECK(reason_has(ending, ^{
          [ordered valueForKeyPath:path];
        }));
    }
    CHECK(reason_has(@"does not implement the unionOfObjects operation.", ^{
      [set valueForKeyPath:@"@unionOfObjects.number"];
    }));
#undef SHOWN
}

/* measured, R68 (dictionary, array, set, ordered-set). */
static void measured_containers(void)
{
    NSNumber *const oneNumber = [NSNumber numberWithInt:1];
    NSNumber *const twoNumber = [NSNumber numberWithInt:2];
    NSDictionary *const single = [NSDictionary dictionaryWithObject:oneNumber forKey:@"a"];
    KeyedNode *const plain = node(@"t", 1);

    plain.number = nil;
    NSDictionary *const values =
        [plain dictionaryWithValuesForKeys:[NSArray arrayWithObjects:@"text", @"number", nil]];
    CHECK([values count] == 2 && [values objectForKey:@"number"] == [NSNull null]);
    CHECK([[plain dictionaryWithValuesForKeys:nothing] count] == 0);
    CHECK([single valueForKey:@"a"] == oneNumber);
    CHECK([single valueForKey:@"b"] == nil);
    CHECK([[single valueForKey:@"@count"] intValue] == 1);
    CHECK([[[single valueForKey:@"@allKeys"] objectAtIndex:0] isEqual:@"a"]);
    CHECK(reason_has(@"the key missing.", ^{
      [[NSDictionary dictionaryWithObject:oneNumber forKey:@"@missing"] valueForKey:@"@missing"];
    }));
    CHECK([[NSDictionary dictionary] valueForKey:@"count"] == nil);
    CHECK([single valueForKey:nothing] == nil);
    CHECK([[NSDictionary dictionaryWithObject:single
                                       forKey:@"in"] valueForKeyPath:@"in.a"] == oneNumber);
    CHECK(reason_has(@"> valueForKeyPath:]: this class does not implement the sum operation.", ^{
      [single valueForKeyPath:@"@sum.self"];
    }));
    CHECK(reason_has(@" setValue:forUndefinedKey:]", ^{
      [single setValue:twoNumber forKey:@"a"];
    }));
    NSMutableDictionary *const map = [NSMutableDictionary dictionaryWithObject:oneNumber
                                                                        forKey:@"a"];
    [map setValue:twoNumber forKey:@"b"];
    [map setValue:nil forKey:@"a"];
    [map setValue:nil forKey:@"never"];
    [map setValue:twoNumber forKey:@"@count"];
    CHECK([map count] == 2 && [map objectForKey:@"@count"] == twoNumber);
    CHECK([map objectForKey:@"b"] == twoNumber);
    [map setObject:[NSMutableDictionary dictionary] forKey:@"a"];
    [map setValue:twoNumber forKeyPath:@"a.b"];
    [map setValue:twoNumber forKeyPath:@"c.d"];
    CHECK([map valueForKeyPath:@"a.b"] == twoNumber && [map objectForKey:@"c"] == nil);
    CHECK(raises_named(NSInvalidArgumentException, ^{
      [[NSMutableDictionary dictionary] setValue:twoNumber forKey:nothing];
    }));

    /* array valueForKey-count: the key goes to the members, and to theirs. */
    NSArray *const nested =
        [NSArray arrayWithObjects:[NSArray arrayWithObject:oneNumber], [NSArray array], nil];
    CHECK(reason_has(@"the key count.", ^{
      [nested valueForKey:@"count"];
    }));
    CHECK([[nested valueForKey:@"@count"] intValue] == 2);
    CHECK([[[NSArray array] valueForKey:@"anything"] count] == 0);
    NSArray *const chains = [NSArray arrayWithObjects:chain(), chain(), nil];
    CHECK([joined([chains valueForKeyPath:@"next.next.text"]) isEqual:@"deepdeep"]);
    CHECK([[[NSSet setWithObject:oneNumber] valueForKey:@"@count"] intValue] == 1);
}

/* A key whose class is the program's own, and which uses key-value coding while it is
   compared: the table's lock must not be held then. */
@interface KeyedOwnString : NSString {
  @public
    NSString *_text;
    int _compared;
}
@end

@implementation KeyedOwnString
- (NSUInteger)length
{
    return [_text length];
}
- (unichar)characterAtIndex:(NSUInteger)index
{
    return [_text characterAtIndex:index];
}
- (NSUInteger)hash
{
    return [_text hash];
}
- (BOOL)isEqualToString:(NSString *)other
{
    _compared++;
    /* A key that no class had before, so that the table is written to from inside. */
    (void)[[NSDictionary dictionary]
        valueForKey:[NSString stringWithFormat:@"inside%d", _compared]];
    return [_text isEqualToString:other];
}
- (BOOL)isEqual:(id)other
{
    return [other isKindOfClass:[NSString class]] && [self isEqualToString:other];
}
- (id)copyWithZone:(NSZone *)zone
{
    return [self retain];
}
- (void)dealloc
{
    [_text release];
    [super dealloc];
}
@end

static void own_string_keys(void)
{
    KeyedHolder *const holder = [[[KeyedHolder alloc] init] autorelease];

    for (int round = 0; round < 3; round++) {
        KeyedOwnString *const key = [[[KeyedOwnString alloc] init] autorelease];

        /* The same characters in another object each round, and new characters in the last:
           found in the table, and put into it. */
        key->_text = [[NSString alloc]
            initWithFormat:@"%@", round < 2 ? @"ownStringKey" : @"ownStringKeyTwo"];
        CHECK(raises_named(NSUndefinedKeyException, ^{
          (void)[holder valueForKey:key];
        }));
    }
}

/* A class is disposed of and another is made, which the allocator may put at the same address
   with its variable at another offset. Nothing kept for the first may be used for the second. */
static id disposed_getter(id self, SEL _cmd)
{
    return @"first";
}

/* Many threads use a class for the first time at once, with keys found and keys not found.
   Each class is new, so each round is a first use. */
static Class first_use_class;
static atomic_int first_use_wrong;
static atomic_int first_use_ready, first_use_go;

static void *first_use(void *argument)
{
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
    id const object = [[first_use_class alloc] init];

    (void)argument;
    /* All threads leave together, so that their first uses meet. */
    atomic_fetch_add(&first_use_ready, 1);
    while (!atomic_load(&first_use_go))
        sched_yield();
    for (int i = 0; i < 50; i++) {
        NSString *const value = [NSString stringWithFormat:@"v%d", i];

        [object setValue:value forKey:@"thing"];
        if ([object valueForKey:@"thing"] != value)
            atomic_fetch_add(&first_use_wrong, 1);
        if (![[object valueForKey:@"fixed"] isEqual:@"first"])
            atomic_fetch_add(&first_use_wrong, 1);
    }
    [object release];
    [pool drain];
    return NULL;
}

static void first_use_threads(void)
{
    enum { THREADS = 8 };

    for (int round = 0; round < 40; round++) {
        pthread_t threads[THREADS];
        char name[40];

        snprintf(name, sizeof(name), "KeyedFirstUse%d", round);
        first_use_class = objc_allocateClassPair([NSObject class], name, 0);
        class_addIvar(first_use_class, "thing", sizeof(id), 3, "@");
        class_addMethod(first_use_class, sel_registerName("fixed"), (IMP)disposed_getter, "@@:");
        objc_registerClassPair(first_use_class);
        atomic_store(&first_use_ready, 0);
        atomic_store(&first_use_go, 0);
        for (int i = 0; i < THREADS; i++)
            pthread_create(&threads[i], NULL, first_use, NULL);
        while (atomic_load(&first_use_ready) < THREADS)
            sched_yield();
        atomic_store(&first_use_go, 1);
        for (int i = 0; i < THREADS; i++)
            pthread_join(threads[i], NULL);
        objc_disposeClassPair(first_use_class);
    }
    CHECK(atomic_load(&first_use_wrong) == 0);
}

static void disposed_classes(void)
{
    uintptr_t first_address = 0;
    int reused = 0;

    for (int round = 0; round < 64; round++) {
        Class const made = objc_allocateClassPair([NSObject class], "KeyedDisposable", 0);
        id object;
        BOOL const with_method = round % 2 == 0;

        CHECK(made != Nil);
        if (made == Nil)
            return;
        if (with_method)
            class_addMethod(made, sel_registerName("thing"), (IMP)disposed_getter, "@@:");
        else {
            /* Padding of a size that changes, so that the variable's offset does. */
            class_addIvar(made, "padding", 8 * (size_t)(1 + round % 5), 3, "[8c]");
            class_addIvar(made, "thing", sizeof(id), 3, "@");
        }
        objc_registerClassPair(made);
        if (round == 0)
            first_address = (uintptr_t)made;
        else
            reused += (uintptr_t)made == first_address;
        object = [[made alloc] init];
        if (with_method)
            CHECK([[object valueForKey:@"thing"] isEqual:@"first"]);
        else {
            Ivar const variable = class_getInstanceVariable(made, "thing");
            NSString *const value = [NSString stringWithFormat:@"round %d", round];

            [object setValue:value forKey:@"thing"];
            CHECK(object_getIvar(object, variable) == value);
            CHECK([object valueForKey:@"thing"] == value);
            [object setValue:nil forKey:@"thing"];
            CHECK(object_getIvar(object, variable) == nil);
        }
        [object release];
        objc_disposeClassPair(made);
    }
    /* Not a check: how often the case that matters came up in this run. */
    printf("foundation-kvc: a disposed class's address was used again %d times\n", reused);
}

struct tally kvc_checks(void)
{
    /* Each case has its own pool, and says its name to the crash handler while it runs and
       while its pool is drained: an object released once too often is found by the case that
       made it, not at the end of the part. */
    static const struct {
        const char *name;
        void (*run)(void);
    } cases[] = {{"getter-order", getter_order},
                 {"setter-order", setter_order},
                 {"odd-accessors", odd_accessors},
                 {"number-types", number_types},
                 {"struct-types", struct_types},
                 {"struct-sizes", struct_sizes},
                 {"nil-and-undefined", nil_and_undefined},
                 {"key-paths", key_paths},
                 {"validation", validation},
                 {"dictionaries-of-values", dictionaries_of_values},
                 {"operators", operators},
                 {"collections", collections},
                 {"variable-ownership", variable_ownership},
                 {"reading-proxies", reading_proxies},
                 {"proxy-lifetime", proxy_lifetime},
                 {"proxy-threads", proxy_threads},
                 {"mutable-arrays", mutable_arrays},
                 {"mutable-sets", mutable_sets},
                 {"mutable-ordered-sets", mutable_ordered_sets},
                 {"measured-reading-proxies", measured_reading_proxies},
                 {"measured-mutable-proxies", measured_mutable_proxies},
                 {"measured-values", measured_values},
                 {"measured-operators", measured_operators},
                 {"measured-containers", measured_containers},
                 {"own-string-keys", own_string_keys},
                 {"disposed-classes", disposed_classes},
                 {"first-use-threads", first_use_threads}};

    notes = [[NSMutableArray alloc] init];
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

        foundation_case = cases[i].name;
        cases[i].run();
        [pool drain];
    }
    foundation_case = NULL;
    [notes release];
    notes = nil;
    return (struct tally){checks, failures};
}
