/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSIndexPath (ADR-499). Up to four indexes that are small enough are in the pointer itself; a
 * longer path, and one of a subclass, is an object. Nothing outside this file reads the pointer.
 */

#include "FoundationPrivate.h"

#include <stdlib.h>
#include <string.h>

@interface NSIndexPath () {
  @package
    NSUInteger _length;
    /* In the object itself, or for an object of a subclass in a block of memory. */
    NSUInteger *_indexes;
}
@end

/* The 60 bits of a tagged pointer: three for the length, the others in equal parts for the
   indexes. */
#define LENGTH_BITS 3
#define TAGGED_MAX 4
static unsigned const indexBits[TAGGED_MAX + 1] = {0, 57, 28, 19, 14};

/* More indexes than this no address space holds. */
#define LENGTH_MAX ((NSUInteger)NSIntegerMax / 2 / sizeof(NSUInteger))

/* The path as a pointer, or nil if it does not fit. */
static NSIndexPath *taggedPath(NSUInteger const *indexes, NSUInteger length)
{
    uintptr_t payload = length;

    if (length > TAGGED_MAX || !_objc_taggedPointersEnabled())
        return nil;
    for (NSUInteger i = 0; i < length; i++) {
        if (indexes[i] >> indexBits[length] != 0)
            return nil;
        payload |= (uintptr_t)indexes[i] << (LENGTH_BITS + i * indexBits[length]);
    }
    return (NSIndexPath *)_objc_makeTaggedPointer(OBJC_TAG_NSIndexPath, payload);
}

/* The indexes of any path. `buffer` is for those of a tagged one. */
static NSUInteger const *indexesOf(NSIndexPath *path, NSUInteger buffer[TAGGED_MAX],
                                   NSUInteger *length)
{
    uintptr_t payload;
    unsigned bits;

    if (!_objc_isTaggedPointer(path)) {
        *length = path->_length;
        return path->_indexes;
    }
    payload = _objc_getTaggedPointerValue(path);
    *length = payload & ((1 << LENGTH_BITS) - 1);
    bits = indexBits[*length];
    for (NSUInteger i = 0; i < *length; i++)
        buffer[i] = (payload >> (LENGTH_BITS + i * bits)) & (((uintptr_t)1 << bits) - 1);
    return buffer;
}

__attribute__((noreturn)) static void raiseNoMemory(SEL selector, NSUInteger length)
{
    _NSRaise(NSMallocException, @"*** -[NSIndexPath %s]: no memory for %lu indexes",
             sel_getName(selector), (unsigned long)length);
}

/* An object with room for the indexes. */
static NSIndexPath *createPath(SEL selector, NSUInteger length)
{
    NSIndexPath *const path =
        length > LENGTH_MAX
            ? nil
            : class_createInstance([NSIndexPath class], length * sizeof(NSUInteger));

    if (path == nil)
        raiseNoMemory(selector, length);
    path->_indexes = object_getIndexedIvars(path);
    path->_length = length;
    return path;
}

__attribute__((noreturn)) static void raiseNoIndexes(SEL selector, NSUInteger length)
{
    _NSRaise(NSInvalidArgumentException,
             @"*** -[NSIndexPath %s]: the list of indexes is NULL but its length is %lu",
             sel_getName(selector), (unsigned long)length);
}

/* A path of this class itself, as a pointer or an object, with a reference for the caller. */
static NSIndexPath *newPath(SEL selector, NSUInteger const *indexes, NSUInteger length)
{
    NSIndexPath *path = taggedPath(indexes, length);

    if (path != nil)
        return path;
    path = createPath(selector, length);
    if (length > 0)
        memcpy(path->_indexes, indexes, length * sizeof(NSUInteger));
    return path;
}

@implementation NSIndexPath

/* Before there can be a path in a pointer. An initializer of the library would be too late: a
   program that links CoreFoundation alone runs its own before those of Foundation (ADR-327). */
+ (void)initialize
{
    if (self == [NSIndexPath class])
        _objc_registerTaggedPointerClass(OBJC_TAG_NSIndexPath, self);
}

/* Without memory it raises, as the other collections do, where NSObject ends the program. */
+ (instancetype)allocWithZone:(NSZone *)zone
{
    (void)zone;
    return _NSCreateInstance(self, _cmd);
}

+ (instancetype)indexPathWithIndex:(NSUInteger)index
{
    return [self indexPathWithIndexes:&index length:1];
}

+ (instancetype)indexPathWithIndexes:(const NSUInteger[])indexes length:(NSUInteger)length
{
    if (self == [NSIndexPath class] && (indexes != NULL || length == 0))
        return [newPath(_cmd, indexes, length) autorelease];
    return [[[self alloc] initWithIndexes:indexes length:length] autorelease];
}

- (instancetype)init
{
    return [self initWithIndexes:NULL length:0];
}

- (instancetype)initWithIndex:(NSUInteger)index
{
    return [self initWithIndexes:&index length:1];
}

- (instancetype)initWithIndexes:(const NSUInteger[])indexes length:(NSUInteger)length
{
    if ((self = [super init]) == nil)
        return nil;
    if (indexes == NULL && length > 0) {
        [self autorelease];
        raiseNoIndexes(_cmd, length);
    }
    if (object_getClass(self) == [NSIndexPath class]) {
        [self release];
        return newPath(_cmd, indexes, length);
    }
    if (length > 0) {
        _indexes = length > LENGTH_MAX ? NULL : malloc(length * sizeof(NSUInteger));
        if (_indexes == NULL) {
            [self autorelease];
            raiseNoMemory(_cmd, length);
        }
        memcpy(_indexes, indexes, length * sizeof(NSUInteger));
        _length = length;
    }
    return self;
}

- (void)dealloc
{
    if (object_getClass(self) != [NSIndexPath class])
        free(_indexes);
    [super dealloc];
}

/* A path does not change. */
- (id)copyWithZone:(NSZone *)zone
{
    (void)zone;
    return [self retain];
}

- (NSIndexPath *)indexPathByAddingIndex:(NSUInteger)index
{
    NSUInteger buffer[TAGGED_MAX], length;
    NSUInteger const *const indexes = indexesOf(self, buffer, &length);
    NSIndexPath *path;

    if (length < TAGGED_MAX) {
        NSUInteger more[TAGGED_MAX];

        if (length > 0)
            memcpy(more, indexes, length * sizeof(NSUInteger));
        more[length] = index;
        return [NSIndexPath indexPathWithIndexes:more length:length + 1];
    }
    path = createPath(_cmd, length + 1);
    memcpy(path->_indexes, indexes, length * sizeof(NSUInteger));
    path->_indexes[length] = index;
    return [path autorelease];
}

/* An empty path stays as it is. */
- (NSIndexPath *)indexPathByRemovingLastIndex
{
    NSUInteger buffer[TAGGED_MAX], length;
    NSUInteger const *const indexes = indexesOf(self, buffer, &length);

    return [NSIndexPath indexPathWithIndexes:indexes length:length == 0 ? 0 : length - 1];
}

- (NSUInteger)length
{
    NSUInteger buffer[TAGGED_MAX], length;

    indexesOf(self, buffer, &length);
    return length;
}

- (NSUInteger)indexAtPosition:(NSUInteger)position
{
    NSUInteger buffer[TAGGED_MAX], length;
    NSUInteger const *const indexes = indexesOf(self, buffer, &length);

    return position < length ? indexes[position] : NSNotFound;
}

- (void)getIndexes:(NSUInteger *)indexes
{
    [self getIndexes:indexes range:NSMakeRange(0, [self length])];
}

- (void)getIndexes:(NSUInteger *)indexes range:(NSRange)positionRange
{
    NSUInteger buffer[TAGGED_MAX], length;
    NSUInteger const *const mine = indexesOf(self, buffer, &length);

    if (positionRange.location > length || positionRange.length > length - positionRange.location)
        _NSRaise(NSRangeException, @"*** -[NSIndexPath %s]: range {%lu, %lu} beyond length %lu",
                 sel_getName(_cmd), (unsigned long)positionRange.location,
                 (unsigned long)positionRange.length, (unsigned long)length);
    if (positionRange.length > 0)
        memcpy(indexes, mine + positionRange.location, positionRange.length * sizeof(NSUInteger));
}

/* The order of the nodes when each comes before its children. */
- (NSComparisonResult)compare:(NSIndexPath *)otherObject
{
    NSUInteger myBuffer[TAGGED_MAX], theirBuffer[TAGGED_MAX], myLength, theirLength;
    NSUInteger const *const mine = indexesOf(self, myBuffer, &myLength);
    NSUInteger const *theirs;

    if (otherObject == nil)
        _NSRaise(NSInvalidArgumentException, @"*** -[NSIndexPath compare:]: nil argument");
    theirs = indexesOf(otherObject, theirBuffer, &theirLength);
    for (NSUInteger i = 0; i < myLength && i < theirLength; i++) {
        if (mine[i] != theirs[i])
            return mine[i] < theirs[i] ? NSOrderedAscending : NSOrderedDescending;
    }
    if (myLength == theirLength)
        return NSOrderedSame;
    return myLength < theirLength ? NSOrderedAscending : NSOrderedDescending;
}

- (BOOL)isEqual:(id)object
{
    return object == self || ([object isKindOfClass:[NSIndexPath class]] &&
                              [self compare:(NSIndexPath *)object] == NSOrderedSame);
}

/* For one index what macOS 26.3 was measured to give. */
- (NSUInteger)hash
{
    NSUInteger buffer[TAGGED_MAX], length;
    NSUInteger const *const indexes = indexesOf(self, buffer, &length);
    NSUInteger hash = length == 0 ? 0 : (indexes[0] << 8) + 14;

    for (NSUInteger i = 1; i < length; i++)
        hash = hash * 31 + indexes[i];
    return hash;
}

- (NSString *)description
{
    NSUInteger buffer[TAGGED_MAX], length;
    NSUInteger const *const indexes = indexesOf(self, buffer, &length);
    CFMutableStringRef const text = CFStringCreateMutable(kCFAllocatorDefault, 0);

    if (text == NULL)
        raiseNoMemory(_cmd, length);
    [(id)text autorelease];
    CFStringAppendFormat(text, NULL, CFSTR("<%s: %p> {length = %lu, path = "),
                         object_getClassName(self), self, (unsigned long)length);
    for (NSUInteger i = 0; i < length; i++)
        CFStringAppendFormat(text, NULL, i == 0 ? CFSTR("%lu") : CFSTR(" - %lu"),
                             (unsigned long)indexes[i]);
    CFStringAppend(text, CFSTR("}"));
    return (NSString *)text;
}

@end
