/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Every public function of CFArray.h, CFDictionary.h, CFSet.h and CFData.h, called with an object
 * of each class behind the NS classes and of a subclass that has only what its public class asks
 * for. What a CF object of the same contents gives is the expected answer.
 */

#include "collections.h"

enum { SIZES = 5, MOST = 40 };
static const NSUInteger sizes[SIZES] = {0, 1, 2, 9, MOST};

static CFComparisonResult ascending(const void *one, const void *two, void *context)
{
    ++*(int *)context;
    return (CFComparisonResult)[(Item *)one compare:(Item *)two];
}

static void add_value(const void *value, void *context)
{
    *(long *)context += ((const Item *)value)->_value + 1;
}

static void add_both(const void *key, const void *value, void *context)
{
    *(long *)context += ((const Item *)key)->_value * 3 + ((const Item *)value)->_value;
}

static int same_array(CFArrayRef one, CFArrayRef two)
{
    CFIndex const count = CFArrayGetCount(one);
    int same = count == CFArrayGetCount(two);

    for (CFIndex i = 0; same && i < count; i++)
        same = CFArrayGetValueAtIndex(one, i) == CFArrayGetValueAtIndex(two, i);
    return same;
}

static void array_functions(CFArrayRef array, CFArrayRef right)
{
    CFIndex const count = CFArrayGetCount(right);
    CFRange const part = CFRangeMake(count / 3, count / 2), all = CFRangeMake(0, count);
    const void *got[MOST + 1] = {NULL}, *want[MOST + 1] = {NULL};
    long sum = 0, right_sum = 0;
    int calls = 0;
    CFArrayRef copy;
    CFMutableArrayRef mutable;

    CHECK(CFGetTypeID(array) == CFArrayGetTypeID() && CFArrayGetCount(array) == count);
    CHECK(same_array(array, right) && CFEqual(array, right) && CFEqual(right, array));
    CHECK(CFHash(array) == CFHash(right));
    for (long value = -1; value < 12; value++) {
        Item *const item = [Item item:value];

        CHECK(CFArrayContainsValue(array, all, item) == CFArrayContainsValue(right, all, item));
        CHECK(CFArrayGetCountOfValue(array, part, item) ==
              CFArrayGetCountOfValue(right, part, item));
        CHECK(CFArrayGetFirstIndexOfValue(array, all, item) ==
              CFArrayGetFirstIndexOfValue(right, all, item));
        CHECK(CFArrayGetLastIndexOfValue(array, all, item) ==
              CFArrayGetLastIndexOfValue(right, all, item));
        CHECK(CFArrayGetFirstIndexOfValue(array, part, item) ==
              CFArrayGetFirstIndexOfValue(right, part, item));
        CHECK(CFArrayBSearchValues(array, all, item, ascending, &calls) ==
              CFArrayBSearchValues(right, all, item, ascending, &calls));
    }
    CFArrayGetValues(array, part, got);
    CFArrayGetValues(right, part, want);
    CHECK(memcmp(got, want, sizeof(got)) == 0);
    CFArrayApplyFunction(array, part, add_value, &sum);
    CFArrayApplyFunction(right, part, add_value, &right_sum);
    CHECK(sum == right_sum);
    copy = CFArrayCreateCopy(NULL, array);
    CHECK(same_array(copy, right));
    CFRelease(copy);
    mutable = CFArrayCreateMutableCopy(NULL, 0, array);
    CFArrayAppendArray(mutable, array, part);
    CHECK(CFArrayGetCount(mutable) == count + part.length);
    CFRelease(mutable);
}

/* Each function that changes an array. */
static void change_array(CFMutableArrayRef array, int which, const void *const *values)
{
    CFIndex const count = CFArrayGetCount(array);
    int calls = 0;

    switch (which) {
    case 0:
        CFArrayAppendValue(array, values[0]);
        break;
    case 1:
        CFArrayInsertValueAtIndex(array, count / 2, values[0]);
        break;
    case 2:
        CFArraySetValueAtIndex(array, count / 2, values[0]);
        break;
    case 3:
        CFArraySetValueAtIndex(array, count, values[0]);
        break;
    case 4:
        if (count > 0)
            CFArrayRemoveValueAtIndex(array, count / 2);
        break;
    case 5:
        CFArrayRemoveAllValues(array);
        break;
    case 6:
        CFArrayReplaceValues(array, CFRangeMake(count / 3, count / 2), (const void **)values, 3);
        break;
    case 7:
        CFArrayReplaceValues(array, CFRangeMake(count / 3, count / 2), NULL, 0);
        break;
    case 8:
        if (count > 0)
            CFArrayExchangeValuesAtIndices(array, 0, count - 1);
        break;
    case 9:
        CFArraySortValues(array, CFRangeMake(0, count), ascending, &calls);
        break;
    default:
        CFArrayAppendArray(array, array, CFRangeMake(0, count));
        break;
    }
}

static void arrays(void)
{
    for (size_t s = 0; s < SIZES; s++) {
        NSUInteger const count = sizes[s];
        id objects[MOST];
        CFArrayRef right;

        for (NSUInteger i = 0; i < count; i++)
            objects[i] = [Item item:(long)(i * 7 % 10)];
        right = (CFArrayRef)CFAutorelease(
            CFArrayCreate(NULL, (const void **)objects, (CFIndex)count, &kCFTypeArrayCallBacks));
        NSArray *const others[] = {[NSArray arrayWithObjects:objects count:count],
                                   [NSMutableArray arrayWithObjects:objects count:count],
                                   [ProbeArray arrayWithObjects:objects count:count],
                                   [ProbeMutableArray arrayWithObjects:objects count:count]};

        for (size_t i = 0; i < COUNT_OF(others); i++) {
            int const before = failures;

            array_functions((CFArrayRef)others[i], right);
            if (failures != before)
                printf("CFArray functions: %s\n", object_getClassName(others[i]));
        }
        for (int which = 0; which <= 10; which++) {
            CFMutableArrayRef const expected = CFArrayCreateMutableCopy(NULL, 0, right);
            id const values[] = {[Item item:4], [Item item:1], [Item item:20]};

            change_array(expected, which, (const void *const *)values);
            for (int own = 0; own < 2; own++) {
                NSMutableArray *const array =
                    own ? [ProbeMutableArray arrayWithObjects:objects count:count]
                        : [NSMutableArray arrayWithObjects:objects count:count];

                change_array((CFMutableArrayRef)array, which, (const void *const *)values);
                /* A sort of CF's need not keep equal objects in their order. */
                CHECK(which == 9 ? CFEqual(array, expected)
                                 : same_array((CFArrayRef)array, expected));
                if (!CFEqual(array, expected))
                    printf("change %d of %s with %lu\n", which, object_getClassName(array),
                           (unsigned long)count);
            }
            CFRelease(expected);
        }
    }
}

static void dictionary_functions(CFDictionaryRef dictionary, CFDictionaryRef right)
{
    CFIndex const count = CFDictionaryGetCount(right);
    const void *keys[MOST], *values[MOST], *found, *right_found;
    long sum = 0, right_sum = 0;
    CFDictionaryRef copy;
    CFMutableDictionaryRef mutable;
    int wrong = 0;

    CHECK(CFGetTypeID(dictionary) == CFDictionaryGetTypeID());
    CHECK(CFDictionaryGetCount(dictionary) == count && CFHash(dictionary) == CFHash(right));
    CHECK(CFEqual(dictionary, right) && CFEqual(right, dictionary));
    for (long value = -1; value < MOST + 1; value++) {
        Item *const item = [Item item:value];

        CHECK(CFDictionaryGetValue(dictionary, item) == CFDictionaryGetValue(right, item));
        CHECK(CFDictionaryContainsKey(dictionary, item) == CFDictionaryContainsKey(right, item));
        CHECK(CFDictionaryGetCountOfKey(dictionary, item) ==
              CFDictionaryGetCountOfKey(right, item));
        CHECK(CFDictionaryContainsValue(dictionary, item) ==
              CFDictionaryContainsValue(right, item));
        CHECK(CFDictionaryGetCountOfValue(dictionary, item) ==
              CFDictionaryGetCountOfValue(right, item));
        found = right_found = NULL;
        CHECK(CFDictionaryGetValueIfPresent(dictionary, item, &found) ==
              CFDictionaryGetValueIfPresent(right, item, &right_found));
        CHECK(found == right_found);
    }
    CFDictionaryGetKeysAndValues(dictionary, keys, values);
    for (CFIndex i = 0; i < count; i++)
        wrong += CFDictionaryGetValue(right, keys[i]) != values[i];
    CHECK(wrong == 0);
    CFDictionaryGetKeysAndValues(dictionary, NULL, values);
    CFDictionaryGetKeysAndValues(dictionary, keys, NULL);
    CFDictionaryApplyFunction(dictionary, add_both, &sum);
    CFDictionaryApplyFunction(right, add_both, &right_sum);
    CHECK(sum == right_sum);
    copy = CFDictionaryCreateCopy(NULL, dictionary);
    CHECK(CFEqual(copy, right));
    CFRelease(copy);
    mutable = CFDictionaryCreateMutableCopy(NULL, 0, dictionary);
    CFDictionarySetValue(mutable, CFSTR("k"), CFSTR("v"));
    CHECK(CFDictionaryGetCount(mutable) == count + 1);
    CFRelease(mutable);
}

static void change_dictionary(CFMutableDictionaryRef dictionary, int which, id key, id value)
{
    switch (which) {
    case 0:
        CFDictionaryAddValue(dictionary, key, value);
        break;
    case 1:
        CFDictionarySetValue(dictionary, key, value);
        break;
    case 2:
        CFDictionaryReplaceValue(dictionary, key, value);
        break;
    case 3:
        CFDictionaryRemoveValue(dictionary, key);
        break;
    default:
        CFDictionaryRemoveAllValues(dictionary);
        break;
    }
}

static void dictionaries(void)
{
    for (size_t s = 0; s < SIZES; s++) {
        NSUInteger const count = sizes[s];
        id keys[MOST], objects[MOST];
        CFDictionaryRef right;

        for (NSUInteger i = 0; i < count; i++) {
            keys[i] = [Item item:(long)i];
            objects[i] = [Item item:(long)(i * 7 % 10)];
        }
        right = (CFDictionaryRef)CFAutorelease(
            CFDictionaryCreate(NULL, (const void **)keys, (const void **)objects, (CFIndex)count,
                               &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
        Class const classes[] = {[NSDictionary class],
                                 [NSMutableDictionary class],
                                 [ProbeDictionary class],
                                 [ProbeMutableDictionary class]};

        for (size_t i = 0; i < COUNT_OF(classes); i++) {
            int const before = failures;

            dictionary_functions((CFDictionaryRef)[classes[i] dictionaryWithObjects:objects
                                                                            forKeys:keys
                                                                              count:count],
                                 right);
            if (failures != before)
                printf("CFDictionary functions: %s\n", class_getName(classes[i]));
        }
        for (int which = 0; which <= 4; which++)
            for (long key = 0; key <= MOST; key += 13) {
                CFMutableDictionaryRef const expected =
                    CFDictionaryCreateMutableCopy(NULL, 0, right);
                Item *const name = [Item item:key], *const value = [Item item:500];

                change_dictionary(expected, which, name, value);
                for (int own = 1; own < 4; own += 2) {
                    NSMutableDictionary *const dictionary =
                        [classes[own] dictionaryWithObjects:objects forKeys:keys count:count];

                    change_dictionary((CFMutableDictionaryRef)dictionary, which, name, value);
                    CHECK(CFEqual(dictionary, expected));
                }
                CFRelease(expected);
            }
    }
}

static void set_functions(CFSetRef set, CFSetRef right)
{
    CFIndex const count = CFSetGetCount(right);
    const void *values[MOST], *found, *right_found;
    long sum = 0, right_sum = 0;
    CFSetRef copy;
    CFMutableSetRef mutable;
    int wrong = 0;

    CHECK(CFGetTypeID(set) == CFSetGetTypeID() && CFSetGetCount(set) == count);
    CHECK(CFEqual(set, right) && CFEqual(right, set) && CFHash(set) == CFHash(right));
    for (long value = -1; value < MOST + 1; value++) {
        Item *const item = [Item item:value];

        CHECK(CFSetContainsValue(set, item) == CFSetContainsValue(right, item));
        CHECK(CFSetGetCountOfValue(set, item) == CFSetGetCountOfValue(right, item));
        CHECK(CFSetGetValue(set, item) == CFSetGetValue(right, item));
        found = right_found = NULL;
        CHECK(CFSetGetValueIfPresent(set, item, &found) ==
              CFSetGetValueIfPresent(right, item, &right_found));
        CHECK(found == right_found);
    }
    CFSetGetValues(set, values);
    for (CFIndex i = 0; i < count; i++)
        wrong += CFSetGetValue(right, values[i]) != values[i];
    CHECK(wrong == 0);
    CFSetApplyFunction(set, add_value, &sum);
    CFSetApplyFunction(right, add_value, &right_sum);
    CHECK(sum == right_sum);
    copy = CFSetCreateCopy(NULL, set);
    CHECK(CFEqual(copy, right));
    CFRelease(copy);
    mutable = CFSetCreateMutableCopy(NULL, 0, set);
    CFSetAddValue(mutable, CFSTR("v"));
    CHECK(CFSetGetCount(mutable) == count + 1);
    CFRelease(mutable);
}

static void change_set(CFMutableSetRef set, int which, id value)
{
    switch (which) {
    case 0:
        CFSetAddValue(set, value);
        break;
    case 1:
        CFSetSetValue(set, value);
        break;
    case 2:
        CFSetReplaceValue(set, value);
        break;
    case 3:
        CFSetRemoveValue(set, value);
        break;
    default:
        CFSetRemoveAllValues(set);
        break;
    }
}

static void sets(void)
{
    for (size_t s = 0; s < SIZES; s++) {
        NSUInteger const count = sizes[s];
        Class const classes[] = {
            [NSSet class], [NSMutableSet class], [ProbeSet class], [ProbeMutableSet class]};
        id objects[MOST];
        CFSetRef right;

        for (NSUInteger i = 0; i < count; i++)
            objects[i] = [Item item:(long)i];
        right = (CFSetRef)CFAutorelease(
            CFSetCreate(NULL, (const void **)objects, (CFIndex)count, &kCFTypeSetCallBacks));
        for (size_t i = 0; i < COUNT_OF(classes); i++) {
            int const before = failures;

            set_functions((CFSetRef)[classes[i] setWithObjects:objects count:count], right);
            if (failures != before)
                printf("CFSet functions: %s\n", class_getName(classes[i]));
        }
        for (int which = 0; which <= 4; which++)
            for (long value = 0; value <= MOST; value += 13) {
                CFMutableSetRef const expected = CFSetCreateMutableCopy(NULL, 0, right);
                Item *const item = [Item item:value];

                change_set(expected, which, item);
                for (int own = 1; own < 4; own += 2) {
                    NSMutableSet *const set = [classes[own] setWithObjects:objects count:count];

                    change_set((CFMutableSetRef)set, which, item);
                    CHECK(CFEqual(set, expected));
                    /* Documented: these two put the new value in, even if it is equal. */
                    if ((which == 1 || which == 2) && CFSetContainsValue(expected, item))
                        CHECK(CFSetGetValue((CFSetRef)set, item) == item);
                }
                CFRelease(expected);
            }
    }
}

static void data(void)
{
    static const char bytes[] = "abcabcabd 0123456789 abcabd";

    for (NSUInteger length = 0; length < sizeof(bytes); length += 13) {
        CFDataRef const right = CFDataCreate(NULL, (const UInt8 *)bytes, (CFIndex)length);
        Class const classes[] = {[NSData class], [NSMutableData class], [ProbeData class]};
        CFDataRef const part = CFDataCreate(NULL, (const UInt8 *)"abd", 3);

        for (size_t i = 0; i < COUNT_OF(classes); i++) {
            CFDataRef const other = (CFDataRef)[classes[i] dataWithBytes:bytes length:length];
            CFRange const all = CFRangeMake(0, (CFIndex)length);
            UInt8 got[32] = {0};
            CFDataRef copy;
            CFMutableDataRef mutable;

            CHECK(CFGetTypeID(other) == CFDataGetTypeID());
            CHECK(CFDataGetLength(other) == (CFIndex)length && CFHash(other) == CFHash(right));
            CHECK(CFEqual(other, right) && CFEqual(right, other));
            CHECK(length == 0 || memcmp(CFDataGetBytePtr(other), bytes, length) == 0);
            CFDataGetBytes(other, CFRangeMake(all.length / 3, all.length / 2), got);
            CHECK(memcmp(got, bytes + length / 3, length / 2) == 0 && got[length / 2] == 0);
            CHECK(CFDataFind(other, part, all, 0).location ==
                  CFDataFind(right, part, all, 0).location);
            CHECK(CFDataFind(other, (CFDataRef)[NSData dataWithBytes:"abd" length:3], all,
                             kCFDataSearchBackwards)
                      .location == CFDataFind(right, part, all, kCFDataSearchBackwards).location);
            copy = CFDataCreateCopy(NULL, other);
            CHECK(CFEqual(copy, right));
            CFRelease(copy);
            mutable = CFDataCreateMutableCopy(NULL, 0, other);
            CFDataAppendBytes(mutable, (const UInt8 *)"!", 1);
            CHECK(CFDataGetLength(mutable) == all.length + 1);
            CFRelease(mutable);
        }
        for (int which = 0; which < 6; which++)
            for (int own = 0; own < 3; own++) {
                CFMutableDataRef const target =
                    own == 0 ? CFDataCreateMutableCopy(NULL, 0, right)
                             : (CFMutableDataRef)[[own == 1 ? [NSMutableData class]
                                                            : [ProbeMutableData class] alloc] init];
                static NSData *expected;

                if (own > 0)
                    CFDataAppendBytes(target, (const UInt8 *)bytes, (CFIndex)length);
                switch (which) {
                case 0:
                    CFDataSetLength(target, (CFIndex)length / 2);
                    break;
                case 1:
                    CFDataSetLength(target, 50);
                    break;
                case 2:
                    CFDataIncreaseLength(target, 5);
                    break;
                case 3:
                    CFDataReplaceBytes(target, CFRangeMake((CFIndex)length / 2, 0),
                                       (const UInt8 *)"xyz", 3);
                    break;
                case 4:
                    CFDataDeleteBytes(target, CFRangeMake(0, (CFIndex)length / 2));
                    break;
                default:
                    if (length > 0)
                        CFDataGetMutableBytePtr(target)[0] = 'Q';
                    break;
                }
                if (own == 0)
                    expected = [[(NSData *)target copy] autorelease];
                CHECK([(NSData *)target isEqualToData:expected]);
                CFRelease(target);
            }
        CFRelease(part);
        CFRelease(right);
    }
}

/* A collection of a CF function with callbacks of its own is not one of objects. */
static void other_values(void)
{
    const void *numbers[] = {(void *)3, (void *)1, (void *)2};
    CFArrayRef const plain = CFArrayCreate(NULL, numbers, 3, NULL);
    CFArrayRef const copy = (CFArrayRef)[(NSArray *)plain copy];
    CFMutableArrayRef const changed = CFArrayCreateMutable(NULL, 0, NULL);

    CHECK(CFArrayGetValueAtIndex(copy, 1) == (void *)1);
    CHECK([(NSArray *)plain count] == 3);
    CFArrayAppendArray(changed, plain, CFRangeMake(0, 3));
    CHECK(CFArrayGetCount(changed) == 3);

    /* No method may send a message to one of the numbers. */
    NSArray *const three = @[ @"a", @"b", @"c" ];
    NSMutableArray *const mutable = (NSMutableArray *)changed;
    CFMutableArrayRef const again = (CFMutableArrayRef)[(NSArray *)plain mutableCopy];

    CHECK([(NSArray *)plain isEqual:(NSArray *)changed]);
    CHECK([(NSArray *)plain isEqualToArray:(NSArray *)changed]);
    CHECK(CFEqual(plain, changed) && CFEqual(changed, plain));
    CHECK(![three isEqual:(NSArray *)plain] && ![three isEqualToArray:(NSArray *)plain]);
    CHECK(![(NSArray *)plain isEqual:three] && ![(NSArray *)plain isEqualToArray:three]);
    CHECK(!CFEqual(plain, three) && !CFEqual(three, plain));
    CHECK(![(NSArray *)plain isEqual:[[three mutableCopy] autorelease]]);
    CHECK(![[[three mutableCopy] autorelease] isEqual:(NSArray *)plain]);
    CHECK(![(NSArray *)plain isEqual:(id) @"x"] && ![(NSArray *)plain isEqual:(id)nil]);
    CHECK([[@[ (NSArray *)plain ] description] length] > 0);
    CHECK([(NSArray *)plain indexOfObject:(id)(uintptr_t)2] == 2);
    CHECK([(NSArray *)plain indexOfObject:(id)(uintptr_t)3
                                  inRange:NSMakeRange(1, 2)] == NSNotFound);
    CHECK(CFArrayGetCount(again) == 3 && CFArrayGetValueAtIndex(again, 2) == (void *)2);
    [(NSMutableArray *)again removeObject:(id)(uintptr_t)1];
    CHECK(CFArrayGetCount(again) == 2 && CFArrayGetValueAtIndex(again, 1) == (void *)2);
    [mutable removeObject:(id)(uintptr_t)2 inRange:NSMakeRange(0, 2)];
    CHECK(CFArrayGetCount(changed) == 3);
    CFRelease(again);
    CFRelease(changed);
    CFRelease(copy);
    CFRelease(plain);
}

struct tally bridge_checks(void)
{
    arrays();
    dictionaries();
    sets();
    data();
    other_values();
    return (struct tally){checks, failures};
}
