/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"
#include "NSKeyValueProxy.h"

#include <Foundation/NSArray.h>
#include <Foundation/NSDecimalNumber.h>
#include <Foundation/NSDictionary.h>
#include <Foundation/NSException.h>
#include <Foundation/NSInvocation.h>
#include <Foundation/NSKeyValueCoding.h>
#include <Foundation/NSMethodSignature.h>
#if __has_include(<Foundation/NSNumber.h>)
#include <Foundation/NSNumber.h>
#endif
#include <Foundation/NSNull.h>
#include <Foundation/NSOrderedSet.h>
#include <Foundation/NSSet.h>
#include <Foundation/NSString.h>
#include <Foundation/NSValue.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* The runtime's strong-default instance variable setter, which the macOS SDK headers omit. */
extern void object_setIvarWithStrongDefault(id object, Ivar ivar, id value);

NSExceptionName const NSUndefinedKeyException = @"NSUnknownKeyException";
NSString *const NSTargetObjectUserInfoKey = @"NSTargetObjectUserInfoKey";
NSString *const NSUnknownUserInfoKey = @"NSUnknownUserInfoKey";

NSString *const NSAverageKeyValueOperator = @"avg";
NSString *const NSCountKeyValueOperator = @"count";
NSString *const NSDistinctUnionOfArraysKeyValueOperator = @"distinctUnionOfArrays";
NSString *const NSDistinctUnionOfObjectsKeyValueOperator = @"distinctUnionOfObjects";
NSString *const NSDistinctUnionOfSetsKeyValueOperator = @"distinctUnionOfSets";
NSString *const NSMaximumKeyValueOperator = @"max";
NSString *const NSMinimumKeyValueOperator = @"min";
NSString *const NSSumKeyValueOperator = @"sum";
NSString *const NSUnionOfArraysKeyValueOperator = @"unionOfArrays";
NSString *const NSUnionOfObjectsKeyValueOperator = @"unionOfObjects";
NSString *const NSUnionOfSetsKeyValueOperator = @"unionOfSets";

#pragma mark Accessor and variable lookup

typedef enum {
    KVUnsupported = 0,
    KVObject,
    KVChar,
    KVUnsignedChar,
    KVShort,
    KVUnsignedShort,
    KVInt,
    KVUnsignedInt,
    KVLong,
    KVUnsignedLong,
    KVLongLong,
    KVUnsignedLongLong,
    KVFloat,
    KVDouble,
    KVBool,
    KVStruct,
} KVKind;

static KVKind kv_kind(const char *type)
{
    switch (type[0]) {
    case '@':
    case '#':
        return KVObject;
    case 'c':
        return KVChar;
    case 'C':
        return KVUnsignedChar;
    case 's':
        return KVShort;
    case 'S':
        return KVUnsignedShort;
    case 'i':
        return KVInt;
    case 'I':
        return KVUnsignedInt;
    case 'l':
        return KVLong;
    case 'L':
        return KVUnsignedLong;
    case 'q':
        return KVLongLong;
    case 'Q':
        return KVUnsignedLongLong;
    case 'f':
        return KVFloat;
    case 'd':
        return KVDouble;
    case 'B':
        return KVBool;
    case '{':
        return KVStruct;
    default:
        return KVUnsupported;
    }
}

/* Builds the C name prefix + (capitalized?) key + suffix, or NULL for an empty name. */
char *kv_c_name(const char *prefix, const char *key, BOOL capitalize, const char *suffix)
{
    size_t plen = strlen(prefix);
    size_t klen = strlen(key);
    size_t slen = strlen(suffix);
    char *name = malloc(plen + klen + slen + 1);

    memcpy(name, prefix, plen);
    memcpy(name + plen, key, klen);
    memcpy(name + plen + klen, suffix, slen + 1);
    if (capitalize && klen > 0 && name[plen] >= 'a' && name[plen] <= 'z')
        name[plen] = (char)(name[plen] - 32);
    if (name[0] == '\0') {
        free(name);
        return NULL;
    }
    return name;
}

SEL kv_c_selector(const char *prefix, const char *key, BOOL capitalize, const char *suffix)
{
    char *name = kv_c_name(prefix, key, capitalize, suffix);
    if (name == NULL)
        return NULL;
    SEL sel = sel_registerName(name);
    free(name);
    return sel;
}

/* The first candidate that is an instance method of the receiver's class taking no arguments
   beyond self and _cmd and returning a type key-value coding can box. */
Method kv_getter_method(id object, const char *key, SEL *outSelector)
{
    static const struct {
        const char *prefix;
        BOOL capitalize;
    } candidates[] = {
        {"get", YES}, {"", NO}, {"is", YES}, {"_get", YES}, {"_", NO},
    };
    Class cls = object_getClass(object);

    for (size_t i = 0; i < sizeof candidates / sizeof candidates[0]; i++) {
        SEL sel = kv_c_selector(candidates[i].prefix, key, candidates[i].capitalize, "");
        if (sel == NULL)
            continue;
        Method method = class_getInstanceMethod(cls, sel);
        if (method == NULL || method_getNumberOfArguments(method) != 2)
            continue;
        char *returnType = method_copyReturnType(method);
        KVKind kind = kv_kind(returnType);
        BOOL voidReturn = returnType[0] == 'v';
        free(returnType);
        if (kind == KVUnsupported && !voidReturn)
            continue;
        *outSelector = sel;
        return method;
    }
    return NULL;
}

Method kv_setter_method(id object, const char *key, SEL *outSelector)
{
    static const struct {
        const char *prefix;
        BOOL capitalize;
    } candidates[] = {
        {"set", YES},
        {"_set", YES},
        {"setIs", YES},
    };
    Class cls = object_getClass(object);

    for (size_t i = 0; i < sizeof candidates / sizeof candidates[0]; i++) {
        SEL sel = kv_c_selector(candidates[i].prefix, key, candidates[i].capitalize, ":");
        if (sel == NULL)
            continue;
        Method method = class_getInstanceMethod(cls, sel);
        if (method == NULL || method_getNumberOfArguments(method) != 3)
            continue;
        char *argumentType = method_copyArgumentType(method, 2);
        KVKind kind = kv_kind(argumentType);
        free(argumentType);
        if (kind == KVUnsupported)
            continue;
        *outSelector = sel;
        return method;
    }
    return NULL;
}

Ivar kv_instance_variable(id object, const char *key)
{
    Class cls = object_getClass(object);

    static const struct {
        const char *prefix;
        BOOL capitalize;
    } candidates[] = {
        {"_", NO},
        {"_is", YES},
        {"", NO},
        {"is", YES},
    };

    for (size_t i = 0; i < sizeof candidates / sizeof candidates[0]; i++) {
        char *name = kv_c_name(candidates[i].prefix, key, candidates[i].capitalize, "");
        if (name == NULL)
            continue;
        Ivar ivar = class_getInstanceVariable(cls, name);
        free(name);
        if (ivar == NULL)
            continue;
        const char *type = ivar_getTypeEncoding(ivar);
        if (type == NULL || kv_kind(type) == KVUnsupported)
            continue;
        return ivar;
    }
    return NULL;
}

#pragma mark Conversion between objects and values

/* Removes the field names a compiler records in a struct's type encoding, as macOS's NSValue
   does: {CGPoint="x"d"y"d} becomes {CGPoint=dd}. */
static char *kv_canonical_type(const char *type)
{
    char *result = malloc(strlen(type) + 1);
    size_t out = 0;
    BOOL quoted = NO;

    for (const char *p = type; *p != '\0'; p++) {
        if (quoted) {
            if (*p == '"')
                quoted = NO;
            continue;
        }
        if (*p == '"') {
            quoted = YES;
            continue;
        }
        result[out++] = *p;
    }
    result[out] = '\0';
    return result;
}

static id kv_box(const char *type, const void *bytes)
{
    switch (kv_kind(type)) {
    case KVChar: {
        char value;
        memcpy(&value, bytes, sizeof value);
        return [NSNumber numberWithChar:value];
    }
    case KVUnsignedChar: {
        unsigned char value;
        memcpy(&value, bytes, sizeof value);
        return [NSNumber numberWithShort:(short)value];
    }
    case KVShort: {
        short value;
        memcpy(&value, bytes, sizeof value);
        return [NSNumber numberWithShort:value];
    }
    case KVUnsignedShort: {
        unsigned short value;
        memcpy(&value, bytes, sizeof value);
        return [NSNumber numberWithInt:(int)value];
    }
    case KVInt: {
        int value;
        memcpy(&value, bytes, sizeof value);
        return [NSNumber numberWithInt:value];
    }
    case KVUnsignedInt: {
        unsigned int value;
        memcpy(&value, bytes, sizeof value);
        return [NSNumber numberWithLongLong:(long long)value];
    }
    case KVLong: {
        long value;
        memcpy(&value, bytes, sizeof value);
        return [NSNumber numberWithLongLong:(long long)value];
    }
    case KVUnsignedLong: {
        unsigned long value;
        memcpy(&value, bytes, sizeof value);
        return [NSNumber numberWithUnsignedLongLong:(unsigned long long)value];
    }
    case KVLongLong: {
        long long value;
        memcpy(&value, bytes, sizeof value);
        return [NSNumber numberWithLongLong:value];
    }
    case KVUnsignedLongLong: {
        unsigned long long value;
        memcpy(&value, bytes, sizeof value);
        return [NSNumber numberWithUnsignedLongLong:value];
    }
    case KVFloat: {
        float value;
        memcpy(&value, bytes, sizeof value);
        return [NSNumber numberWithFloat:value];
    }
    case KVDouble: {
        double value;
        memcpy(&value, bytes, sizeof value);
        return [NSNumber numberWithDouble:value];
    }
    case KVBool: {
        bool value;
        memcpy(&value, bytes, sizeof value);
        return [NSNumber numberWithBool:value];
    }
    case KVStruct: {
        char *canonical = kv_canonical_type(type);
        id value = [NSValue valueWithBytes:bytes objCType:canonical];
        free(canonical);
        return value;
    }
    default:
        return nil;
    }
}

/* Sends the conversion selector named for the kind to the incoming object and stores the
   result. A type the selector does not exist on raises the runtime's unrecognized-selector
   exception, as macOS's key-value coding does. */
static void kv_unbox_scalar(id value, KVKind kind, void *out)
{
    switch (kind) {
    case KVChar: {
        char v = ((char (*)(id, SEL))objc_msgSend)(value, @selector(charValue));
        memcpy(out, &v, sizeof v);
        break;
    }
    case KVUnsignedChar: {
        unsigned char v =
            ((unsigned char (*)(id, SEL))objc_msgSend)(value, @selector(unsignedCharValue));
        memcpy(out, &v, sizeof v);
        break;
    }
    case KVShort: {
        short v = ((short (*)(id, SEL))objc_msgSend)(value, @selector(shortValue));
        memcpy(out, &v, sizeof v);
        break;
    }
    case KVUnsignedShort: {
        unsigned short v =
            ((unsigned short (*)(id, SEL))objc_msgSend)(value, @selector(unsignedShortValue));
        memcpy(out, &v, sizeof v);
        break;
    }
    case KVInt: {
        int v = ((int (*)(id, SEL))objc_msgSend)(value, @selector(intValue));
        memcpy(out, &v, sizeof v);
        break;
    }
    case KVUnsignedInt: {
        unsigned int v =
            ((unsigned int (*)(id, SEL))objc_msgSend)(value, @selector(unsignedIntValue));
        memcpy(out, &v, sizeof v);
        break;
    }
    case KVLong: {
        long v = ((long long (*)(id, SEL))objc_msgSend)(value, @selector(longLongValue));
        memcpy(out, &v, sizeof v);
        break;
    }
    case KVUnsignedLong: {
        unsigned long v = ((unsigned long long (*)(id, SEL))objc_msgSend)(value, @selector
                                                                          (unsignedLongLongValue));
        memcpy(out, &v, sizeof v);
        break;
    }
    case KVLongLong: {
        long long v = ((long long (*)(id, SEL))objc_msgSend)(value, @selector(longLongValue));
        memcpy(out, &v, sizeof v);
        break;
    }
    case KVUnsignedLongLong: {
        unsigned long long v = ((unsigned long long (*)(id, SEL))objc_msgSend)(
            value, @selector(unsignedLongLongValue));
        memcpy(out, &v, sizeof v);
        break;
    }
    case KVFloat: {
        float v = ((float (*)(id, SEL))objc_msgSend)(value, @selector(floatValue));
        memcpy(out, &v, sizeof v);
        break;
    }
    case KVDouble: {
        double v = ((double (*)(id, SEL))objc_msgSend)(value, @selector(doubleValue));
        memcpy(out, &v, sizeof v);
        break;
    }
    case KVBool: {
        bool v = ((bool (*)(id, SEL))objc_msgSend)(value, @selector(boolValue));
        memcpy(out, &v, sizeof v);
        break;
    }
    default:
        break;
    }
}

static void kv_copy_struct(id value, void *buffer, const char *type)
{
    NSUInteger size = 0;
    NSGetSizeAndAlignment(type, &size, NULL);
    memset(buffer, 0, size);
    ((void (*)(id, SEL, void *))objc_msgSend)(value, @selector(getValue:), buffer);
}

#pragma mark Calling accessors

static id kv_get_via_method(id object, SEL sel, Method method)
{
    char *returnType = method_copyReturnType(method);
    KVKind kind = kv_kind(returnType);
    id result;

    if (kind == KVObject) {
        free(returnType);
        return ((id(*)(id, SEL))objc_msgSend)(object, sel);
    }
    if (kind == KVStruct) {
        NSMethodSignature *signature =
            [NSMethodSignature signatureWithObjCTypes:method_getTypeEncoding(method)];
        NSInvocation *invocation = [NSInvocation invocationWithMethodSignature:signature];
        NSUInteger length = [signature methodReturnLength];
        void *buffer = calloc(1, length == 0 ? 1 : length);

        [invocation setTarget:object];
        [invocation setSelector:sel];
        [invocation invoke];
        if (length != 0)
            [invocation getReturnValue:buffer];
        result = [NSValue valueWithBytes:buffer objCType:[signature methodReturnType]];
        free(buffer);
        free(returnType);
        return result;
    }

    char buffer[16] = {0};
    switch (kind) {
#define KV_CALL_GET(kindName, typeName)                                                            \
    case kindName: {                                                                               \
        typeName value = ((typeName(*)(id, SEL))objc_msgSend)(object, sel);                        \
        memcpy(buffer, &value, sizeof value);                                                      \
        break;                                                                                     \
    }
        KV_CALL_GET(KVChar, char)
        KV_CALL_GET(KVUnsignedChar, unsigned char)
        KV_CALL_GET(KVShort, short)
        KV_CALL_GET(KVUnsignedShort, unsigned short)
        KV_CALL_GET(KVInt, int)
        KV_CALL_GET(KVUnsignedInt, unsigned int)
        KV_CALL_GET(KVLong, long)
        KV_CALL_GET(KVUnsignedLong, unsigned long)
        KV_CALL_GET(KVLongLong, long long)
        KV_CALL_GET(KVUnsignedLongLong, unsigned long long)
        KV_CALL_GET(KVFloat, float)
        KV_CALL_GET(KVDouble, double)
        KV_CALL_GET(KVBool, bool)
#undef KV_CALL_GET
    default:
        break;
    }
    result = kv_box(returnType, buffer);
    free(returnType);
    return result;
}

static void kv_set_via_method(id object, SEL sel, Method method, id value)
{
    char *argumentType = method_copyArgumentType(method, 2);
    KVKind kind = kv_kind(argumentType);

    if (kind == KVObject) {
        ((void (*)(id, SEL, id))objc_msgSend)(object, sel, value);
        free(argumentType);
        return;
    }
    if (kind == KVStruct) {
        NSMethodSignature *signature =
            [NSMethodSignature signatureWithObjCTypes:method_getTypeEncoding(method)];
        const char *type = [signature getArgumentTypeAtIndex:2];
        NSUInteger size = 0;
        NSGetSizeAndAlignment(type, &size, NULL);
        void *buffer = calloc(1, size == 0 ? 1 : size);
        NSInvocation *invocation = [NSInvocation invocationWithMethodSignature:signature];

        kv_copy_struct(value, buffer, type);
        [invocation setTarget:object];
        [invocation setSelector:sel];
        [invocation setArgument:buffer atIndex:2];
        [invocation invoke];
        free(buffer);
        free(argumentType);
        return;
    }

    char buffer[16] = {0};
    kv_unbox_scalar(value, kind, buffer);
    switch (kind) {
#define KV_CALL_SET(kindName, typeName)                                                            \
    case kindName: {                                                                               \
        typeName converted;                                                                        \
        memcpy(&converted, buffer, sizeof converted);                                              \
        ((void (*)(id, SEL, typeName))objc_msgSend)(object, sel, converted);                       \
        break;                                                                                     \
    }
        KV_CALL_SET(KVChar, char)
        KV_CALL_SET(KVUnsignedChar, unsigned char)
        KV_CALL_SET(KVShort, short)
        KV_CALL_SET(KVUnsignedShort, unsigned short)
        KV_CALL_SET(KVInt, int)
        KV_CALL_SET(KVUnsignedInt, unsigned int)
        KV_CALL_SET(KVLong, long)
        KV_CALL_SET(KVUnsignedLong, unsigned long)
        KV_CALL_SET(KVLongLong, long long)
        KV_CALL_SET(KVUnsignedLongLong, unsigned long long)
        KV_CALL_SET(KVFloat, float)
        KV_CALL_SET(KVDouble, double)
        KV_CALL_SET(KVBool, bool)
#undef KV_CALL_SET
    default:
        break;
    }
    free(argumentType);
}

#pragma mark Instance variables

static id kv_get_via_ivar(id object, Ivar ivar)
{
    const char *type = ivar_getTypeEncoding(ivar);
    KVKind kind = kv_kind(type);

    if (kind == KVObject)
        return object_getIvar(object, ivar);
    NSUInteger size = 0;
    NSGetSizeAndAlignment(type, &size, NULL);
    void *buffer = calloc(1, size == 0 ? 1 : size);
    memcpy(buffer, (char *)(void *)object + ivar_getOffset(ivar), size);
    id result = kv_box(type, buffer);
    free(buffer);
    return result;
}

static void kv_set_via_ivar(id object, Ivar ivar, id value)
{
    const char *type = ivar_getTypeEncoding(ivar);
    KVKind kind = kv_kind(type);

    if (kind == KVObject) {
        object_setIvarWithStrongDefault(object, ivar, value);
        return;
    }
    char *address = (char *)(void *)object + ivar_getOffset(ivar);
    if (kind == KVStruct) {
        kv_copy_struct(value, address, type);
        return;
    }
    char buffer[16] = {0};
    NSUInteger size = 0;
    NSGetSizeAndAlignment(type, &size, NULL);
    kv_unbox_scalar(value, kind, buffer);
    memcpy(address, buffer, size > sizeof buffer ? sizeof buffer : size);
}

#pragma mark Key paths

static NSArray *kv_split_path(NSString *path)
{
    NSUInteger length = [path length];
    NSMutableArray *parts = [NSMutableArray arrayWithCapacity:2];
    NSUInteger start = 0;

    for (NSUInteger i = 0; i < length; i++) {
        if ([path characterAtIndex:i] == '.') {
            [parts addObject:[path substringWithRange:NSMakeRange(start, i - start)]];
            start = i + 1;
        }
    }
    [parts addObject:[path substringWithRange:NSMakeRange(start, length - start)]];
    return parts;
}

#pragma mark Validation

static BOOL kv_validate(id object, id *ioValue, NSString *key, NSError **outError)
{
    const char *keyBytes = key == nil ? "" : [key UTF8String];
    if (keyBytes == NULL)
        keyBytes = "";
    char *name = kv_c_name("validate", keyBytes, YES, ":error:");
    if (name == NULL)
        return YES;
    SEL sel = sel_registerName(name);
    free(name);
    Method method = class_getInstanceMethod(object_getClass(object), sel);
    if (method == NULL || method_getNumberOfArguments(method) != 4)
        return YES;
    return ((BOOL(*)(id, SEL, id *, NSError **))method_getImplementation(method))(
        object, sel, ioValue, outError);
}

#pragma mark Collection operators

/* The collection operators of valueForKeyPath:, as macOS 26.3 evaluates them (probe
   foundation/kvc, sections operator-* and container cases):

   valueForKey: and valueForKeyPath: on an array, set or ordered set whose key starts with '@'
   name an operator up to the first '.' and the key path applied to each member after it.
   @count answers the receiver's count whatever follows it; any other operator without a
   following key path is an ordinary lookup of the operator's name, which fails with the
   undefined-key exception for that name. A dictionary answers @count with its count and
   raises the invalid-argument exception for any other operator that has a following key path.
   @sum, @avg, @min and @max work on arrays, sets and ordered sets; @unionOfObjects,
   @unionOfArrays and @unionOfSets on arrays only; @distinctUnionOfObjects,
   @distinctUnionOfArrays and @distinctUnionOfSets on arrays and sets, not ordered sets. An
   operator the receiver's class does not implement raises NSInvalidArgumentException with
   "[<Class address> valueForKeyPath:]: this class does not implement the <name> operation."

   @sum and @avg are NSDecimalNumber arithmetic over [value decimalValue] of each member's
   key-path value; nil values are skipped, @avg divides by the receiver's full count, an
   empty @sum is zero and an empty @avg, @min or @max is nil. @min and @max keep the first
   of equal values; strings compare with compare: and any other value is asked for its
   objCType first (so an NSNull or a string next to a number raises its unrecognised
   selector, as macOS does) and compared with compare:. Unions gather each member's value;
   the distinct ones accumulate in an NSMutableSet and answer [[set allObjects] for an array
   receiver or the mutable set itself for a set receiver; the plain ones answer the
   NSMutableArray they accumulated into. @unionOfArrays adds members' values with
   -addObjectsFromArray:, @unionOfSets the same into its array, and @distinctUnionOfSets
   merges them with -unionSet:, so a member of the wrong kind raises that method's
   NSInvalidArgumentException. */

enum {
    KVOpCount,
    KVOpSum,
    KVOpAvg,
    KVOpMin,
    KVOpMax,
    KVOpUnionOfObjects,
    KVOpDistinctUnionOfObjects,
    KVOpUnionOfArrays,
    KVOpDistinctUnionOfArrays,
    KVOpUnionOfSets,
    KVOpDistinctUnionOfSets,
    KVOpUnknown,
};

static const struct {
    const char *name;
    int op;
    BOOL arrays;
    BOOL sets;
    BOOL orderedSets;
} kv_operators[] = {
    {"count", KVOpCount, YES, YES, YES},
    {"sum", KVOpSum, YES, YES, YES},
    {"avg", KVOpAvg, YES, YES, YES},
    {"min", KVOpMin, YES, YES, YES},
    {"max", KVOpMax, YES, YES, YES},
    {"unionOfObjects", KVOpUnionOfObjects, YES, NO, NO},
    {"distinctUnionOfObjects", KVOpDistinctUnionOfObjects, YES, YES, NO},
    {"unionOfArrays", KVOpUnionOfArrays, YES, NO, NO},
    {"distinctUnionOfArrays", KVOpDistinctUnionOfArrays, YES, YES, NO},
    {"unionOfSets", KVOpUnionOfSets, YES, NO, NO},
    {"distinctUnionOfSets", KVOpDistinctUnionOfSets, YES, YES, NO},
};

/* NSDecimal is returned by value; the protocol makes the compiler use the right return
   convention for it on every architecture. */
@protocol KVDecimalValue
- (NSDecimal)decimalValue;
@end

static NSDecimal kv_decimal_of(id value)
{
    return [(id<KVDecimalValue>)value decimalValue];
}

/* Sums are NSDecimal arithmetic rather than -decimalNumberByAdding: because macOS's sums
   propagate a NaN operand to a NaN result instead of raising NSDecimalNumberOverflowException. */
static NSDecimal kv_decimal_sum(id collection, NSString *rest)
{
    NSDecimal total = [[NSDecimalNumber zero] decimalValue];

    for (id member in collection) {
        NSDecimal piece;

        id value = [member valueForKeyPath:rest];

        if (value == nil)
            continue;
        piece = kv_decimal_of(value);
        NSDecimalAdd(&total, &total, &piece, NSRoundPlain);
    }
    return total;
}

static id kv_distinct_result(id collection, NSMutableSet *values)
{
    return [collection isKindOfClass:[NSArray class]] ? [values allObjects] : values;
}

static id kv_evaluate_operator(id collection, int op, NSString *rest)
{
    switch (op) {
    case KVOpCount:
        return [NSNumber numberWithUnsignedInteger:[collection count]];
    case KVOpSum:
        return [NSDecimalNumber decimalNumberWithDecimal:kv_decimal_sum(collection, rest)];
    case KVOpAvg: {
        NSUInteger count = [collection count];
        NSDecimal total, divisor, quotient;

        if (count == 0)
            return nil;
        total = kv_decimal_sum(collection, rest);
        divisor = kv_decimal_of([NSNumber numberWithUnsignedInteger:count]);
        NSDecimalDivide(&quotient, &total, &divisor, NSRoundPlain);
        return [NSDecimalNumber decimalNumberWithDecimal:quotient];
    }
    case KVOpMin:
    case KVOpMax: {
        id best = nil;

        for (id member in collection) {
            id value = [member valueForKeyPath:rest];
            NSComparisonResult order;

            if (value == nil)
                continue;
            if (best == nil) {
                best = value;
                continue;
            }
            if ([best isKindOfClass:[NSString class]] && [value isKindOfClass:[NSString class]]) {
                order = [(NSString *)best compare:value];
            }
            else {
                /* macOS asks the candidate for its objCType first, so a value that is not a
                   number raises its unrecognised selector here. */
                (void)((const char *(*)(id, SEL))objc_msgSend)(value, @selector(objCType));
                order = [(NSNumber *)best compare:value];
            }
            if ((op == KVOpMin && order == NSOrderedDescending) ||
                (op == KVOpMax && order == NSOrderedAscending))
                best = value;
        }
        return best;
    }
    case KVOpUnionOfObjects: {
        NSMutableArray *values = [NSMutableArray array];

        for (id member in collection) {
            id value = [member valueForKeyPath:rest];

            if (value != nil)
                [values addObject:value];
        }
        return values;
    }
    case KVOpDistinctUnionOfObjects: {
        NSMutableSet *values = [NSMutableSet set];

        for (id member in collection) {
            id value = [member valueForKeyPath:rest];

            if (value != nil)
                [values addObject:value];
        }
        return kv_distinct_result(collection, values);
    }
    case KVOpUnionOfArrays:
    case KVOpUnionOfSets: {
        NSMutableArray *values = [NSMutableArray array];

        for (id member in collection) {
            id value = [member valueForKeyPath:rest];

            if (value != nil)
                [values addObjectsFromArray:value];
        }
        return values;
    }
    case KVOpDistinctUnionOfArrays: {
        NSMutableSet *values = [NSMutableSet set];

        for (id member in collection) {
            id value = [member valueForKeyPath:rest];

            if (value != nil)
                [values addObjectsFromArray:value];
        }
        return kv_distinct_result(collection, values);
    }
    case KVOpDistinctUnionOfSets: {
        NSMutableSet *values = [NSMutableSet set];

        for (id member in collection) {
            id value = [member valueForKeyPath:rest];

            if (value != nil)
                [values unionSet:value];
        }
        return kv_distinct_result(collection, values);
    }
    default:
        return nil;
    }
}

/* Called for a key or key path that starts with '@' on a collection. */
static id kv_collection_value_for_key_path(id collection, NSString *keyPath)
{
    NSUInteger length = [keyPath length];
    NSUInteger dot = length;
    NSString *name, *rest;

    for (NSUInteger i = 1; i < length; i++) {
        if ([keyPath characterAtIndex:i] == '.') {
            dot = i;
            break;
        }
    }
    name = dot < length ? [keyPath substringWithRange:NSMakeRange(1, dot - 1)]
                        : [keyPath substringFromIndex:1];
    if ([name isEqualToString:@"count"])
        return [NSNumber numberWithUnsignedInteger:[collection count]];
    if (dot == length)
        return [collection valueForUndefinedKey:name];
    rest = [keyPath substringFromIndex:dot + 1];

    const char *bytes = [name UTF8String];
    BOOL isArray = [collection isKindOfClass:[NSArray class]];
    BOOL isSet = [collection isKindOfClass:[NSSet class]];
    BOOL isOrderedSet = [collection isKindOfClass:[NSOrderedSet class]];
    BOOL supported = NO;
    int op = KVOpUnknown;

    if (bytes != NULL) {
        for (size_t i = 0; i < sizeof kv_operators / sizeof kv_operators[0]; i++) {
            if (strcmp(bytes, kv_operators[i].name) != 0)
                continue;
            op = kv_operators[i].op;
            supported = (isArray && kv_operators[i].arrays) || (isSet && kv_operators[i].sets) ||
                        (isOrderedSet && kv_operators[i].orderedSets);
            break;
        }
    }
    if (!supported)
        _NSRaise(NSInvalidArgumentException,
                 @"[<%s %p> valueForKeyPath:]: this class does not implement the %@ operation.",
                 object_getClassName(collection), (void *)collection, name);
    return kv_evaluate_operator(collection, op, rest);
}

/* The body of -valueForKeyPath: for objects that are not collections. */
static id kv_object_value_for_key_path(id object, NSString *keyPath)
{
    if (keyPath == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s valueForKey:]: attempt to retrieve a value for a nil key",
                 object_getClassName(object));
    NSArray *keys = kv_split_path(keyPath);
    NSUInteger count = [keys count];

    for (NSUInteger i = 0; i < count; i++)
        object = [object valueForKey:[keys objectAtIndex:i]];
    return object;
}

#pragma mark Undefined keys

/* Both undefined-key methods raise the same exception, whose userInfo names the receiver and the
   key as macOS's does. */
static id kv_raise_undefined(id object, NSString *selectorName, NSString *key)
    __attribute__((noreturn));

static id kv_raise_undefined(id object, NSString *selectorName, NSString *key)
{
    NSString *reason = [NSString
        stringWithFormat:@"[<%s %p> %@:]: this class is not key value coding-compliant for the "
                         @"key %@.",
                         object_getClassName(object), (void *)object, selectorName, key];
    NSDictionary *info =
        [NSDictionary dictionaryWithObjectsAndKeys:object, NSTargetObjectUserInfoKey, key,
                                                   NSUnknownUserInfoKey, nil];
    @throw [NSException exceptionWithName:NSUndefinedKeyException reason:reason userInfo:info];
}

#pragma mark NSObject

@implementation NSObject (NSKeyValueCoding)

+ (BOOL)accessInstanceVariablesDirectly
{
    return YES;
}

- (id)valueForKey:(NSString *)key
{
    if (key == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s valueForKey:]: attempt to retrieve a value for a nil key",
                 object_getClassName(self));
    const char *keyBytes = [key UTF8String];
    if (keyBytes != NULL) {
        SEL sel = NULL;
        Method method = kv_getter_method(self, keyBytes, &sel);
        if (method != NULL)
            return kv_get_via_method(self, sel, method);
        id collection = kv_collection_get_proxy(self, key);
        if (collection != nil)
            return collection;
        if ([[self class] accessInstanceVariablesDirectly]) {
            Ivar ivar = kv_instance_variable(self, keyBytes);
            if (ivar != NULL)
                return kv_get_via_ivar(self, ivar);
        }
    }
    return [self valueForUndefinedKey:key];
}

- (void)setValue:(id)value forKey:(NSString *)key
{
    if (key == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s setValue:forKey:]: attempt to set a value for a nil key",
                 object_getClassName(self));
    const char *keyBytes = [key UTF8String];
    if (keyBytes == NULL) {
        [self setValue:value forUndefinedKey:key];
        return;
    }
    SEL sel = NULL;
    Method method = kv_setter_method(self, keyBytes, &sel);
    if (method != NULL) {
        char *argumentType = method_copyArgumentType(method, 2);
        KVKind kind = kv_kind(argumentType);
        free(argumentType);
        if (value == nil && kind != KVObject) {
            [self setNilValueForKey:key];
            return;
        }
        kv_set_via_method(self, sel, method, value);
        return;
    }
    if ([[self class] accessInstanceVariablesDirectly]) {
        Ivar ivar = kv_instance_variable(self, keyBytes);
        if (ivar != NULL) {
            KVKind kind = kv_kind(ivar_getTypeEncoding(ivar));
            if (value == nil && kind != KVObject) {
                [self setNilValueForKey:key];
                return;
            }
            kv_set_via_ivar(self, ivar, value);
            return;
        }
    }
    [self setValue:value forUndefinedKey:key];
}

- (id)valueForKeyPath:(NSString *)keyPath
{
    return kv_object_value_for_key_path(self, keyPath);
}

- (void)setValue:(id)value forKeyPath:(NSString *)keyPath
{
    if (keyPath == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s setValue:forKey:]: attempt to set a value for a nil key",
                 object_getClassName(self));
    NSArray *keys = kv_split_path(keyPath);
    NSUInteger count = [keys count];

    if (count == 1) {
        [self setValue:value forKey:keyPath];
        return;
    }
    id object = self;
    for (NSUInteger i = 0; i + 1 < count; i++)
        object = [object valueForKey:[keys objectAtIndex:i]];
    [object setValue:value forKey:[keys lastObject]];
}

- (id)valueForUndefinedKey:(NSString *)key
{
    return kv_raise_undefined(self, @"valueForUndefinedKey", key);
}

- (void)setValue:(id)value forUndefinedKey:(NSString *)key
{
    (void)value;
    kv_raise_undefined(self, @"setValue:forUndefinedKey", key);
}

- (void)setNilValueForKey:(NSString *)key
{
    _NSRaise(NSInvalidArgumentException,
             @"[<%s %p> setNilValueForKey]: could not set nil as the value for the key %@.",
             object_getClassName(self), (void *)self, key);
}

- (NSDictionary *)dictionaryWithValuesForKeys:(NSArray *)keys
{
    NSUInteger count = [keys count];
    NSMutableDictionary *values = [NSMutableDictionary dictionaryWithCapacity:count];

    for (NSUInteger i = 0; i < count; i++) {
        NSString *key = [keys objectAtIndex:i];
        id value = [self valueForKey:key];
        [values setObject:value == nil ? [NSNull null] : value forKey:key];
    }
    return [[values copy] autorelease];
}

- (void)setValuesForKeysWithDictionary:(NSDictionary *)keyedValues
{
    for (NSString *key in keyedValues) {
        id value = [keyedValues objectForKey:key];

        [self setValue:value == [NSNull null] ? nil : value forKey:key];
    }
}

- (BOOL)validateValue:(id *)ioValue forKey:(NSString *)inKey error:(NSError **)outError
{
    return kv_validate(self, ioValue, inKey, outError);
}

- (BOOL)validateValue:(id *)ioValue forKeyPath:(NSString *)inKeyPath error:(NSError **)outError
{
    if (inKeyPath == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s valueForKey:]: attempt to retrieve a value for a nil key",
                 object_getClassName(self));
    NSArray *keys = kv_split_path(inKeyPath);
    NSUInteger count = [keys count];
    id object = self;

    for (NSUInteger i = 0; i + 1 < count; i++)
        object = [object valueForKey:[keys objectAtIndex:i]];
    return [object validateValue:ioValue forKey:[keys lastObject] error:outError];
}

- (NSMutableArray *)mutableArrayValueForKey:(NSString *)key
{
    if (key == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s mutableArrayValueForKey:]: attempt to retrieve a value for a nil key",
                 object_getClassName(self));
    return kv_mutable_array_proxy(self, key);
}

- (NSMutableSet *)mutableSetValueForKey:(NSString *)key
{
    if (key == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s mutableSetValueForKey:]: attempt to retrieve a value for a nil key",
                 object_getClassName(self));
    return kv_mutable_set_proxy(self, key);
}

- (NSMutableOrderedSet *)mutableOrderedSetValueForKey:(NSString *)key
{
    if (key == nil)
        _NSRaise(
            NSInvalidArgumentException,
            @"*** -[%s mutableOrderedSetValueForKey:]: attempt to retrieve a value for a nil key",
            object_getClassName(self));
    return kv_mutable_ordered_set_proxy(self, key);
}

- (NSMutableArray *)mutableArrayValueForKeyPath:(NSString *)keyPath
{
    if (keyPath == nil)
        _NSRaise(
            NSInvalidArgumentException,
            @"*** -[%s mutableArrayValueForKeyPath:]: attempt to retrieve a value for a nil key",
            object_getClassName(self));
    NSArray *keys = kv_split_path(keyPath);
    id object = self;

    for (NSUInteger i = 0; i + 1 < [keys count]; i++)
        object = [object valueForKey:[keys objectAtIndex:i]];
    return [object mutableArrayValueForKey:[keys lastObject]];
}

- (NSMutableSet *)mutableSetValueForKeyPath:(NSString *)keyPath
{
    if (keyPath == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s mutableSetValueForKeyPath:]: attempt to retrieve a value for a nil key",
                 object_getClassName(self));
    NSArray *keys = kv_split_path(keyPath);
    id object = self;

    for (NSUInteger i = 0; i + 1 < [keys count]; i++)
        object = [object valueForKey:[keys objectAtIndex:i]];
    return [object mutableSetValueForKey:[keys lastObject]];
}

- (NSMutableOrderedSet *)mutableOrderedSetValueForKeyPath:(NSString *)keyPath
{
    if (keyPath == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s mutableOrderedSetValueForKeyPath:]: attempt to retrieve a value for a "
                 @"nil key",
                 object_getClassName(self));
    NSArray *keys = kv_split_path(keyPath);
    id object = self;

    for (NSUInteger i = 0; i + 1 < [keys count]; i++)
        object = [object valueForKey:[keys objectAtIndex:i]];
    return [object mutableOrderedSetValueForKey:[keys lastObject]];
}

@end

#pragma mark Collections

/* The collection classes' side of key-value coding: an '@' key or key path is an operator,
   anything else maps valueForKey: over the members (CoreFoundation's own methods do the
   same for plain keys; these categories replace them so the operator keys reach the code
   above). Arrays and ordered sets keep NSNull for members whose value is nil; sets leave
   those members out. */

@implementation NSArray (NSKeyValueCodingCollections)

- (id)valueForKey:(NSString *)key
{
    NSMutableArray *values;

    if (key != nil && [key hasPrefix:@"@"])
        return kv_collection_value_for_key_path(self, key);
    values = [NSMutableArray arrayWithCapacity:[self count]];
    for (id object in self) {
        id value = [object valueForKey:key];

        [values addObject:value == nil ? [NSNull null] : value];
    }
    return [[values copy] autorelease];
}

- (id)valueForKeyPath:(NSString *)keyPath
{
    if (keyPath != nil && [keyPath hasPrefix:@"@"])
        return kv_collection_value_for_key_path(self, keyPath);
    return kv_object_value_for_key_path(self, keyPath);
}

@end

@implementation NSSet (NSKeyValueCodingCollections)

- (id)valueForKey:(NSString *)key
{
    NSMutableSet *values;

    if (key != nil && [key hasPrefix:@"@"])
        return kv_collection_value_for_key_path(self, key);
    values = [NSMutableSet set];
    for (id object in self) {
        id value = [object valueForKey:key];

        if (value != nil)
            [values addObject:value];
    }
    return [[values copy] autorelease];
}

- (id)valueForKeyPath:(NSString *)keyPath
{
    if (keyPath != nil && [keyPath hasPrefix:@"@"])
        return kv_collection_value_for_key_path(self, keyPath);
    return kv_object_value_for_key_path(self, keyPath);
}

@end

@implementation NSOrderedSet (NSKeyValueCodingCollections)

- (id)valueForKey:(NSString *)key
{
    NSMutableOrderedSet *values;

    if (key != nil && [key hasPrefix:@"@"])
        return kv_collection_value_for_key_path(self, key);
    values = [[[NSMutableOrderedSet alloc] init] autorelease];
    for (id object in self) {
        id value = [object valueForKey:key];

        if (value != nil)
            [values addObject:value];
    }
    return [NSOrderedSet orderedSetWithOrderedSet:values];
}

- (id)valueForKeyPath:(NSString *)keyPath
{
    if (keyPath != nil && [keyPath hasPrefix:@"@"])
        return kv_collection_value_for_key_path(self, keyPath);
    return kv_object_value_for_key_path(self, keyPath);
}

@end

@implementation NSDictionary (NSKeyValueCodingCollections)

- (id)valueForKeyPath:(NSString *)keyPath
{
    if (keyPath != nil && [keyPath hasPrefix:@"@"])
        return kv_collection_value_for_key_path(self, keyPath);
    return kv_object_value_for_key_path(self, keyPath);
}

@end
