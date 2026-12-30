/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The collection classes and data as a program uses them, on every class behind them, with classes
 * of the program's own, from CoreFoundation, at their limits and without memory.
 */

#include "collections.h"

#include "crash.h"

_Atomic long living;
void (^on_dealloc)(Item *item);
void (^on_equal)(Item *item);

@implementation Item

+ (Item *)item:(long)value
{
    Item *const item = [[Item alloc] init];

    item->_value = value;
    return [item autorelease];
}

- (instancetype)init
{
    if ((self = [super init]) != nil)
        atomic_fetch_add(&living, 1);
    return self;
}

- (void)dealloc
{
    if (on_dealloc != nil)
        on_dealloc(self);
    atomic_fetch_sub(&living, 1);
    [super dealloc];
}

- (id)copyWithZone:(NSZone *)zone
{
    Item *const copy = [[Item allocWithZone:zone] init];

    copy->_value = _value;
    return copy;
}

- (BOOL)isEqual:(id)other
{
    /* What it calls may let go of both. */
    BOOL const equal = [other isKindOfClass:[Item class]] && ((Item *)other)->_value == _value;

    if (on_equal != nil)
        on_equal(self);
    return equal;
}

/* Many values with one hash, so that a table has chains. */
- (NSUInteger)hash
{
    return (NSUInteger)(_value / 3);
}

- (NSString *)description
{
    return [NSString stringWithFormat:@"i%ld", _value];
}

- (NSComparisonResult)compare:(Item *)other
{
    return _value < other->_value   ? NSOrderedAscending
           : _value > other->_value ? NSOrderedDescending
                                    : NSOrderedSame;
}

- (id)valueForKey:(NSString *)key
{
    if ([key isEqualToString:@"odd"])
        return _value % 2 != 0 ? @1 : nil;
    return [NSNumber numberWithLong:_value];
}

- (void)setValue:(id)value forKey:(NSString *)key
{
    (void)key;
    _value = [value longValue];
}

- (void)addTo:(NSMutableArray *)list
{
    [list addObject:self];
}

@end

/* A list of objects with room for one more each time: as plain as it can be. */
static void list_insert(id **objects, NSUInteger count, id object, NSUInteger index)
{
    *objects = realloc(*objects, (count + 1) * sizeof(id));
    memmove(*objects + index + 1, *objects + index, (count - index) * sizeof(id));
    (*objects)[index] = [object retain];
}

static void list_remove(id *objects, NSUInteger count, NSUInteger index)
{
    id const old = objects[index];

    memmove(objects + index, objects + index + 1, (count - index - 1) * sizeof(id));
    [old release];
}

static NSUInteger list_find(id *objects, NSUInteger count, id object)
{
    for (NSUInteger i = 0; i < count; i++)
        if (objects[i] == object || [objects[i] isEqual:object])
            return i;
    return NSNotFound;
}

#define LIST_DEALLOC                                                                               \
    -(void)dealloc                                                                                 \
    {                                                                                              \
        for (NSUInteger i = 0; i < _count; i++)                                                    \
            [_objects[i] release];                                                                 \
        free(_objects);                                                                            \
        [super dealloc];                                                                           \
    }                                                                                              \
    -(NSUInteger)count                                                                             \
    {                                                                                              \
        return _count;                                                                             \
    }

/* Whether an object is there twice is for the caller to know, but for sets. */
#define LIST_INIT(unique)                                                                          \
    -(instancetype)initWithObjects : (id const *)objects count : (NSUInteger)count                 \
    {                                                                                              \
        self = [super init];                                                                       \
        for (NSUInteger i = 0; i < count; i++)                                                     \
            if (!(unique) || list_find(_objects, _count, objects[i]) == NSNotFound) {              \
                list_insert(&_objects, _count, objects[i], _count);                                \
                _count++;                                                                          \
            }                                                                                      \
        return self;                                                                               \
    }                                                                                              \
    -(instancetype)init                                                                            \
    {                                                                                              \
        return [super init];                                                                       \
    }

#define LIST_AT                                                                                    \
    -(id)objectAtIndex : (NSUInteger)index                                                         \
    {                                                                                              \
        if (index >= _count)                                                                       \
            [NSException raise:NSRangeException format:@"probe: %lu", (unsigned long)index];       \
        return _objects[index];                                                                    \
    }

#define LIST_CAPACITY                                                                              \
    -(instancetype)initWithCapacity : (NSUInteger)capacity                                         \
    {                                                                                              \
        (void)capacity;                                                                            \
        return [super init];                                                                       \
    }                                                                                              \
    -(void)removeObjectAtIndex : (NSUInteger)index                                                 \
    {                                                                                              \
        _count--;                                                                                  \
        list_remove(_objects, _count + 1, index);                                                  \
    }

@implementation ProbeArray
LIST_INIT(NO)
LIST_DEALLOC
LIST_AT
@end

@implementation ProbeMutableArray
- (instancetype)init
{
    return [super init];
}
LIST_CAPACITY
- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    list_insert(&_objects, _count, object, index);
    _count++;
}
- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    id const old = _objects[index];

    _objects[index] = [object retain];
    [old release];
}
LIST_DEALLOC
LIST_AT
- (void)addObject:(id)object
{
    [self insertObject:object atIndex:_count];
}
- (void)removeLastObject
{
    [self removeObjectAtIndex:_count - 1];
}
@end

@implementation ProbeOrderedSet
LIST_INIT(YES)
LIST_DEALLOC
LIST_AT
- (NSUInteger)indexOfObject:(id)object
{
    return list_find(_objects, _count, object);
}
@end

@implementation ProbeMutableOrderedSet
- (instancetype)init
{
    return [super init];
}
LIST_CAPACITY
/* Twice the same object is for the class itself to refuse. */
- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    if (list_find(_objects, _count, object) != NSNotFound)
        return;
    list_insert(&_objects, _count, object, index);
    _count++;
}
- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    NSUInteger const there = list_find(_objects, _count, object);
    id const old = _objects[index];

    if (there != NSNotFound && there != index)
        return;
    _objects[index] = [object retain];
    [old release];
}
LIST_DEALLOC
LIST_AT
- (NSUInteger)indexOfObject:(id)object
{
    return list_find(_objects, _count, object);
}
@end

@interface ProbeEnumerator : NSEnumerator {
  @public
    id *_objects;
    NSUInteger _count;
    NSUInteger _next;
}
@end
@implementation ProbeEnumerator
+ (NSEnumerator *)over:(id *)objects count:(NSUInteger)count
{
    ProbeEnumerator *const enumerator = [[[ProbeEnumerator alloc] init] autorelease];

    enumerator->_objects = malloc(count * sizeof(id) + 1);
    memcpy(enumerator->_objects, objects, count * sizeof(id));
    enumerator->_count = count;
    return enumerator;
}
- (id)nextObject
{
    return _next < _count ? _objects[_next++] : nil;
}
- (void)dealloc
{
    free(_objects);
    [super dealloc];
}
@end

#define SET_READ                                                                                   \
    -(id)member : (id)object                                                                       \
    {                                                                                              \
        NSUInteger const index = list_find(_objects, _count, object);                              \
        return index == NSNotFound ? nil : _objects[index];                                        \
    }                                                                                              \
    -(NSEnumerator *)objectEnumerator                                                              \
    {                                                                                              \
        return [ProbeEnumerator over:_objects count:_count];                                       \
    }

@implementation ProbeSet
LIST_INIT(YES)
LIST_DEALLOC
SET_READ
@end

@implementation ProbeMutableSet
- (instancetype)init
{
    return [super init];
}
- (instancetype)initWithCapacity:(NSUInteger)capacity
{
    (void)capacity;
    return [super init];
}
LIST_DEALLOC
SET_READ
- (void)addObject:(id)object
{
    if (list_find(_objects, _count, object) != NSNotFound)
        return;
    list_insert(&_objects, _count, object, _count);
    _count++;
}
- (void)removeObject:(id)object
{
    NSUInteger const index = list_find(_objects, _count, object);

    if (index == NSNotFound)
        return;
    _count--;
    list_remove(_objects, _count + 1, index);
}
@end

#define TABLE_READ                                                                                 \
    -(void)dealloc                                                                                 \
    {                                                                                              \
        for (NSUInteger i = 0; i < _count; i++) {                                                  \
            [_keys[i] release];                                                                    \
            [_objects[i] release];                                                                 \
        }                                                                                          \
        free(_keys);                                                                               \
        free(_objects);                                                                            \
        [super dealloc];                                                                           \
    }                                                                                              \
    -(NSUInteger)count                                                                             \
    {                                                                                              \
        return _count;                                                                             \
    }                                                                                              \
    -(id)objectForKey : (id)key                                                                    \
    {                                                                                              \
        NSUInteger const index = list_find(_keys, _count, key);                                    \
        return index == NSNotFound ? nil : _objects[index];                                        \
    }                                                                                              \
    -(NSEnumerator *)keyEnumerator                                                                 \
    {                                                                                              \
        return [ProbeEnumerator over:_keys count:_count];                                          \
    }

@implementation ProbeDictionary
- (instancetype)init
{
    return [super init];
}
- (instancetype)initWithObjects:(id const *)objects
                        forKeys:(id<NSCopying> const *)keys
                          count:(NSUInteger)count
{
    self = [super init];
    for (NSUInteger i = 0; i < count; i++) {
        id const key = [(id)keys[i] copy];

        if (list_find(_keys, _count, key) == NSNotFound) {
            list_insert(&_keys, _count, key, _count);
            list_insert(&_objects, _count, objects[i], _count);
            _count++;
        }
        [key release];
    }
    return self;
}
TABLE_READ
@end

@implementation ProbeMutableDictionary
- (instancetype)init
{
    return [super init];
}
- (instancetype)initWithCapacity:(NSUInteger)capacity
{
    (void)capacity;
    return [super init];
}
TABLE_READ
- (void)setObject:(id)object forKey:(id<NSCopying>)key
{
    NSUInteger const index = list_find(_keys, _count, key);

    if (index != NSNotFound) {
        [object retain];
        [_objects[index] release];
        _objects[index] = object;
        return;
    }
    id const copy = [(id)key copy];
    list_insert(&_keys, _count, copy, _count);
    list_insert(&_objects, _count, object, _count);
    [copy release];
    _count++;
}
- (void)removeObjectForKey:(id)key
{
    NSUInteger const index = list_find(_keys, _count, key);

    if (index == NSNotFound)
        return;
    _count--;
    list_remove(_keys, _count + 1, index);
    list_remove(_objects, _count + 1, index);
}
@end

@implementation ProbeData
- (instancetype)initWithBytes:(const void *)bytes length:(NSUInteger)length
{
    if ((self = [super init]) != nil) {
        _bytes = malloc(length + 1);
        memcpy(_bytes, bytes, length);
        _length = length;
    }
    return self;
}
- (void)dealloc
{
    free(_bytes);
    [super dealloc];
}
- (NSUInteger)length
{
    return _length;
}
- (const void *)bytes
{
    return _bytes;
}
@end

@implementation ProbeMutableData
- (void)dealloc
{
    free(_bytes);
    [super dealloc];
}
- (NSUInteger)length
{
    return _length;
}
- (const void *)bytes
{
    return _bytes;
}
- (void *)mutableBytes
{
    return _bytes;
}
- (void)setLength:(NSUInteger)length
{
    _bytes = realloc(_bytes, length + 1);
    if (length > _length)
        memset(_bytes + _length, 0, length - _length);
    _length = length;
}
@end

NSString *raised(void (^body)(void))
{
    @try {
        body();
    }
    @catch (NSException *exception) {
        return [NSString stringWithFormat:@"%@: %@", [exception name], [exception reason]];
    }
    return @"nothing";
}

int same_text(NSString *got, NSString *want)
{
    if (got == want || [got isEqualToString:want])
        return 1;
    printf("got  \"%s\"\nwant \"%s\"\n", [got UTF8String], [want UTF8String]);
    return 0;
}

/* The text with a %p for each address. */
static NSString *without_addresses(NSString *text)
{
    NSMutableString *const result = [NSMutableString string];
    NSUInteger const length = [text length];

    for (NSUInteger i = 0; i < length; i++) {
        unichar unit = [text characterAtIndex:i];

        if (unit != '0' || i + 1 == length || [text characterAtIndex:i + 1] != 'x') {
            [result appendString:[NSString stringWithCharacters:&unit length:1]];
            continue;
        }
        [result appendString:@"%p"];
        for (i += 2; i < length; i++) {
            unit = [text characterAtIndex:i];
            if (!((unit >= '0' && unit <= '9') || (unit >= 'a' && unit <= 'f')))
                break;
        }
        i--;
    }
    return result;
}

int raises(const char *want, void (^body)(void))
{
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
    int const right =
        same_text(without_addresses(raised(body)), [NSString stringWithUTF8String:want]);

    [pool drain];
    return right;
}

NSComparisonResult (^by_value(void))(id, id)
{
    return [[^NSComparisonResult(id one, id two) {
      return [(Item *)one compare:two];
    } copy] autorelease];
}

static const struct {
    const char *name;
    struct tally (*run)(void);
} parts[] = {{"arrays", array_checks},       {"dictionaries", dictionary_checks},
             {"sets", set_checks},           {"ordered sets", ordered_checks},
             {"data", data_checks},          {"bridge", bridge_checks},
             {"callbacks", callback_checks}, {"memory", memory_checks}};

static void run(size_t i)
{
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
    struct tally const part = parts[i].run();

    checks += part.checks;
    failures += part.failures;
    [pool drain];
    /* Every object that a part made is gone. */
    CHECK(living == 0);
    if (living != 0)
        printf("%s: %ld objects are left\n", parts[i].name, (long)living);
    living = 0;
}

/* The blocks that malloc() has given out: the storage of a collection is no object to count. */
static long blocks_in_use(void)
{
    malloc_statistics_t statistics;

    malloc_zone_statistics(NULL, &statistics);
    return (long)statistics.blocks_in_use;
}

int main(int argc, char **argv)
{
    /* malloc() overwrites what is freed, so that whoever still reads it finds no object there. */
    char *const environment[] = {"MallocScribble=1", NULL};
    int status;

    (void)argc;
    setvbuf(stdout, NULL, _IOLBF, 0);
    for (size_t i = 0; i < COUNT_OF(parts); i++) {
        int const before = checks;

        run(i);
        printf("collections: %s: %d checks\n", parts[i].name, checks - before);
    }
    if (getenv("MallocScribble") != NULL) {
        /* The first time also fills the caches of the runtime. */
        for (size_t i = 0; i < COUNT_OF(parts); i++) {
            long const before = blocks_in_use();
            long left;

            run(i);
            left = blocks_in_use() - before;
            CHECK(left <= 0);
            if (left > 0)
                printf("%s: %ld blocks of memory are left\n", parts[i].name, left);
        }
        return finish("collections, freed memory overwritten");
    }
    status = finish("collections");
    if (status == 0) {
        fflush(stdout);
        execve(argv[0], argv, environment);
        printf("collections: execve: %s\n", strerror(errno));
        status = 1;
    }
    return status;
}
