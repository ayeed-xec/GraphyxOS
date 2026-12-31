/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Collections at their limits: a count no memory holds, an allocation that fails at each place
 * where there is one, and several threads.
 */

#include "collections.h"

#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <malloc/malloc.h>
#include <pthread.h>

static void limits(void)
{
    NSUInteger const sizes[] = {NSUIntegerMax, (NSUInteger)LONG_MAX, (NSUInteger)LONG_MAX / 4};

    for (size_t i = 0; i < COUNT_OF(sizes); i++) {
        NSUInteger const size = sizes[i];
        id const *const objects = (id const *)(uintptr_t) @"";
        NSString *const names[] = {
            raised(^{
              (void)[NSArray arrayWithObjects:objects count:size];
            }),
            raised(^{
              (void)[NSSet setWithObjects:objects count:size];
            }),
            raised(^{
              (void)[NSOrderedSet orderedSetWithObjects:objects count:size];
            }),
            raised(^{
              (void)[NSDictionary dictionaryWithObjects:objects
                                                forKeys:(id<NSCopying> const *)objects
                                                  count:size];
            }),
            raised(^{
              (void)[NSMutableArray arrayWithCapacity:size];
            }),
            raised(^{
              (void)[NSMutableSet setWithCapacity:size];
            }),
            raised(^{
              (void)[NSMutableOrderedSet orderedSetWithCapacity:size];
            }),
            raised(^{
              (void)[NSMutableDictionary dictionaryWithCapacity:size];
            }),
        };

        /* The least of the three is a capacity no more, and those are not taken at their word. */
        for (size_t j = 0; j < COUNT_OF(names); j++)
            CHECK(j >= 4 && i == 2 ? YES : [names[j] hasPrefix:@"NSInvalidArgumentException: "]);
    }
    CHECK(same_text(raised(^{
                      (void)[NSArray arrayWithObjects:(id const *)NULL count:1];
                    }),
                    @"NSInvalidArgumentException: *** -[__NSPlaceholderArray "
                    @"initWithObjects:count:]: pointer to objects array is NULL but length is 1"));
    CHECK([raised(^{
      (void)[NSMutableData dataWithLength:(NSUInteger)LONG_MAX];
    }) hasPrefix:@"NSMallocException: "]);
    CHECK([[NSMutableData dataWithCapacity:(NSUInteger)LONG_MAX] length] == 0);
}

/* The zone of malloc(), whose functions are replaced: the call with this number gives NULL. */
static malloc_zone_t *zone, plain_zone;
static int countdown;
static BOOL failed;

static BOOL fails(void)
{
    if (countdown == 0 || --countdown > 0)
        return NO;
    failed = YES;
    return YES;
}

static void *failing_malloc(malloc_zone_t *of, size_t size)
{
    return fails() ? NULL : plain_zone.malloc(of, size);
}

static void *failing_calloc(malloc_zone_t *of, size_t count, size_t size)
{
    return fails() ? NULL : plain_zone.calloc(of, count, size);
}

static void *failing_realloc(malloc_zone_t *of, void *block, size_t size)
{
    return fails() ? NULL : plain_zone.realloc(of, block, size);
}

static void *failing_type_malloc(malloc_zone_t *of, size_t size, malloc_type_id_t type)
{
    return fails() ? NULL : plain_zone.malloc_type_malloc(of, size, type);
}

static void *failing_type_calloc(malloc_zone_t *of, size_t count, size_t size,
                                 malloc_type_id_t type)
{
    return fails() ? NULL : plain_zone.malloc_type_calloc(of, count, size, type);
}

static void *failing_type_realloc(malloc_zone_t *of, void *block, size_t size,
                                  malloc_type_id_t type)
{
    return fails() ? NULL : plain_zone.malloc_type_realloc(of, block, size, type);
}

extern malloc_zone_t **malloc_zones;

static BOOL replace_malloc(void)
{
    /* The part runs more than once, and what is there now are the functions above. */
    if (zone != NULL)
        return YES;
    zone = malloc_zones[0];
    plain_zone = *zone;
    if (mach_vm_protect(mach_task_self(), (mach_vm_address_t)(uintptr_t)zone, sizeof(*zone), 0,
                        VM_PROT_READ | VM_PROT_WRITE) != KERN_SUCCESS)
        return NO;
    zone->malloc = failing_malloc;
    zone->calloc = failing_calloc;
    zone->realloc = failing_realloc;
    if (zone->version >= 16) {
        zone->malloc_type_malloc = failing_type_malloc;
        zone->malloc_type_calloc = failing_type_calloc;
        zone->malloc_type_realloc = failing_type_realloc;
    }
    return YES;
}

/* One thing that a program does, with what it does it to. */
struct work {
    const char *name;
    id (^make)(void);
    void (^run)(id object);
};

static NSArray *strings(NSUInteger count)
{
    NSMutableArray *const all = [NSMutableArray array];

    for (NSUInteger i = 0; i < count; i++)
        [all addObject:[NSString stringWithFormat:@"a string of number %lu", (unsigned long)i]];
    return all;
}

static void without_memory(void)
{
    NSArray *const many = [[strings(100) copy] autorelease], *const more = strings(140);
    NSString *const text = [more objectAtIndex:120];
    id (^const array)(void) = ^id {
      return [NSMutableArray arrayWithArray:many];
    };
    id (^const set)(void) = ^id {
      return [NSMutableSet setWithArray:many];
    };
    id (^const ordered)(void) = ^id {
      return [NSMutableOrderedSet orderedSetWithArray:many];
    };
    id (^const dictionary)(void) = ^id {
      return [NSMutableDictionary dictionaryWithObjects:many forKeys:many];
    };
    id (^const data)(void) = ^id {
      return [NSMutableData dataWithLength:100];
    };
    id (^const indexes)(void) = ^id {
      return [NSMutableIndexSet indexSetWithIndexesInRange:NSMakeRange(200, 100)];
    };
    id (^const counted)(void) = ^id {
      return [NSCountedSet setWithArray:many];
    };
    id (^const none)(void) = ^id {
      return @"";
    };
    struct work const works[] = {{"add 100 to an array", array,
                                  ^(id object){
                                      for (int i = 0; i < 100; i++)[object addObject:text];
}
}
, {"insert in the middle", array,
   ^(id object){
       for (int i = 0; i < 40; i++)[object insertObject:text atIndex:20];
}
}
, {"add an array", array,
   ^(id object){
       [object addObjectsFromArray:more];
}
}
, {"replace a range", array,
   ^(id object){
       [object replaceObjectsInRange:NSMakeRange(3, 4) withObjectsFromArray:more];
}
}
, {"set an array", array,
   ^(id object){
       [object setArray:more];
}
}
, {"sort", array,
   ^(id object){
       [object sortUsingSelector:@selector(compare:)];
}
}
, {"remove those of an array", array,
   ^(id object){
       [object removeObjectsInArray:more];
}
}
, {"add 100 to a set", set,
   ^(id object){
       [object addObjectsFromArray:more];
}
}
, {"union", set,
   ^(id object){
       [object unionSet:[NSSet setWithArray:more]];
}
}
, {"intersect", set,
   ^(id object){
       [object intersectSet:[NSSet setWithArray:[more subarrayWithRange:NSMakeRange(9, 9)]]];
}
}
, {"add to an ordered set", ordered,
   ^(id object){
       [object addObjectsFromArray:more];
}
}
, {"insert into an ordered set", ordered,
   ^(id object){
       for (NSUInteger i = 100; i < 120; i++)[object insertObject:[more objectAtIndex:i] atIndex:3];
}
}
, {"sort an ordered set", ordered,
   ^(id object){
       [object sortUsingComparator:^NSComparisonResult(id one, id two) {
         return [(NSString *)two compare:one];
       }];
}
}
, {"subtract from an ordered set", ordered,
   ^(id object){
       [object minusSet:[NSSet setWithArray:more]];
}
}
, {"set 70 entries", dictionary,
   ^(id object){
       for (NSString * each in more)[object setObject:@"x" forKey:each];
}
}
, {"add entries", dictionary,
   ^(id object){
       [object addEntriesFromDictionary:[NSDictionary dictionaryWithObjects:more forKeys:more]];
}
}
, {"set a dictionary", dictionary,
   ^(id object){
       [object setDictionary:@{@"a" : @"b"}];
}
}
, {"append data", data,
   ^(id object){
       for (int i = 0; i < 20; i++)[object appendBytes:"0123456789abcdef" length:16];
}
}
, {"add to an index set and shift it", indexes,
   ^(id object){
       for (NSUInteger i = 0; i < 40;
            i++)[object addIndex:(i % 2 == 0 ? 300 + 2 * i : 200 - 2 * i)];
[object shiftIndexesStartingAtIndex:251 by:7];
}
}
, {"remove from an index set", indexes,
   ^(id object){
       for (NSUInteger i = 0; i < 40; i++)[object removeIndex:210 + 2 * i];
}
}
, {"combine index sets", indexes,
   ^(id object){
       NSMutableIndexSet *const other = [NSMutableIndexSet indexSet];
for (NSUInteger i = 0; i < 9; i++)
    [other addIndex:3 * i];
[object addIndexes:other];
[object removeIndexes:other];
}
}
, {"add to a counted set", counted,
   ^(id object){
       for (NSString * each in more)[object addObject:each];
}
}
, {"index paths", none,
   ^(id object){
       NSIndexPath *path = [NSIndexPath indexPathWithIndex:NSIntegerMax];
(void)object;
for (NSUInteger i = 0; i < 6; i++)
    path = [path indexPathByAddingIndex:i];
}
}
, {"insert and remove at indexes", array,
   ^(id object){
       NSIndexSet *const some = [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(5, 140)];
[object insertObjects:more atIndexes:some];
[object removeObjectsAtIndexes:some];
}
}
, {"make immutable copies", none,
   ^(id object){
       (void)object;
[[[NSArray alloc] initWithArray:many] release];
[[[NSSet alloc] initWithArray:many] release];
[[[NSOrderedSet alloc] initWithArray:many] release];
[[[NSDictionary alloc] initWithObjects:many forKeys:many] release];
[[[NSData alloc] initWithBytes:"0123456789abcdef" length:16] release];
[[[NSArray alloc] initWithArray:@[ text ]] release];
[[[NSSet alloc] initWithArray:@[ text ]] release];
[[[NSDictionary alloc] initWithObjects:@[ text ] forKeys:@[ text ]] release];
}
}
, {"derive", none,
   ^(id object){
       (void)object;
(void)[many arrayByAddingObject:text];
(void)[many subarrayWithRange:NSMakeRange(1, 20)];
(void)[many sortedArrayUsingSelector:@selector(compare:)];
(void)[[NSSet setWithArray:many] allObjects];
(void)[[many objectEnumerator] nextObject];
(void)[[NSDictionary dictionaryWithObjects:many forKeys:many] allValues];
}
}
,
}
;

if (!replace_malloc()) {
    CHECK(!"the zone can be changed");
    return;
}
for (size_t i = 0; i < COUNT_OF(works); i++) {
    int const before = failures;
    int places = 0;

    /* Once with memory, so that the runtime has what it keeps. */
    for (int turn = 0; turn < 2; turn++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

        works[i].run(works[i].make());
        [pool drain];
    }
    for (int place = 1; place < 400; place++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        id const object = works[i].make();
        void (^const run)(id) = works[i].run;
        NSString *result;

        failed = NO;
        countdown = place;
        result = raised(^{
          run(object);
        });
        countdown = 0;
        /* What it held before is still there, and it goes on working. */
        CHECK(!failed || [result hasPrefix:@"NSMallocException: "] ||
              [result isEqualToString:@"nothing"]);
        if (failed && ![result hasPrefix:@"NSMalloc"] && ![result isEqualToString:@"nothing"])
            printf("%s\n", [result UTF8String]);
        CHECK([object isEqual:[[object copy] autorelease]]);
        works[i].run(object);
        CHECK([object isEqual:[[object mutableCopy] autorelease]]);
        [pool drain];
        if (!failed)
            break;
        places++;
    }
    CHECK(places > 0 || strcmp(works[i].name, "set a dictionary") == 0);
    if (failures != before)
        printf("memory: %s\n", works[i].name);
}
}

enum { THREADS = 4, ROUNDS = 200 };

static NSArray *shared_array;
static NSSet *shared_set;
static NSOrderedSet *shared_ordered;
static NSDictionary *shared_dictionary;
static _Atomic int thread_errors;

/* What does not change, and what each thread has to itself. */
static void *use_collections(void *argument)
{
    uint32_t seed = (uint32_t)(uintptr_t)argument;
    int errors = 0;

    for (int round = 0; round < ROUNDS; round++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        NSUInteger const index = random_below(&seed, 100);
        id const object = [shared_array objectAtIndex:index];
        NSMutableArray *const mine = [[shared_array mutableCopy] autorelease];
        NSUInteger seen = 0;

        errors += ![shared_set containsObject:object];
        errors += [shared_ordered indexOfObject:object] != index;
        errors += [shared_dictionary objectForKey:object] != object;
        for (id each in shared_dictionary)
            seen += [shared_dictionary objectForKey:each] == each;
        errors += seen != 100;
        [mine removeObject:object];
        [mine addObject:@"own"];
        errors += [mine count] != 100 || [[NSSet setWithArray:mine] count] != 100;
        errors += [[[shared_dictionary copy] autorelease] count] != 100;
        errors += [@[] count] != 0 || [@{} count] != 0 || [[NSData data] length] != 0;
        [pool drain];
    }
    atomic_fetch_add(&thread_errors, errors);
    return NULL;
}

static void with_threads(BOOL changeable)
{
    NSMutableArray *const all = [NSMutableArray array];
    NSMutableOrderedSet *const ordered = [NSMutableOrderedSet orderedSet];
    pthread_t threads[THREADS];

    for (long i = 0; i < 100; i++)
        [all addObject:[Item item:i]];
    /* From the end, so that the table of the ordered set has old indexes, which reads must not
       correct. */
    for (Item *each in [all reverseObjectEnumerator])
        [ordered insertObject:each atIndex:0];
    shared_array = changeable ? all : [[all copy] autorelease];
    shared_ordered = changeable ? ordered : [[ordered copy] autorelease];
    /* A dictionary has its keys copied, but for a CF function. */
    CFMutableDictionaryRef const table = CFDictionaryCreateMutable(
        NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    for (Item *each in all)
        CFDictionarySetValue(table, each, each);
    shared_dictionary = [(NSDictionary *)table autorelease];
    shared_set = changeable ? [NSMutableSet setWithArray:all] : [NSSet setWithArray:all];
    for (uintptr_t i = 0; i < THREADS; i++)
        CHECK(pthread_create(&threads[i], NULL, use_collections, (void *)(i + 1)) == 0);
    for (int i = 0; i < THREADS; i++)
        pthread_join(threads[i], NULL);
    CHECK(thread_errors == 0);
}

struct tally memory_checks(void)
{
    limits();
    with_threads(NO);
    with_threads(YES);
    without_memory();
    return (struct tally){checks, failures};
}
