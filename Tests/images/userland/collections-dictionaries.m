/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* NSDictionary and NSMutableDictionary. */

#include "collections.h"

static NSDictionary *with_objects(id const *keys, id const *objects, NSUInteger count)
{
    return [NSDictionary dictionaryWithObjects:objects forKeys:keys count:count];
}

static NSDictionary *mutable_dictionary(id const *keys, id const *objects, NSUInteger count)
{
    NSMutableDictionary *const dictionary = [NSMutableDictionary dictionary];

    for (NSUInteger i = 0; i < count; i++)
        dictionary[keys[i]] = objects[i];
    return dictionary;
}

static NSDictionary *copied(id const *keys, id const *objects, NSUInteger count)
{
    return [[mutable_dictionary(keys, objects, count) copy] autorelease];
}

static NSDictionary *of_cf(id const *keys, id const *objects, NSUInteger count)
{
    return (NSDictionary *)CFAutorelease(CFDictionaryCreate(
        NULL, (const void **)(uintptr_t)keys, (const void **)(uintptr_t)objects, (CFIndex)count,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
}

static NSDictionary *of_cf_mutable(id const *keys, id const *objects, NSUInteger count)
{
    CFMutableDictionaryRef const dictionary = CFDictionaryCreateMutable(
        NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

    for (NSUInteger i = 0; i < count; i++)
        CFDictionarySetValue(dictionary, keys[i], objects[i]);
    return (NSDictionary *)CFAutorelease(dictionary);
}

static NSDictionary *of_subclass(id const *keys, id const *objects, NSUInteger count)
{
    return [ProbeDictionary dictionaryWithObjects:objects forKeys:keys count:count];
}

static NSDictionary *of_mutable_subclass(id const *keys, id const *objects, NSUInteger count)
{
    return [ProbeMutableDictionary dictionaryWithObjects:objects forKeys:keys count:count];
}

static const struct {
    const char *name;
    NSDictionary *(*make)(id const *keys, id const *objects, NSUInteger count);
    BOOL changes;
} kinds[] = {
    {"immutable", with_objects, NO},
    {"mutable", mutable_dictionary, YES},
    {"copy", copied, NO},
    {"CFDictionary", of_cf, NO},
    {"mutable CFDictionary", of_cf_mutable, YES},
    {"subclass", of_subclass, NO},
    {"mutable subclass", of_mutable_subclass, YES},
};

/* Key i has object i, and each object is there once. */
static int holds(NSDictionary *dictionary, id const *keys, id const *objects, NSUInteger count)
{
    if ([dictionary count] != count)
        return 0;
    for (NSUInteger i = 0; i < count; i++)
        if ([dictionary objectForKey:keys[i]] != objects[i])
            return 0;
    return 1;
}

/* The place of a key, and that it was not there before. */
static NSUInteger mark(uint8_t *seen, id const *keys, NSUInteger count, id key)
{
    for (NSUInteger i = 0; i < count; i++)
        if ([keys[i] isEqual:key]) {
            if (seen[i]++ != 0)
                break;
            return i;
        }
    return NSNotFound;
}

static int all_marked(uint8_t *seen, NSUInteger count)
{
    int all = 1;

    for (NSUInteger i = 0; i < count; i++)
        all &= seen[i] == 1;
    memset(seen, 0, count);
    return all;
}

static void enumerating(NSDictionary *dictionary, id const *keys, id const *objects,
                        NSUInteger count)
{
    uint8_t *const seen = calloc(count + 1, 1);
    NSEnumerator *enumerator = [dictionary keyEnumerator];
    NSUInteger __block wrong = 0, visited = 0;
    _Atomic long __block sum = 0;
    id object, *some_keys = calloc(count + 1, sizeof(id)), *some = calloc(count + 1, sizeof(id));

    for (id key in dictionary)
        wrong += mark(seen, keys, count, key) == NSNotFound;
    CHECK(all_marked(seen, count) && wrong == 0);
    while ((object = [enumerator nextObject]) != nil)
        wrong += mark(seen, keys, count, object) == NSNotFound;
    CHECK(all_marked(seen, count) && wrong == 0);
    enumerator = [dictionary objectEnumerator];
    while ((object = [enumerator nextObject]) != nil)
        visited += [object isKindOfClass:[Item class]];
    CHECK(visited == count);
    [dictionary enumerateKeysAndObjectsUsingBlock:^(id key, id each, BOOL *stop) {
      NSUInteger const index = mark(seen, keys, count, key);

      (void)stop;
      wrong += index == NSNotFound || objects[index] != each;
    }];
    CHECK(all_marked(seen, count) && wrong == 0);
    [dictionary enumerateKeysAndObjectsWithOptions:NSEnumerationConcurrent
                                        usingBlock:^(id key, id each, BOOL *stop) {
                                          (void)key;
                                          (void)stop;
                                          atomic_fetch_add(&sum, ((Item *)each)->_value + 1);
                                        }];
    for (NSUInteger i = 0; i < count; i++)
        sum -= ((Item *)objects[i])->_value + 1;
    CHECK(sum == 0);
    visited = 0;
    [dictionary enumerateKeysAndObjectsUsingBlock:^(id key, id each, BOOL *stop) {
      (void)key;
      (void)each;
      *stop = ++visited == 2;
    }];
    CHECK(visited == (count < 2 ? count : 2));
    for (id key in [dictionary allKeys])
        wrong += mark(seen, keys, count, key) == NSNotFound;
    CHECK(all_marked(seen, count) && wrong == 0);

    /* The keys and the objects are in the same order, and so are the lists of both. */
    [dictionary getObjects:some andKeys:some_keys count:count];
    for (NSUInteger i = 0; i < count; i++) {
        NSUInteger const index = mark(seen, keys, count, some_keys[i]);

        wrong += index == NSNotFound || objects[index] != some[i];
        wrong += [[dictionary allKeys] objectAtIndex:i] != some_keys[i];
        wrong += [[dictionary allValues] objectAtIndex:i] != some[i];
    }
    CHECK(all_marked(seen, count) && wrong == 0);
    memset(some, 0, count * sizeof(id));
    [dictionary getObjects:some andKeys:NULL count:count / 2];
    CHECK(some[count / 2] == nil && (count < 2 || some[count / 2 - 1] != nil));
    [dictionary getObjects:NULL andKeys:some count:count];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [dictionary getObjects:some andKeys:some_keys];
#pragma clang diagnostic pop
    CHECK(count == 0 || some[0] == [dictionary objectForKey:some_keys[0]]);
    free(some);
    free(some_keys);
    free(seen);
}

static void deriving(NSDictionary *dictionary, id const *keys, id const *objects, NSUInteger count)
{
    NSArray *sorted, *found;
    NSSet *passed;
    Item *const missing = [Item item:-1];
    long last = -1;
    int wrong = 0;

    CHECK([dictionary objectForKey:missing] == nil && dictionary[missing] == nil);
    CHECK([dictionary objectForKey:(id _Nonnull)nil] == nil);
    CHECK(count == 0 || dictionary[[[keys [0] copy] autorelease]] == objects[0]);
    CHECK([[dictionary allKeysForObject:missing] count] == 0);
    for (NSUInteger i = 0; i < count; i += count / 8 + 1) {
        NSArray *const have = [dictionary allKeysForObject:[[objects [i] copy] autorelease]];
        NSUInteger want = 0;

        for (NSUInteger j = 0; j < count; j++)
            want += [objects[j] isEqual:objects[i]];
        CHECK([have count] == want && [have containsObject:keys[i]]);
    }
    found = [dictionary
        objectsForKeys:[NSArray arrayWithObjects:missing, count == 0 ? missing : keys[0], nil]
        notFoundMarker:@"none"];
    CHECK([found count] == 2 && [[found objectAtIndex:0] isEqual:@"none"] &&
          [found objectAtIndex:1] == (count == 0 ? (id) @"none" : objects[0]));

    for (int way = 0; way < 3; way++) {
        sorted = way == 0 ? [dictionary keysSortedByValueUsingSelector:@selector(compare:)]
                 : way == 1
                     ? [dictionary keysSortedByValueUsingComparator:by_value()]
                     : [dictionary keysSortedByValueWithOptions:NSSortStable | NSSortConcurrent
                                                usingComparator:by_value()];
        last = -1;
        for (id key in sorted) {
            long const value = ((Item *)[dictionary objectForKey:key])->_value;

            wrong += value < last;
            last = value;
        }
        CHECK([sorted count] == count && wrong == 0);
    }
    passed = [dictionary keysOfEntriesPassingTest:^BOOL(id key, id object, BOOL *stop) {
      (void)key;
      (void)stop;
      return ((Item *)object)->_value % 2 == 0;
    }];
    for (NSUInteger i = 0; i < count; i++)
        wrong += [passed containsObject:keys[i]] != (((Item *)objects[i])->_value % 2 == 0);
    CHECK(wrong == 0);
    CHECK([[dictionary keysOfEntriesWithOptions:NSEnumerationConcurrent
                                    passingTest:^BOOL(id key, id object, BOOL *stop) {
                                      (void)key;
                                      (void)stop;
                                      return ((Item *)object)->_value % 2 == 0;
                                    }] isEqual:passed]);
}

static void copying(NSDictionary *dictionary, id const *keys, id const *objects, NSUInteger count)
{
    NSDictionary *const copy = [dictionary copy];
    NSMutableDictionary *const mutable = [dictionary mutableCopy];
    NSDictionary *const deep = [[NSDictionary alloc] initWithDictionary:dictionary copyItems:YES];

    CHECK(holds(copy, keys, objects, count) && holds(mutable, keys, objects, count));
    CHECK([mutable isKindOfClass:[NSMutableDictionary class]] && (id) mutable != (id)dictionary);
    [mutable setObject:@"more" forKey:@"new"];
    CHECK([dictionary count] == count && [copy count] == count && [mutable count] == count + 1);
    CHECK([deep count] == count && (count == 0 || [deep objectForKey:keys[0]] != objects[0]));
    CHECK([dictionary isEqual:copy] && [copy isEqualToDictionary:dictionary]);
    CHECK([dictionary isEqual:deep] && ![dictionary isEqual:mutable]);
    /* Measured. */
    CHECK([dictionary hash] == count && [copy hash] == count);
    if (count > 0) {
        [mutable removeObjectForKey:@"new"];
        CHECK([mutable isEqual:dictionary]);
        [mutable setObject:@"other" forKey:keys[0]];
        CHECK(![mutable isEqual:dictionary] && ![dictionary isEqual:mutable]);
    }
    [copy release];
    [mutable release];
    [deep release];
}

static void reading(void)
{
    static const NSUInteger counts[] = {0, 1, 2, 3, 7, 17, 65, 200};

    for (size_t c = 0; c < COUNT_OF(counts); c++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        NSUInteger const count = counts[c];
        id keys[200], objects[200];

        for (NSUInteger i = 0; i < count; i++) {
            keys[i] = [Item item:(long)((i * 7919 + 3) % 1009)];
            objects[i] = [Item item:(long)(i * 31 % 23)];
        }
        for (size_t k = 0; k < COUNT_OF(kinds); k++) {
            int const before = failures;
            NSDictionary *const dictionary = kinds[k].make(keys, objects, count);

            CHECK(holds(dictionary, keys, objects, count));
            enumerating(dictionary, keys, objects, count);
            deriving(dictionary, keys, objects, count);
            copying(dictionary, keys, objects, count);
            for (size_t other = 0; other < COUNT_OF(kinds); other++)
                CHECK([dictionary isEqual:kinds[other].make(keys, objects, count)]);
            if (failures != before)
                printf("dictionaries: %s with %lu entries\n", kinds[k].name, (unsigned long)count);
        }
        [pool drain];
    }
}

/* What a mutable dictionary is compared with: the object of each of these keys, or nil. */
enum { KEYS = 120 };

static int same_as(NSDictionary *dictionary, id const *model)
{
    NSUInteger count = 0;

    for (long i = 0; i < KEYS; i++) {
        count += model[i] != nil;
        if ([dictionary objectForKey:[Item item:i]] != model[i])
            return 0;
    }
    return [dictionary count] == count;
}

static void change(NSMutableDictionary *dictionary, id *model, uint32_t *seed)
{
    long const key = (long)random_below(seed, KEYS), more = (long)random_below(seed, KEYS);
    Item *const name = [Item item:key], *const object = [Item item:(long)random_below(seed, 9)];

    switch (random_below(seed, 40)) {
    case 0:
        [dictionary removeAllObjects];
        memset(model, 0, KEYS * sizeof(id));
        break;
    case 1:
        [dictionary removeObjectsForKeys:@[ name, [Item item:more], [Item item:KEYS] ]];
        model[key] = model[more] = nil;
        break;
    case 2:
        [dictionary addEntriesFromDictionary:@{name : object, [Item item:more] : name}];
        if (key == more)
            model[key] = object;
        else {
            model[key] = object;
            model[more] = name;
        }
        break;
    case 3:
        [dictionary setDictionary:@{name : object}];
        memset(model, 0, KEYS * sizeof(id));
        model[key] = object;
        break;
    case 4:
        [dictionary setDictionary:dictionary];
        [dictionary addEntriesFromDictionary:dictionary];
        break;
    case 5:
        dictionary[name] = nil;
        model[key] = nil;
        break;
    case 6:
        dictionary[name] = object;
        model[key] = object;
        break;
    default:
        if (random_below(seed, 5) < 2) {
            [dictionary removeObjectForKey:name];
            model[key] = nil;
        }
        else {
            [dictionary setObject:object forKey:name];
            model[key] = object;
        }
        break;
    }
}

static void changing(void)
{
    for (size_t k = 0; k < COUNT_OF(kinds); k++) {
        if (!kinds[k].changes)
            continue;

        NSAutoreleasePool *const outer = [[NSAutoreleasePool alloc] init];
        id model[KEYS] = {nil};
        uint32_t seed = 99 + (uint32_t)k;
        NSMutableDictionary *dictionary;
        int wrong = 0;

        dictionary = (NSMutableDictionary *)kinds[k].make(NULL, NULL, 0);
        for (int i = 0; i < 6000 && wrong == 0; i++) {
            NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

            change(dictionary, model, &seed);
            if (i % 8 == 0)
                wrong = !same_as(dictionary, model);
            [pool drain];
        }
        CHECK(wrong == 0);
        if (wrong)
            printf("dictionaries: %s after changes\n", kinds[k].name);
        [outer drain];
    }
}

static void keys_and_values(void)
{
    NSMutableString *const name = [NSMutableString stringWithString:@"name"];
    NSMutableDictionary *const dictionary = [NSMutableDictionary dictionary];
    Item *const first = [Item item:1], *const second = [Item item:1];

    /* Documented: a dictionary copies its keys. */
    dictionary[name] = @1;
    [name appendString:@"!"];
    CHECK([dictionary[@"name"] isEqual:@1] && dictionary[name] == nil);
    CHECK([[NSDictionary dictionaryWithObject:@1 forKey:name] objectForKey:@"name!"] != nil);

    /* Assumed: the key that is there stays, and in a list the first of two equal keys wins. */
    [dictionary removeAllObjects];
    [dictionary setObject:@"a" forKey:first];
    id const kept = [[dictionary allKeys] objectAtIndex:0];
    [dictionary setObject:@"b" forKey:second];
    CHECK([[dictionary allKeys] objectAtIndex:0] == kept && [dictionary[first] isEqual:@"b"]);
    for (size_t k = 0; k < COUNT_OF(kinds); k++) {
        id const keys[] = {@"k", @"l", @"k"}, objects[] = {@"1", @"2", @"3"};

        if (!kinds[k].changes)
            CHECK([kinds[k].make(keys, objects, 3) count] == 2);
    }
    CHECK([[NSDictionary dictionaryWithObjects:@[ @"1", @"2" ]
                                       forKeys:@[ @"k", @"k" ]][@"k"] isEqual:@"1"]);

    /* Documented: a key with an @ goes to the dictionary itself, without it. */
    dictionary[@"count"] = @"mine";
    CHECK([[dictionary valueForKey:@"count"] isEqual:@"mine"]);
    CHECK([dictionary valueForKey:@"missing"] == nil);
    [dictionary setValue:@"v" forKey:@"set"];
    CHECK([dictionary[@"set"] isEqual:@"v"]);
    [dictionary setValue:nil forKey:@"set"];
    CHECK(dictionary[@"set"] == nil);

    /* A shared key set is a hint; what is made with it is a dictionary as any other. */
    id const shared = [NSDictionary sharedKeySetForKeys:@[ @"a", @"b" ]];
    NSMutableDictionary *const from_shared =
        [NSMutableDictionary dictionaryWithSharedKeySet:shared];
    from_shared[@"a"] = @1;
    from_shared[@"c"] = @3;
    CHECK([from_shared isEqual:(@{@"a" : @1, @"c" : @3})]);
}

static void creating(void)
{
    static const struct {
        const char *name;
        NSUInteger count;
    } sizes[] = {{"__NSDictionary0", 0}, {"__NSSingleEntryDictionaryI", 1}, {"__NSDictionaryI", 2}};
    id const keys[] = {@"a", @"b"}, objects[] = {@"1", @"2"};
    NSDictionary *const none = @{};
    NSDictionary *const both = @{@"a" : @"1", @"b" : @"2"};

    /* Measured. */
    for (size_t i = 0; i < COUNT_OF(sizes); i++) {
        CHECK(strcmp(object_getClassName(with_objects(keys, objects, sizes[i].count)),
                     sizes[i].name) == 0);
        CHECK(strcmp(object_getClassName(copied(keys, objects, sizes[i].count)), sizes[i].name) ==
              0);
    }
    CHECK(strcmp(object_getClassName([NSMutableDictionary dictionary]), "__NSDictionaryM") == 0);
    CHECK(strcmp(object_getClassName(of_cf(keys, objects, 2)), "__NSCFDictionary") == 0);
    CHECK([NSDictionary dictionary] == none && [[NSDictionary alloc] init] == none);
    CHECK([[both copy] autorelease] == both);

    CHECK(holds([NSDictionary dictionaryWithObjectsAndKeys:@"1", @"a", @"2", @"b", nil], keys,
                objects, 2));
    CHECK(holds([[[NSDictionary alloc] initWithObjectsAndKeys:@"1", @"a", nil] autorelease], keys,
                objects, 1));
    CHECK(holds([NSMutableDictionary dictionaryWithObjectsAndKeys:@"1", @"a", @"2", @"b", nil],
                keys, objects, 2));
    CHECK([[[[NSDictionary alloc] initWithObjectsAndKeys:nil] autorelease] count] == 0);
    CHECK(holds([NSDictionary dictionaryWithDictionary:both], keys, objects, 2));
    CHECK(holds([NSMutableDictionary dictionaryWithDictionary:both], keys, objects, 2));
    CHECK(holds([[[NSDictionary alloc] initWithDictionary:both] autorelease], keys, objects, 2));
    CHECK(holds([[[NSMutableDictionary alloc] initWithObjects:@[ @"1", @"2" ]
                                                      forKeys:@[ @"a", @"b" ]] autorelease],
                keys, objects, 2));
    CHECK([[NSMutableDictionary dictionaryWithCapacity:100] count] == 0);
    CHECK(object_getClass([ProbeDictionary dictionaryWithDictionary:both]) ==
          [ProbeDictionary class]);
    CHECK(object_getClass([ProbeMutableDictionary dictionaryWithObject:@"1" forKey:@"a"]) ==
          [ProbeMutableDictionary class]);
    CHECK(class_getSuperclass([NSMutableDictionary class]) == [NSDictionary class]);
    CHECK([NSDictionary conformsToProtocol:@protocol(NSFastEnumeration)]);
}

@interface ProbeBareDictionary : NSDictionary
@end
@implementation ProbeBareDictionary
@end

static void mistakes(void)
{
    NSDictionary *const two = @{@"a" : @"1", @"b" : @"2"};
    NSMutableDictionary *const mutable = [[two mutableCopy] autorelease];
    id const nothing = nil, hole[] = {@"a", nil}, full[] = {@"a", @"b"};
    id const *const holes = hole, *const fulls = full;
    /* The names are documented and the texts assumed. */
    CHECK_RAISES(
        "NSInvalidArgumentException: *** -[__NSDictionaryM setObject:forKey:]: object cannot be "
        "nil (key: k)",
        [mutable setObject:nothing forKey:@"k"]);
    CHECK_RAISES(
        "NSInvalidArgumentException: *** -[__NSDictionaryM setObject:forKey:]: key cannot be nil",
        [mutable setObject:@"o" forKey:nothing]);
    CHECK_RAISES(
        "NSInvalidArgumentException: *** -[__NSDictionaryM setObject:forKeyedSubscript:]: key "
        "cannot be nil",
        mutable[(id _Nonnull)nothing] = @"o");
    CHECK_RAISES(
        "NSInvalidArgumentException: *** -[__NSDictionaryM removeObjectForKey:]: key cannot be "
        "nil",
        [mutable removeObjectForKey:nothing]);
    CHECK_RAISES("NSInvalidArgumentException: *** -[__NSPlaceholderDictionary "
                 "initWithObjects:forKeys:count:]: attempt to insert nil object from objects[1]",
                 (void)[NSDictionary dictionaryWithObjects:holes forKeys:fulls count:2]);
    CHECK_RAISES("NSInvalidArgumentException: *** -[__NSPlaceholderDictionary "
                 "initWithObjects:forKeys:count:]: attempt to insert nil key from keys[1]",
                 (void)[NSDictionary dictionaryWithObjects:fulls forKeys:holes count:2]);
    CHECK_RAISES("NSInvalidArgumentException: *** -[NSDictionary initWithObjects:forKeys:]: "
                 "count of objects (1) differs from count of keys (2)",
                 (void)[NSDictionary dictionaryWithObjects:@[ @"1" ] forKeys:@[ @"a", @"b" ]]);
    CHECK_RAISES("NSInvalidArgumentException: *** -[__NSDictionaryI "
                 "enumerateKeysAndObjectsWithOptions:usingBlock:]: "
                 "block cannot be nil",
                 [two enumerateKeysAndObjectsUsingBlock:nothing]);
    CHECK_RAISES(
        "NSInternalInconsistencyException: -[__NSCFDictionary setObject:forKey:]: mutating method "
        "sent to immutable object",
        [(NSMutableDictionary *)of_cf((id const[]){@"a"}, (id const[]){@"1"}, 1) setObject:@"x"
                                                                                    forKey:@"a"]);
    CHECK_RAISES(
        "NSInvalidArgumentException: *** -[NSDictionary count]: method only defined for abstract "
        "class.  Define -[ProbeBareDictionary count]!",
        (void)[[[[ProbeBareDictionary alloc] init] autorelease] count]);
    CHECK([mutable isEqual:two]);
    [mutable removeObjectForKey:@"missing"];
    CHECK([mutable isEqual:two] && ![two isEqual:@"a"] && ![two isEqual:nothing]);
}

static void during_enumeration(void)
{
    for (size_t k = 0; k < COUNT_OF(kinds); k++) {
        id const keys[] = {@"a", @"b", @"c"}, objects[] = {@"1", @"2", @"3"};

        /* The subclass has no count of changes: its number of entries is what is seen. */
        if (!kinds[k].changes)
            continue;
        for (int way = 0; way < 3; way++) {
            NSMutableDictionary *const all = (NSMutableDictionary *)kinds[k].make(keys, objects, 3);
            NSEnumerator *const enumerator = [all keyEnumerator];
            NSString *const text = raised(^{
              if (way == 0)
                  for (id key in all)
                      all[[key stringByAppendingString:@"x"]] = @"y";
              else if (way == 1)
                  [all enumerateKeysAndObjectsUsingBlock:^(id key, id object, BOOL *stop) {
                    (void)object;
                    (void)stop;
                    [all removeObjectForKey:key];
                  }];
              else
                  while ([enumerator nextObject] != nil)
                      [all removeAllObjects];
            });

            if (kinds[k].make == of_mutable_subclass)
                continue;
            CHECK([text hasSuffix:@"> was mutated while being enumerated."]);
        }
    }
}

static void describing(void)
{
    /* Keys that are all strings come sorted, which is documented. */
    CHECK(same_text([(@{@"b" : @"2",
                        @"a" : @1,
                        @"c d" : @{}}) description],
                    @"{\n    a = 1;\n    b = 2;\n    \"c d\" =     {\n    };\n}"));
    CHECK(same_text([@{} description], @"{\n}"));
    CHECK(same_text([@{@1 : @"x"} descriptionWithLocale:nil], @"{\n    1 = x;\n}"));
    CHECK(same_text([@{@1 : @"x"} descriptionWithLocale:nil indent:1],
                    @"    {\n        1 = x;\n    }"));
}

/* The table is whole when an object that goes looks at it. */
static void releasing(void)
{
    NSMutableDictionary *const dictionary = [NSMutableDictionary dictionary];
    long const before = living;
    int __block wrong = 0;

    for (int i = 0; i < 30; i++) {
        Item *const item = [[Item alloc] init];

        item->_value = i;
        [dictionary setObject:item forKey:[NSNumber numberWithInt:i]];
        [item release];
    }
    on_dealloc = ^(Item *item) {
      [dictionary enumerateKeysAndObjectsUsingBlock:^(id key, id object, BOOL *stop) {
        (void)key;
        (void)stop;
        wrong += object == item;
      }];
    };
    [dictionary removeObjectForKey:@3];
    dictionary[@4] = @"x";
    [dictionary removeObjectsForKeys:@[ @5, @6 ]];
    CHECK(living == before + 26);
    [dictionary setDictionary:@{@1 : @"y"}];
    CHECK(living == before && wrong == 0);
    on_dealloc = nil;
}

struct tally dictionary_checks(void)
{
    creating();
    reading();
    changing();
    keys_and_values();
    during_enumeration();
    describing();
    mistakes();
    releasing();
    return (struct tally){checks, failures};
}
