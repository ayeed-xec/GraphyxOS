// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef TYPED_H
#define TYPED_H

static NSMutableArray *events;

static void event(NSString *text)
{
    [events addObject:text];
}

static NSString *events_taken(void)
{
    NSString *const text = [events componentsJoinedByString:@" "];

    [events removeAllObjects];
    return [text length] != 0 ? text : @"-";
}

typedef struct {
    int a;
    int c;
    double b;
} Custom;
typedef struct {
    char a;
} SmallStruct;
typedef union {
    int a;
    float b;
} KvcEither;

#define TYPED_FIELDS(FIELD)                                                                        \
    FIELD(char, aChar, -5)                                                                         \
    FIELD(unsigned char, aUnsignedChar, 200)                                                       \
    FIELD(short, aShort, -300)                                                                     \
    FIELD(unsigned short, aUnsignedShort, 60000)                                                   \
    FIELD(int, aInt, -70000)                                                                       \
    FIELD(unsigned int, aUnsignedInt, 4000000000U)                                                 \
    FIELD(long, aLong, -5000000000)                                                                \
    FIELD(unsigned long, aUnsignedLong, 18000000000000000000UL)                                    \
    FIELD(long long, aLongLong, -6000000000)                                                       \
    FIELD(unsigned long long, aUnsignedLongLong, 18000000000000000001ULL)                          \
    FIELD(BOOL, aBOOL, YES)                                                                        \
    FIELD(_Bool, aBool, true)                                                                      \
    FIELD(float, aFloat, 1.5F)                                                                     \
    FIELD(double, aDouble, 2.25)                                                                   \
    FIELD(long double, aLongDouble, 3.5L)                                                          \
    FIELD(NSPoint, aPoint, ((NSPoint){1, 2}))                                                      \
    FIELD(NSRange, aRange, ((NSRange){1, 2}))                                                      \
    FIELD(NSRect, aRect, ((NSRect){{1, 2}, {3, 4}}))                                               \
    FIELD(NSSize, aSize, ((NSSize){1, 2}))                                                         \
    FIELD(Custom, aCustom, ((Custom){1, 2, 3}))                                                    \
    FIELD(SmallStruct, aSmallStruct, ((SmallStruct){1}))                                           \
    FIELD(KvcEither, aUnion, ((KvcEither){1}))                                                     \
    FIELD(void *, aPointer, NULL)                                                                  \
    FIELD(char *, aString, NULL)                                                                   \
    FIELD(SEL, aSelector, @selector(self))                                                         \
    FIELD(Class, aClass, [NSObject class])                                                         \
    FIELD(id, aBlock,                                                                              \
          ^{                                                                                       \
          })                                                                                       \
    FIELD(id, aObject, @"object")

#define DECLARE_PROPERTY(type, name, value) @property(nonatomic) type name;
#define DECLARE_IVAR(type, name, value) type name;
#define ASSIGN_PROPERTY(type, name, value) self.name = value;
#define ASSIGN_IVAR(type, name, value) name = value;

@interface Typed : NSObject
TYPED_FIELDS(DECLARE_PROPERTY)
@end
@implementation Typed
- (instancetype)init
{
    self = [super init];
    TYPED_FIELDS(ASSIGN_PROPERTY)
    return self;
}
@end

@interface TypedIvars : NSObject {
    TYPED_FIELDS(DECLARE_IVAR)
}
@end
@implementation TypedIvars
- (instancetype)init
{
    self = [super init];
    TYPED_FIELDS(ASSIGN_IVAR)
    return self;
}
@end

#endif
