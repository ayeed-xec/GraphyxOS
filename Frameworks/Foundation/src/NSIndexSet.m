/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSIndexSet and NSMutableIndexSet: sorted ranges that neither touch nor overlap (ADR-499). One
 * range is in the object, more are in a block of memory with free room before and behind them, so
 * that a change moves only the ranges on its shorter side.
 */

#include "FoundationPrivate.h"

#include <dispatch/dispatch.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#pragma clang diagnostic ignored "-Wobjc-designated-initializers"

@interface NSIndexSet () {
  @package
    NSRange *_ranges;
    NSUInteger _rangeCount;
    NSUInteger _count;
    union {
        NSRange one;
        struct {
            NSUInteger before, capacity;
        } block;
    } _room;
    /* Changes with every change, so that an enumeration knows. */
    NSUInteger _changes;
}
@end

/* More ranges than this no address space holds. */
#define RANGES_MAX ((NSUInteger)NSIntegerMax / 4 / sizeof(NSRange))

typedef void (^RangeBlock)(NSRange range, BOOL *stop);
typedef void (^IndexBlock)(NSUInteger index, BOOL *stop);
typedef BOOL (^IndexTest)(NSUInteger index, BOOL *stop);

#pragma mark Checks

__attribute__((noreturn)) static void raiseNoMemory(id self, SEL selector)
{
    _NSRaise(NSMallocException, @"*** -[%s %s]: no memory for the ranges",
             object_getClassName(self), sel_getName(selector));
}

/* NSNotFound says that there is no index, so it cannot be one. */
static void checkRange(id self, SEL selector, NSRange range)
{
    if (range.location > NSNotFound || range.length > NSNotFound - range.location)
        _NSRaise(NSRangeException,
                 @"*** -[%s %s]: Range {%lu, %lu} exceeds maximum index value of NSNotFound - 1",
                 object_getClassName(self), sel_getName(selector), (unsigned long)range.location,
                 (unsigned long)range.length);
}

static void checkIndex(id self, SEL selector, NSUInteger index)
{
    if (index >= NSNotFound)
        _NSRaise(NSRangeException,
                 @"*** -[%s %s]: Index %lu exceeds maximum index value of NSNotFound - 1",
                 object_getClassName(self), sel_getName(selector), (unsigned long)index);
}

static void checkArgument(id self, SEL selector, const void *argument, const char *what)
{
    if (argument == NULL)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: %s cannot be nil",
                 object_getClassName(self), sel_getName(selector), what);
}

/* The part of a range that a question is about; what is past the last possible index is empty. */
static NSRange clip(NSRange range)
{
    if (range.location >= NSNotFound)
        return NSMakeRange(NSNotFound, 0);
    if (range.length > NSNotFound - range.location)
        range.length = NSNotFound - range.location;
    return range;
}

static NSRange const everything = {0, NSNotFound};

#pragma mark Ranges

/* The number of ranges that end at or before the index: the first that has it or a later one. */
static NSUInteger rangeFrom(NSIndexSet *set, NSUInteger index)
{
    NSUInteger low = 0, high = set->_rangeCount;

    while (low < high) {
        NSUInteger const middle = low + (high - low) / 2;

        if (NSMaxRange(set->_ranges[middle]) <= index)
            low = middle + 1;
        else
            high = middle;
    }
    return low;
}

static BOOL isInside(NSIndexSet *set)
{
    return set->_ranges == &set->_room.one;
}

static void freeRanges(NSIndexSet *set)
{
    if (!isInside(set))
        free(set->_ranges - set->_room.block.before);
}

/* The ranges go to a block that has them, and `before` free places in front of them. */
static void useBlock(NSIndexSet *set, NSRange *block, NSUInteger before, NSUInteger capacity)
{
    freeRanges(set);
    set->_ranges = block + before;
    set->_room.block.before = before;
    set->_room.block.capacity = capacity;
}

/* One place more at `place` when the shorter side, the front or the back, has no room. That side
   gets half of the free room, or all that a new block has, so this happens seldom. */
static BOOL makeRoom(NSIndexSet *set, NSUInteger place, NSUInteger gone, NSUInteger count,
                     BOOL front)
{
    NSUInteger const behind = set->_rangeCount - place - gone;
    NSUInteger const total = set->_rangeCount - gone + count;
    NSUInteger capacity = isInside(set) ? 1 : set->_room.block.capacity;
    NSRange const *const head = set->_ranges, *const tail = head + place + gone;
    NSRange *block, *target;
    NSUInteger before;

    if (capacity >= total && capacity - total >= total / 2) {
        block = set->_ranges - set->_room.block.before;
        before = front ? (capacity - total + 1) / 2 : (capacity - total) / 2;
        target = block + before;
        /* To the back when the front had no room, and the other way round. */
        if (front)
            memmove(target + place + count, tail, behind * sizeof(NSRange));
        memmove(target, head, place * sizeof(NSRange));
        if (!front)
            memmove(target + place + count, tail, behind * sizeof(NSRange));
        set->_ranges = target;
        set->_room.block.before = before;
        return YES;
    }
    capacity = capacity * 2 > total ? capacity * 2 : total;
    block = capacity > RANGES_MAX ? NULL : malloc(capacity * sizeof(NSRange));
    if (block == NULL)
        return NO;
    before = front ? capacity - total : 0;
    memcpy(block + before, head, place * sizeof(NSRange));
    memcpy(block + before + place + count, tail, behind * sizeof(NSRange));
    useBlock(set, block, before, capacity);
    return YES;
}

/* Puts `count` places at `place` for the `gone` ranges there, at most one more than those. False,
   and nothing has changed, if there is no memory. */
static BOOL makePlaces(NSIndexSet *set, NSUInteger place, NSUInteger gone, NSUInteger count)
{
    NSUInteger const behind = set->_rangeCount - place - gone;
    BOOL const front = place < behind;

    if (count > gone) {
        NSUInteger const before = isInside(set) ? 0 : set->_room.block.before;
        NSUInteger const capacity = isInside(set) ? 1 : set->_room.block.capacity;

        if (front ? before == 0 : before + set->_rangeCount == capacity) {
            if (!makeRoom(set, place, gone, count, front))
                return NO;
        }
        else if (front) {
            memmove(set->_ranges - 1, set->_ranges, place * sizeof(NSRange));
            set->_ranges--;
            set->_room.block.before--;
        }
        else {
            memmove(set->_ranges + place + count, set->_ranges + place + gone,
                    behind * sizeof(NSRange));
        }
    }
    else if (count < gone && front) {
        memmove(set->_ranges + (gone - count), set->_ranges, place * sizeof(NSRange));
        set->_ranges += gone - count;
        set->_room.block.before += gone - count;
    }
    else if (count < gone) {
        memmove(set->_ranges + place + count, set->_ranges + place + gone,
                behind * sizeof(NSRange));
    }
    set->_rangeCount = set->_rangeCount - gone + count;
    return YES;
}

static void addRange(NSIndexSet *set, SEL selector, NSRange range)
{
    NSUInteger start = range.location, end = NSMaxRange(range);
    NSUInteger first, last, gone = 0;

    if (range.length == 0)
        return;
    /* Ranges that touch become one, so those that end where this one starts count too. */
    if (set->_rangeCount == 0 || NSMaxRange(set->_ranges[set->_rangeCount - 1]) < start)
        first = set->_rangeCount;
    else
        first = start == 0 ? 0 : rangeFrom(set, start - 1);
    for (last = first; last < set->_rangeCount && set->_ranges[last].location <= end; last++)
        gone += set->_ranges[last].length;
    if (last > first) {
        if (set->_ranges[first].location < start)
            start = set->_ranges[first].location;
        if (NSMaxRange(set->_ranges[last - 1]) > end)
            end = NSMaxRange(set->_ranges[last - 1]);
    }
    if (!makePlaces(set, first, last - first, 1))
        raiseNoMemory(set, selector);
    set->_ranges[first] = NSMakeRange(start, end - start);
    set->_count += end - start - gone;
    set->_changes++;
}

static void removeRange(NSIndexSet *set, SEL selector, NSRange range)
{
    NSUInteger const start = range.location, end = NSMaxRange(range);
    NSUInteger const first = rangeFrom(set, start);
    NSUInteger last = first, kept = 0, gone = 0;
    NSRange keeps[2];

    if (range.length == 0)
        return;
    for (; last < set->_rangeCount && set->_ranges[last].location < end; last++)
        gone += set->_ranges[last].length;
    if (last == first)
        return;
    if (set->_ranges[first].location < start)
        keeps[kept++] =
            NSMakeRange(set->_ranges[first].location, start - set->_ranges[first].location);
    if (NSMaxRange(set->_ranges[last - 1]) > end)
        keeps[kept++] = NSMakeRange(end, NSMaxRange(set->_ranges[last - 1]) - end);
    if (!makePlaces(set, first, last - first, kept))
        raiseNoMemory(set, selector);
    set->_count -= gone;
    for (NSUInteger i = 0; i < kept; i++) {
        set->_ranges[first + i] = keeps[i];
        set->_count += keeps[i].length;
    }
    set->_changes++;
}

static void copyRanges(NSIndexSet *set, SEL selector, NSIndexSet *other)
{
    if (other->_rangeCount > 1) {
        NSRange *const block = malloc(other->_rangeCount * sizeof(NSRange));

        if (block == NULL) {
            [set release];
            raiseNoMemory(other, selector);
        }
        useBlock(set, block, 0, other->_rangeCount);
    }
    memcpy(set->_ranges, other->_ranges, other->_rangeCount * sizeof(NSRange));
    set->_rangeCount = other->_rangeCount;
    set->_count = other->_count;
}

/* The ranges of both sets, or those of `mine` without those of `theirs`, in one pass. */
static NSUInteger merge(NSRange *result, NSIndexSet *mine, NSIndexSet *theirs, BOOL add)
{
    NSRange const *a = mine->_ranges, *b = theirs->_ranges;
    NSRange const *const aEnd = a + mine->_rangeCount, *const bEnd = b + theirs->_rangeCount;
    NSUInteger count = 0;

    if (add) {
        while (a < aEnd || b < bEnd) {
            NSRange const next =
                b == bEnd || (a < aEnd && a->location <= b->location) ? *a++ : *b++;

            if (count > 0 && next.location <= NSMaxRange(result[count - 1])) {
                if (NSMaxRange(next) > NSMaxRange(result[count - 1]))
                    result[count - 1].length = NSMaxRange(next) - result[count - 1].location;
            }
            else {
                result[count++] = next;
            }
        }
        return count;
    }
    for (; a < aEnd; a++) {
        NSUInteger start = a->location, end = NSMaxRange(*a);

        while (b < bEnd && NSMaxRange(*b) <= start)
            b++;
        for (NSRange const *each = b; each < bEnd && each->location < end; each++) {
            if (each->location > start)
                result[count++] = NSMakeRange(start, each->location - start);
            start = NSMaxRange(*each);
        }
        if (start < end)
            result[count++] = NSMakeRange(start, end - start);
    }
    return count;
}

static void combine(NSIndexSet *set, SEL selector, NSIndexSet *other, BOOL add)
{
    NSUInteger const most = set->_rangeCount + other->_rangeCount;
    NSRange *ranges;

    /* A few ranges cost less one by one, and the set can be its own argument. */
    if (other->_rangeCount <= 4 && other != set) {
        for (NSUInteger i = 0; i < other->_rangeCount; i++)
            (add ? addRange : removeRange)(set, selector, other->_ranges[i]);
        return;
    }
    ranges = most > RANGES_MAX ? NULL : malloc((most == 0 ? 1 : most) * sizeof(NSRange));
    if (ranges == NULL)
        raiseNoMemory(set, selector);
    set->_rangeCount = merge(ranges, set, other, add);
    useBlock(set, ranges, 0, most == 0 ? 1 : most);
    set->_count = 0;
    for (NSUInteger i = 0; i < set->_rangeCount; i++)
        set->_count += ranges[i].length;
    set->_changes++;
}

#pragma mark Enumeration

/* The ranges, cut off at the ends of `limits`. A block that changes the set goes on with what is
   then in it, behind the last range it was given. */
static void eachRange(NSIndexSet *set, NSRange limits, BOOL reverse, RangeBlock block)
{
    NSUInteger low = limits.location, high = NSMaxRange(limits);
    BOOL stop = NO;

    while (low < high && !stop) {
        NSUInteger place = rangeFrom(set, reverse ? high - 1 : low);
        NSUInteger const changes = set->_changes;

        /* The last range that starts before `high`. */
        if (reverse && (place == set->_rangeCount || set->_ranges[place].location >= high)) {
            if (place == 0)
                return;
            place--;
        }
        while (place < set->_rangeCount && low < high) {
            NSRange const range = set->_ranges[place];
            NSUInteger const start = range.location > low ? range.location : low;
            NSUInteger const end = NSMaxRange(range) < high ? NSMaxRange(range) : high;

            if (start >= end)
                return;
            if (reverse)
                high = start;
            else
                low = end;
            block(NSMakeRange(start, end - start), &stop);
            if (stop)
                return;
            if (set->_changes != changes)
                break;
            if (reverse && place == 0)
                return;
            place = reverse ? place - 1 : place + 1;
        }
        if (place >= set->_rangeCount && set->_changes == changes)
            return;
    }
}

static void eachIndex(NSIndexSet *set, NSRange limits, NSEnumerationOptions options,
                      IndexBlock block)
{
    BOOL const reverse = (options & NSEnumerationReverse) != 0;
    NSUInteger low = limits.location, high = NSMaxRange(limits);
    __block BOOL again = YES;

    if ((options & NSEnumerationConcurrent) != 0) {
        _Atomic(BOOL) stopped = NO;
        _Atomic(BOOL) *const stoppedPointer = &stopped;

        eachRange(set, limits, reverse, ^(NSRange range, BOOL *stop) {
          dispatch_apply(range.length, DISPATCH_APPLY_AUTO, ^(size_t i) {
            BOOL stopNow = NO;

            if (atomic_load_explicit(stoppedPointer, memory_order_relaxed))
                return;
            block(reverse ? NSMaxRange(range) - 1 - i : range.location + i, &stopNow);
            if (stopNow)
                atomic_store_explicit(stoppedPointer, YES, memory_order_relaxed);
          });
          *stop = atomic_load_explicit(stoppedPointer, memory_order_relaxed);
        });
        return;
    }
    while (again) {
        __block NSUInteger next = NSNotFound;

        again = NO;
        eachRange(set, NSMakeRange(low, high - low), reverse, ^(NSRange range, BOOL *stop) {
          NSUInteger const changes = set->_changes;

          for (NSUInteger i = 0; i < range.length && !*stop; i++) {
              NSUInteger const index = reverse ? NSMaxRange(range) - 1 - i : range.location + i;

              block(index, stop);
              if (set->_changes != changes && !*stop) {
                  /* The rest of this range may be gone, so the search starts again behind it. */
                  next = index;
                  again = YES;
                  *stop = YES;
              }
          }
        });
        if (again && reverse)
            high = next;
        else if (again)
            low = next + 1;
    }
}

static NSUInteger firstPassing(NSIndexSet *set, NSRange limits, NSEnumerationOptions options,
                               IndexTest test)
{
    __block NSUInteger found = NSNotFound;

    /* Which of several is the first is only known if they are asked in order. */
    eachIndex(set, limits, options & ~(NSUInteger)NSEnumerationConcurrent,
              ^(NSUInteger index, BOOL *stop) {
                if (test(index, stop)) {
                    found = index;
                    *stop = YES;
                }
              });
    return found;
}

static NSIndexSet *allPassing(NSIndexSet *set, SEL selector, NSRange limits,
                              NSEnumerationOptions options, IndexTest test)
{
    NSMutableIndexSet *const passed = [[[NSMutableIndexSet alloc] init] autorelease];
    BOOL const concurrent = (options & NSEnumerationConcurrent) != 0;

    eachIndex(set, limits, options, ^(NSUInteger index, BOOL *stop) {
      if (!test(index, stop))
          return;
      if (concurrent) {
          @synchronized(passed) {
              addRange(passed, selector, NSMakeRange(index, 1));
          }
      }
      else {
          addRange(passed, selector, NSMakeRange(index, 1));
      }
    });
    return [[passed copy] autorelease];
}

@implementation NSIndexSet

#pragma mark Making

/* What every initializer starts with. */
static id prepare(NSIndexSet *self)
{
    if (self != nil)
        self->_ranges = &self->_room.one;
    return self;
}

/* One for the process, without references to count. */
static NSIndexSet *emptySet(void)
{
    static dispatch_once_t once;
    static NSIndexSet *empty;

    dispatch_once(&once, ^{
      empty = class_createInstance([NSIndexSet class], 0);
      prepare(empty);
    });
    if (empty == nil)
        _NSRaise(NSMallocException, @"*** +[NSIndexSet indexSet]: no memory");
    return empty;
}

/* Without memory it raises, as the other collections do, where NSObject ends the program. */
+ (instancetype)allocWithZone:(NSZone *)zone
{
    (void)zone;
    return _NSCreateInstance(self, _cmd);
}

+ (instancetype)indexSet
{
    return [[[self alloc] init] autorelease];
}

+ (instancetype)indexSetWithIndex:(NSUInteger)value
{
    return [[[self alloc] initWithIndex:value] autorelease];
}

+ (instancetype)indexSetWithIndexesInRange:(NSRange)range
{
    return [[[self alloc] initWithIndexesInRange:range] autorelease];
}

- (instancetype)init
{
    if (object_getClass(self) == [NSIndexSet class]) {
        [self release];
        return [emptySet() retain];
    }
    return prepare([super init]);
}

- (instancetype)initWithIndex:(NSUInteger)value
{
    if (value >= NSNotFound)
        checkIndex([self autorelease], _cmd, value);
    return [self initWithIndexesInRange:NSMakeRange(value, 1)];
}

- (instancetype)initWithIndexesInRange:(NSRange)range
{
    if ((self = prepare([super init])) == nil)
        return nil;
    if (range.location > NSNotFound || range.length > NSNotFound - range.location)
        checkRange([self autorelease], _cmd, range);
    addRange(self, _cmd, range);
    return self;
}

- (instancetype)initWithIndexSet:(NSIndexSet *)indexSet
{
    if ((self = prepare([super init])) == nil)
        return nil;
    if (indexSet == nil)
        checkArgument([self autorelease], _cmd, NULL, "index set");
    copyRanges(self, _cmd, indexSet);
    return self;
}

- (void)dealloc
{
    /* An object that was never initialized has none. */
    if (_ranges != NULL)
        freeRanges(self);
    [super dealloc];
}

- (id)copyWithZone:(NSZone *)zone
{
    (void)zone;
    /* The object of a program's subclass can be a mutable one of its own. */
    if (object_getClass(self) == [NSIndexSet class])
        return [self retain];
    if (_rangeCount == 0)
        return [emptySet() retain];
    return [[NSIndexSet alloc] initWithIndexSet:self];
}

- (id)mutableCopyWithZone:(NSZone *)zone
{
    (void)zone;
    return [[NSMutableIndexSet alloc] initWithIndexSet:self];
}

#pragma mark Comparison

- (BOOL)isEqual:(id)other
{
    return other == self || ([other isKindOfClass:[NSIndexSet class]] &&
                             [self isEqualToIndexSet:(NSIndexSet *)other]);
}

- (BOOL)isEqualToIndexSet:(NSIndexSet *)indexSet
{
    if (indexSet == self)
        return YES;
    return indexSet != nil && indexSet->_count == _count && indexSet->_rangeCount == _rangeCount &&
           memcmp(indexSet->_ranges, _ranges, _rangeCount * sizeof(NSRange)) == 0;
}

- (NSUInteger)hash
{
    return _count + [self firstIndex] * 31 + [self lastIndex] * 257;
}

- (NSString *)description
{
    CFMutableStringRef const text = CFStringCreateMutable(kCFAllocatorDefault, 0);

    if (text == NULL)
        raiseNoMemory(self, _cmd);
    [(id)text autorelease];
    CFStringAppendFormat(text, NULL, CFSTR("<%s: %p>"), object_getClassName(self), self);
    if (_count == 0) {
        CFStringAppend(text, CFSTR("(no indexes)"));
        return (NSString *)text;
    }
    CFStringAppendFormat(text, NULL, CFSTR("[number of indexes: %lu (in %lu ranges), indexes: ("),
                         (unsigned long)_count, (unsigned long)_rangeCount);
    for (NSUInteger i = 0; i < _rangeCount; i++) {
        CFStringAppendFormat(text, NULL, i == 0 ? CFSTR("%lu") : CFSTR(" %lu"),
                             (unsigned long)_ranges[i].location);
        if (_ranges[i].length > 1)
            CFStringAppendFormat(text, NULL, CFSTR("-%lu"),
                                 (unsigned long)NSMaxRange(_ranges[i]) - 1);
    }
    CFStringAppend(text, CFSTR(")]"));
    return (NSString *)text;
}

#pragma mark Questions

- (NSUInteger)count
{
    return _count;
}

- (NSUInteger)firstIndex
{
    return _rangeCount == 0 ? NSNotFound : _ranges[0].location;
}

- (NSUInteger)lastIndex
{
    return _rangeCount == 0 ? NSNotFound : NSMaxRange(_ranges[_rangeCount - 1]) - 1;
}

- (NSUInteger)indexGreaterThanOrEqualToIndex:(NSUInteger)value
{
    NSUInteger const place = rangeFrom(self, value);

    if (place == _rangeCount)
        return NSNotFound;
    return _ranges[place].location > value ? _ranges[place].location : value;
}

- (NSUInteger)indexGreaterThanIndex:(NSUInteger)value
{
    return value >= NSNotFound ? NSNotFound : [self indexGreaterThanOrEqualToIndex:value + 1];
}

- (NSUInteger)indexLessThanOrEqualToIndex:(NSUInteger)value
{
    NSUInteger const place = rangeFrom(self, value);

    if (place < _rangeCount && _ranges[place].location <= value)
        return value;
    return place == 0 ? NSNotFound : NSMaxRange(_ranges[place - 1]) - 1;
}

- (NSUInteger)indexLessThanIndex:(NSUInteger)value
{
    return value == 0 ? NSNotFound : [self indexLessThanOrEqualToIndex:value - 1];
}

/* `range` is what is asked for, and then what is left of it. */
- (NSUInteger)getIndexes:(NSUInteger *)indexBuffer
                maxCount:(NSUInteger)bufferSize
            inIndexRange:(nullable NSRangePointer)range
{
    NSRange const limits = range == NULL ? everything : clip(*range);
    __block NSUInteger filled = 0;

    if (bufferSize == 0)
        return 0;
    eachRange(self, limits, NO, ^(NSRange part, BOOL *stop) {
      for (NSUInteger i = 0; i < part.length && filled < bufferSize; i++)
          indexBuffer[filled++] = part.location + i;
      *stop = filled == bufferSize;
    });
    if (range != NULL) {
        NSUInteger const next =
            filled == bufferSize ? indexBuffer[filled - 1] + 1 : NSMaxRange(limits);
        *range = NSMakeRange(next, NSMaxRange(limits) - next);
    }
    return filled;
}

- (NSUInteger)countOfIndexesInRange:(NSRange)range
{
    __block NSUInteger count = 0;

    range = clip(range);
    if (range.location <= [self firstIndex] && _rangeCount > 0 &&
        NSMaxRange(range) > [self lastIndex])
        return _count;
    eachRange(self, range, NO, ^(NSRange part, BOOL *stop) {
      (void)stop;
      count += part.length;
    });
    return count;
}

- (BOOL)containsIndex:(NSUInteger)value
{
    NSUInteger const place = rangeFrom(self, value);

    return place < _rangeCount && _ranges[place].location <= value;
}

- (BOOL)containsIndexesInRange:(NSRange)range
{
    NSUInteger place;

    if (range.length == 0 || range.length > NSNotFound ||
        range.location > NSNotFound - range.length)
        return NO;
    place = rangeFrom(self, range.location);
    return place < _rangeCount && _ranges[place].location <= range.location &&
           NSMaxRange(range) <= NSMaxRange(_ranges[place]);
}

- (BOOL)containsIndexes:(NSIndexSet *)indexSet
{
    NSUInteger mine = 0;

    if (indexSet == nil)
        return YES;
    if (indexSet->_count > _count)
        return NO;
    /* A few are looked up, many are compared in one pass. */
    if (indexSet->_rangeCount < _rangeCount / 16) {
        for (NSUInteger i = 0; i < indexSet->_rangeCount; i++) {
            if (![self containsIndexesInRange:indexSet->_ranges[i]])
                return NO;
        }
        return YES;
    }
    for (NSUInteger i = 0; i < indexSet->_rangeCount; i++) {
        NSRange const range = indexSet->_ranges[i];

        while (mine < _rangeCount && NSMaxRange(_ranges[mine]) < NSMaxRange(range))
            mine++;
        if (mine == _rangeCount || _ranges[mine].location > range.location)
            return NO;
    }
    return YES;
}

- (BOOL)intersectsIndexesInRange:(NSRange)range
{
    NSUInteger place;

    range = clip(range);
    place = rangeFrom(self, range.location);
    return range.length > 0 && place < _rangeCount && _ranges[place].location < NSMaxRange(range);
}

#pragma mark Enumeration

- (void)enumerateIndexesUsingBlock:(NS_NOESCAPE IndexBlock)block
{
    [self enumerateIndexesInRange:everything options:0 usingBlock:block];
}

- (void)enumerateIndexesWithOptions:(NSEnumerationOptions)opts
                         usingBlock:(NS_NOESCAPE IndexBlock)block
{
    [self enumerateIndexesInRange:everything options:opts usingBlock:block];
}

- (void)enumerateIndexesInRange:(NSRange)range
                        options:(NSEnumerationOptions)opts
                     usingBlock:(NS_NOESCAPE IndexBlock)block
{
    checkArgument(self, _cmd, block, "block");
    eachIndex(self, clip(range), opts, block);
}

- (NSUInteger)indexPassingTest:(NS_NOESCAPE IndexTest)predicate
{
    return [self indexInRange:everything options:0 passingTest:predicate];
}

- (NSUInteger)indexWithOptions:(NSEnumerationOptions)opts
                   passingTest:(NS_NOESCAPE IndexTest)predicate
{
    return [self indexInRange:everything options:opts passingTest:predicate];
}

- (NSUInteger)indexInRange:(NSRange)range
                   options:(NSEnumerationOptions)opts
               passingTest:(NS_NOESCAPE IndexTest)predicate
{
    checkArgument(self, _cmd, predicate, "predicate");
    return firstPassing(self, clip(range), opts, predicate);
}

- (NSIndexSet *)indexesPassingTest:(NS_NOESCAPE IndexTest)predicate
{
    return [self indexesInRange:everything options:0 passingTest:predicate];
}

- (NSIndexSet *)indexesWithOptions:(NSEnumerationOptions)opts
                       passingTest:(NS_NOESCAPE IndexTest)predicate
{
    return [self indexesInRange:everything options:opts passingTest:predicate];
}

- (NSIndexSet *)indexesInRange:(NSRange)range
                       options:(NSEnumerationOptions)opts
                   passingTest:(NS_NOESCAPE IndexTest)predicate
{
    checkArgument(self, _cmd, predicate, "predicate");
    return allPassing(self, _cmd, clip(range), opts, predicate);
}

- (void)enumerateRangesUsingBlock:(NS_NOESCAPE RangeBlock)block
{
    [self enumerateRangesInRange:everything options:0 usingBlock:block];
}

- (void)enumerateRangesWithOptions:(NSEnumerationOptions)opts
                        usingBlock:(NS_NOESCAPE RangeBlock)block
{
    [self enumerateRangesInRange:everything options:opts usingBlock:block];
}

/* The ranges come one after the other, also when the options allow several threads. */
- (void)enumerateRangesInRange:(NSRange)range
                       options:(NSEnumerationOptions)opts
                    usingBlock:(NS_NOESCAPE RangeBlock)block
{
    checkArgument(self, _cmd, block, "block");
    eachRange(self, clip(range), (opts & NSEnumerationReverse) != 0, block);
}

@end

@implementation NSMutableIndexSet

- (void)addIndex:(NSUInteger)value
{
    checkIndex(self, _cmd, value);
    addRange(self, _cmd, NSMakeRange(value, 1));
}

- (void)addIndexesInRange:(NSRange)range
{
    checkRange(self, _cmd, range);
    addRange(self, _cmd, range);
}

- (void)addIndexes:(NSIndexSet *)indexSet
{
    checkArgument(self, _cmd, indexSet, "index set");
    if (indexSet != self)
        combine(self, _cmd, indexSet, YES);
}

- (void)removeIndex:(NSUInteger)value
{
    checkIndex(self, _cmd, value);
    removeRange(self, _cmd, NSMakeRange(value, 1));
}

- (void)removeIndexesInRange:(NSRange)range
{
    checkRange(self, _cmd, range);
    removeRange(self, _cmd, range);
}

- (void)removeIndexes:(NSIndexSet *)indexSet
{
    checkArgument(self, _cmd, indexSet, "index set");
    if (indexSet == self)
        [self removeAllIndexes];
    else
        combine(self, _cmd, indexSet, NO);
}

- (void)removeAllIndexes
{
    freeRanges(self);
    _ranges = &_room.one;
    _rangeCount = 0;
    _count = 0;
    _changes++;
}

- (void)shiftIndexesStartingAtIndex:(NSUInteger)index by:(NSInteger)delta
{
    NSUInteger const distance = delta < 0 ? 0 - (NSUInteger)delta : (NSUInteger)delta;
    NSUInteger place;

    checkIndex(self, _cmd, index);
    if (delta == 0)
        return;
    if (delta < 0) {
        /* The first index that moves cannot go below 0. */
        if (distance > index)
            checkRange(self, _cmd, NSMakeRange(index, (NSUInteger)delta));
        removeRange(self, _cmd, NSMakeRange(index - distance, distance));
    }
    else if (_rangeCount > 0 && [self lastIndex] >= index &&
             distance > NSNotFound - 1 - [self lastIndex]) {
        checkRange(self, _cmd, NSMakeRange([self lastIndex], distance + 1));
    }
    place = rangeFrom(self, index);
    if (place == _rangeCount)
        return;
    if (_ranges[place].location < index) {
        NSRange const whole = _ranges[place];

        if (!makePlaces(self, place, 1, 2))
            raiseNoMemory(self, _cmd);
        _ranges[place] = NSMakeRange(whole.location, index - whole.location);
        _ranges[++place] = NSMakeRange(index, NSMaxRange(whole) - index);
    }
    for (NSUInteger i = place; i < _rangeCount; i++)
        _ranges[i].location += (NSUInteger)delta;
    /* The first that moved can now touch the one before it. */
    if (place > 0 && NSMaxRange(_ranges[place - 1]) == _ranges[place].location) {
        _ranges[place - 1].length += _ranges[place].length;
        (void)makePlaces(self, place, 1, 0);
    }
    _changes++;
}

@end
