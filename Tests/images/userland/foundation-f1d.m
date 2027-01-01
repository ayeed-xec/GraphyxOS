/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Ordered collection differences, NSPurgeableData and NSSimpleCString, as a program uses them. */

#include "foundation.h"

#include <mach/mach.h>
#include <mach/vm_purgable.h>
#include <pthread.h>

static unsigned long long random_state = 0x2545f4914f6cdd1dULL;

static NSUInteger random_below(NSUInteger limit)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return (NSUInteger)((random_state >> 11) % limit);
}

/* Counts the objects of the class that are alive, and raises from -isEqual: and -hash on demand. */
@interface F1DObject : NSObject {
  @public
    int _value;
}
@end

static int live_objects;
static BOOL equality_raises;

@implementation F1DObject

+ (instancetype)objectWithValue:(int)value
{
    F1DObject *const object = [[[self alloc] init] autorelease];

    object->_value = value;
    live_objects++;
    return object;
}

- (void)dealloc
{
    live_objects--;
    [super dealloc];
}

- (BOOL)isEqual:(id)other
{
    if (equality_raises && _value == 7)
        [NSException raise:@"F1DEquality" format:@"no answer"];
    return [other isKindOfClass:[F1DObject class]] && ((F1DObject *)other)->_value == _value;
}

- (NSUInteger)hash
{
    return (NSUInteger)_value;
}

@end

static void difference_fixed(void)
{
    NSArray *const receiver = [NSArray arrayWithObjects:@"a", @"b", @"c", nil];
    NSArray *const other = [NSArray arrayWithObjects:@"b", @"c", nil];
    NSOrderedCollectionDifference *const difference = [receiver differenceFromArray:other];

    CHECK([difference.insertions count] == 1);
    CHECK([difference.removals count] == 0);
    CHECK([difference hasChanges]);
    CHECK([[other arrayByApplyingDifference:difference] isEqualToArray:receiver]);
    NSOrderedCollectionChange *const insertion = [difference.insertions objectAtIndex:0];
    CHECK(insertion.changeType == NSCollectionChangeInsert);
    CHECK(insertion.index == 0);
    CHECK([insertion.object isEqual:@"a"]);
    CHECK(insertion.associatedIndex == NSNotFound);

    NSOrderedCollectionDifference *const inverse = [difference inverseDifference];
    CHECK([[receiver arrayByApplyingDifference:inverse] isEqualToArray:other]);

    NSMutableArray *const mutable = [NSMutableArray arrayWithArray:other];
    [mutable applyDifference:difference];
    CHECK([mutable isEqualToArray:receiver]);
    CHECK(mutable.count == 3);

    NSOrderedCollectionDifference *const moved =
        [receiver differenceFromArray:other
                          withOptions:NSOrderedCollectionDifferenceCalculationInferMoves];
    CHECK([moved.insertions count] == 1);
    CHECK([moved.removals count] == 0);

    NSArray *const rotatedReceiver = [NSArray arrayWithObjects:@"b", @"c", @"a", nil];
    NSArray *const rotatedOther = [NSArray arrayWithObjects:@"a", @"b", @"c", nil];
    NSOrderedCollectionDifference *const rotate =
        [rotatedReceiver differenceFromArray:rotatedOther
                                 withOptions:NSOrderedCollectionDifferenceCalculationInferMoves];
    CHECK([rotate.insertions count] == 1);
    CHECK([rotate.removals count] == 1);
    NSOrderedCollectionChange *const movedIn = [rotate.insertions objectAtIndex:0];
    NSOrderedCollectionChange *const movedOut = [rotate.removals objectAtIndex:0];
    CHECK(movedIn.index == 2);
    CHECK(movedOut.index == 0);
    CHECK(movedIn.associatedIndex == 0);
    CHECK(movedOut.associatedIndex == 2);
    CHECK([[rotatedOther arrayByApplyingDifference:rotate] isEqualToArray:rotatedReceiver]);

    /* measured (R200 duplicate-infer): a value that the arrays hold twice is still a move when
       it is removed once and inserted once. */
    NSArray *const duplicateReceiver = [NSArray arrayWithObjects:@"x", @"y", @"x", nil];
    NSArray *const duplicateOther = [NSArray arrayWithObjects:@"y", @"x", @"x", nil];
    NSOrderedCollectionDifference *const once =
        [duplicateReceiver differenceFromArray:duplicateOther
                                   withOptions:NSOrderedCollectionDifferenceCalculationInferMoves];
    CHECK([once.removals count] == 1 && [once.insertions count] == 1);
    if ([once.removals count] == 1 && [once.insertions count] == 1) {
        NSOrderedCollectionChange *const out = [once.removals objectAtIndex:0];
        NSOrderedCollectionChange *const in = [once.insertions objectAtIndex:0];
        CHECK(out.index == 2 && out.associatedIndex == 0);
        CHECK(in.index == 0 && in.associatedIndex == 2);
    }

    /* A value that is removed twice and inserted twice is no move. */
    NSArray *const twiceReceiver = [NSArray arrayWithObjects:@"a", @"b", @"c", @"x", @"x", nil];
    NSArray *const twiceOther = [NSArray arrayWithObjects:@"x", @"x", @"a", @"b", @"c", nil];
    NSOrderedCollectionDifference *const twice =
        [twiceReceiver differenceFromArray:twiceOther
                               withOptions:NSOrderedCollectionDifferenceCalculationInferMoves];
    CHECK([twice.removals count] == 2 && [twice.insertions count] == 2);
    for (NSOrderedCollectionChange *change in twice)
        CHECK(change.associatedIndex == NSNotFound);

    NSArray *const gap = [NSArray arrayWithObjects:@"p", @"q", nil];
    NSOrderedCollectionDifference *const invalid = [[[NSOrderedCollectionDifference alloc]
        initWithInsertIndexes:[NSIndexSet indexSetWithIndex:5]
              insertedObjects:[NSArray arrayWithObject:@"z"]
                removeIndexes:[NSIndexSet indexSet]
               removedObjects:nil
            additionalChanges:[NSArray array]] autorelease];
    CHECK([gap arrayByApplyingDifference:invalid] == nil);
    CHECK([[gap differenceFromArray:gap] hasChanges] == NO);

    BOOL raised = NO;
    @try {
        (void)[gap differenceFromArray:(NSArray *)nil];
    }
    @catch (NSException *exception) {
        raised = [exception.name isEqual:NSInvalidArgumentException] &&
                 [exception.reason isEqual:@"Cannot diff nil parameter"];
    }
    CHECK(raised);

    NSOrderedSet *const setReceiver = [NSOrderedSet orderedSetWithObjects:@"a", @"b", nil];
    NSOrderedSet *const setOther = [NSOrderedSet orderedSetWithObject:@"b"];
    NSOrderedCollectionDifference *const setDifference =
        [setReceiver differenceFromOrderedSet:setOther];
    CHECK(
        [[setOther orderedSetByApplyingDifference:setDifference] isEqualToOrderedSet:setReceiver]);
}

/* The texts of the probe of R200 (Tests/probes/foundation/difference/main.m), without the
   class names. */
static NSArray *objects_of(const char *text)
{
    NSMutableArray *const objects = [NSMutableArray array];
    const char *start = text;

    for (const char *at = text;; at++) {
        if (*at != ',' && *at != '\0')
            continue;
        if (at > start)
            [objects addObject:[[[NSString alloc] initWithBytes:start
                                                         length:(NSUInteger)(at - start)
                                                       encoding:NSUTF8StringEncoding] autorelease]];
        if (*at == '\0')
            break;
        start = at + 1;
    }
    return objects;
}

static NSString *objects_text(NSArray *objects)
{
    NSMutableString *const text = [NSMutableString string];

    if (objects == nil)
        return @"nil";
    [text appendString:@"{"];
    for (NSUInteger i = 0; i < [objects count]; i++)
        [text appendFormat:@"%s%@", i > 0 ? "," : "", [objects objectAtIndex:i]];
    [text appendString:@"}"];
    return text;
}

static NSString *changes_text(NSArray *changes)
{
    NSMutableString *const text = [NSMutableString string];

    [text appendString:@"{"];
    for (NSUInteger i = 0; i < [changes count]; i++) {
        NSOrderedCollectionChange *const change = [changes objectAtIndex:i];

        [text appendFormat:@"%s%s:%lu:", i > 0 ? "," : "",
                           change.changeType == NSCollectionChangeInsert ? "insert" : "remove",
                           (unsigned long)change.index];
        if (change.associatedIndex == NSNotFound)
            [text appendString:@"NSNotFound:"];
        else
            [text appendFormat:@"%lu:", (unsigned long)change.associatedIndex];
        if (change.object == nil)
            [text appendString:@"nil"];
        else
            [text appendFormat:@"%@", change.object];
    }
    [text appendString:@"}"];
    return text;
}

static BOOL is_text(NSString *text, const char *expected)
{
    return [text isEqual:[NSString stringWithUTF8String:expected]];
}

static NSOrderedCollectionDifference *made(NSIndexSet *inserts, NSArray *inserted,
                                           NSIndexSet *removes, NSArray *removed)
{
    return [[[NSOrderedCollectionDifference alloc] initWithInsertIndexes:inserts
                                                         insertedObjects:inserted
                                                           removeIndexes:removes
                                                          removedObjects:removed] autorelease];
}

static NSString *raised_by(void (^use)(void))
{
    @try {
        use();
    }
    @catch (NSException *exception) {
        return [NSString stringWithFormat:@"%@: %@", exception.name, exception.reason];
    }
    return @"none";
}

/* measured, R200: every `diff` and `set` line that is a value, with the inputs of the probe.
   `from` is the receiver of the difference method and `to` its argument; `direct` is the
   difference applied to `from`, which it does not fit. */
static const struct {
    int set;
    const char *name, *from, *to;
    unsigned options;
    const char *insertions, *removals;
    int has;
    const char *direct;
} measured[] = {
    {0, "equal", "a,b", "a,b", 0, "{}", "{}", 0, "{a,b}"},
    {0, "insert-one", "a,c", "a,b,c", 0, "{}", "{remove:1:NSNotFound:b}", 1, "{a}"},
    {0, "remove-one", "a,b,c", "a,c", 0, "{insert:1:NSNotFound:b}", "{}", 1, "{a,b,b,c}"},
    {0, "empty-to-one", "", "a", 0, "{}", "{remove:0:NSNotFound:a}", 1, "nil"},
    {0, "one-to-empty", "a", "", 0, "{insert:0:NSNotFound:a}", "{}", 1, "{a,a}"},
    {0, "replace", "a,b,c", "a,x,c", 0, "{insert:1:NSNotFound:b}", "{remove:1:NSNotFound:x}", 1,
     "{a,b,c}"},
    {0, "prefix", "a,b,c", "a,b", 0, "{insert:2:NSNotFound:c}", "{}", 1, "{a,b,c,c}"},
    {0, "suffix", "a,b,c", "b,c", 0, "{insert:0:NSNotFound:a}", "{}", 1, "{a,a,b,c}"},
    {0, "reverse", "a,b,c", "c,b,a", 0, "{insert:1:NSNotFound:b,insert:2:NSNotFound:c}",
     "{remove:0:NSNotFound:c,remove:1:NSNotFound:b}", 1, "{c,b,c}"},
    {0, "rotate", "a,b,c,d", "b,c,d,a", 0, "{insert:0:NSNotFound:a}", "{remove:3:NSNotFound:a}", 1,
     "{a,a,b,c}"},
    {0, "rotate-infer", "a,b,c,d", "b,c,d,a", 4, "{insert:0:3:a}", "{remove:3:0:a}", 1,
     "{a,a,b,c}"},
    {0, "reverse-infer", "a,b,c", "c,b,a", 4, "{insert:1:1:b,insert:2:0:c}",
     "{remove:0:2:c,remove:1:1:b}", 1, "{c,b,c}"},
    {0, "replace-infer", "a,b,c", "a,x,c", 4, "{insert:1:NSNotFound:b}", "{remove:1:NSNotFound:x}",
     1, "{a,b,c}"},
    {0, "rotate-long", "a,b,c,d,e", "c,d,e,a,b", 4, "{insert:0:3:a,insert:1:4:b}",
     "{remove:3:0:a,remove:4:1:b}", 1, "{a,b,a,b,c}"},
    {0, "swap-infer", "a,b,c,d,e", "b,a,d,c,e", 4, "{insert:1:0:b,insert:3:2:d}",
     "{remove:0:1:b,remove:2:3:d}", 1, "{b,b,d,d,e}"},
    {0, "swap", "a,b,c,d,e", "b,a,d,c,e", 0, "{insert:1:NSNotFound:b,insert:3:NSNotFound:d}",
     "{remove:0:NSNotFound:b,remove:2:NSNotFound:d}", 1, "{b,b,d,d,e}"},
    {0, "duplicate-insert", "a,b", "a,a,b", 0, "{}", "{remove:1:NSNotFound:a}", 1, "{a}"},
    {0, "duplicate-remove", "a,a,b", "a,b", 0, "{insert:1:NSNotFound:a}", "{}", 1, "{a,a,a,b}"},
    {0, "duplicate-move", "a,b,a,c", "a,c,a,b", 0, "{insert:2:NSNotFound:a,insert:3:NSNotFound:c}",
     "{remove:1:NSNotFound:c,remove:2:NSNotFound:a}", 1, "{a,c,a,c}"},
    {0, "duplicate-rotate", "a,b,a,c", "b,a,c,a", 4, "{insert:0:3:a}", "{remove:3:0:a}", 1,
     "{a,a,b,a}"},
    {0, "duplicate-infer", "a,b,a,c", "a,c,a,b", 4, "{insert:2:2:a,insert:3:1:c}",
     "{remove:1:3:c,remove:2:2:a}", 1, "{a,c,a,c}"},
    {0, "scattered-plain", "a,b,c,d,e", "x,b,d,y,z", 0,
     "{insert:0:NSNotFound:a,insert:2:NSNotFound:c,insert:4:NSNotFound:e}",
     "{remove:0:NSNotFound:x,remove:3:NSNotFound:y,remove:4:NSNotFound:z}", 1, "{a,b,c,c,e}"},
    {0, "scattered-infer", "a,b,c,d,e", "x,b,d,y,z", 4,
     "{insert:0:NSNotFound:a,insert:2:NSNotFound:c,insert:4:NSNotFound:e}",
     "{remove:0:NSNotFound:x,remove:3:NSNotFound:y,remove:4:NSNotFound:z}", 1, "{a,b,c,c,e}"},
    {0, "numbers", "1,2,3,4", "1,4,2,3,5", 0, "{insert:3:NSNotFound:4}",
     "{remove:1:NSNotFound:4,remove:4:NSNotFound:5}", 1, "nil"},
    {0, "numbers-different", "1,2", "3,4", 0, "{insert:0:NSNotFound:1,insert:1:NSNotFound:2}",
     "{remove:0:NSNotFound:3,remove:1:NSNotFound:4}", 1, "{1,2}"},
    {0, "omit-inserted", "a,c", "a,b,c", 1, "{}", "{remove:1:NSNotFound:b}", 1, "{a}"},
    {0, "omit-removed", "a,b,c", "a,c", 2, "{insert:1:NSNotFound:b}", "{}", 1, "{a,b,b,c}"},
    {1, "equal", "a,b", "a,b", 0, "{}", "{}", 0, NULL},
    {1, "insert", "a,c", "a,b,c", 0, "{}", "{remove:1:NSNotFound:b}", 1, NULL},
    {1, "remove", "a,b,c", "a,c", 0, "{insert:1:NSNotFound:b}", "{}", 1, NULL},
    {1, "replace", "a,b,c", "a,x,c", 0, "{insert:1:NSNotFound:b}", "{remove:1:NSNotFound:x}", 1,
     NULL},
    {1, "move", "a,b,c", "c,a,b", 4, "{insert:2:0:c}", "{remove:0:2:c}", 1, NULL},
    {1, "move-plain", "a,b,c", "c,a,b", 0, "{insert:2:NSNotFound:c}", "{remove:0:NSNotFound:c}", 1,
     NULL},
    {1, "swap", "a,b,c,d", "b,a,d,c", 4, "{insert:1:0:b,insert:3:2:d}",
     "{remove:0:1:b,remove:2:3:d}", 1, NULL},
};

static void difference_measured(void)
{
    for (unsigned i = 0; i < sizeof(measured) / sizeof(measured[0]); i++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        NSArray *const from = objects_of(measured[i].from);
        NSArray *const to = objects_of(measured[i].to);
        NSOrderedCollectionDifference *difference;
        BOOL good;

        if (measured[i].set) {
            NSOrderedSet *const source = [NSOrderedSet orderedSetWithArray:from];
            NSOrderedSet *const target = [NSOrderedSet orderedSetWithArray:to];
            NSMutableOrderedSet *const mutable = [NSMutableOrderedSet orderedSetWithArray:to];

            difference = [source differenceFromOrderedSet:target withOptions:measured[i].options];
            [mutable applyDifference:difference];
            good = [[[target orderedSetByApplyingDifference:difference] array] isEqual:from] &&
                   [[mutable array] isEqual:from];
        }
        else {
            NSMutableArray *const mutable = [NSMutableArray arrayWithArray:to];

            difference = [from differenceFromArray:to withOptions:measured[i].options];
            [mutable applyDifference:difference];
            good = [[to arrayByApplyingDifference:difference] isEqual:from] &&
                   [mutable isEqual:from] &&
                   [[from arrayByApplyingDifference:[difference inverseDifference]] isEqual:to] &&
                   is_text(objects_text([from arrayByApplyingDifference:difference]),
                           measured[i].direct);
        }
        good = good && is_text(changes_text(difference.insertions), measured[i].insertions) &&
               is_text(changes_text(difference.removals), measured[i].removals) &&
               [difference hasChanges] == (measured[i].has != 0);
        if (!good)
            printf("measured case %s %s\n", measured[i].set ? "set" : "diff", measured[i].name);
        CHECK(good);
        [pool drain];
    }

    /* measured, R200 `diff case=reverse-omit` (and scattered-omit, omit-both, omit-infer): with
       the objects left out the immutable apply gives nil and the mutable one raises. */
    NSArray *const abc = objects_of("a,b,c");
    NSArray *const cba = objects_of("c,b,a");
    NSOrderedCollectionDifference *const bare = [abc differenceFromArray:cba withOptions:3];
    CHECK([cba arrayByApplyingDifference:bare] == nil);
    NSMutableArray *const target = [NSMutableArray arrayWithArray:cba];
    NSString *const nilRaise = raised_by(^{
      [target applyDifference:bare];
    });
    CHECK([nilRaise hasPrefix:@"NSInvalidArgumentException: "]);
    CHECK([nilRaise hasSuffix:@"insertObject:atIndex:]: object cannot be nil"]);

    /* measured, R200 `omit-apply` */
    NSArray *const ac = objects_of("a,c");
    NSOrderedCollectionDifference *const keptInsert = [abc differenceFromArray:ac withOptions:2];
    CHECK(is_text(changes_text(keptInsert.insertions), "{insert:1:NSNotFound:b}"));
    CHECK(is_text(objects_text([abc arrayByApplyingDifference:keptInsert]), "{a,b,b,c}"));
    NSOrderedCollectionDifference *const keptRemove = [ac differenceFromArray:abc withOptions:1];
    CHECK(is_text(changes_text(keptRemove.removals), "{remove:1:NSNotFound:b}"));
    CHECK(is_text(objects_text([ac arrayByApplyingDifference:keptRemove]), "{a}"));

    /* measured, R200 `shape case=enumerated`, `inverse`, `inverse-of-manual`, `transform` */
    NSOrderedCollectionDifference *const both =
        [objects_of("a,b,c,d") differenceFromArray:objects_of("x,b,c,y")];
    NSMutableArray *const yielded = [NSMutableArray array];
    for (NSOrderedCollectionChange *change in both)
        [yielded addObject:change];
    CHECK(is_text(changes_text(yielded), "{remove:3:NSNotFound:y,remove:0:NSNotFound:x,"
                                         "insert:0:NSNotFound:a,insert:3:NSNotFound:d}"));
    NSOrderedCollectionDifference *const forward = [abc differenceFromArray:objects_of("a,x,c,d")];
    CHECK(is_text(changes_text(forward.insertions), "{insert:1:NSNotFound:b}"));
    CHECK(is_text(changes_text(forward.removals), "{remove:1:NSNotFound:x,remove:3:NSNotFound:d}"));
    CHECK(is_text(changes_text([forward inverseDifference].insertions),
                  "{insert:1:NSNotFound:x,insert:3:NSNotFound:d}"));
    CHECK(is_text(changes_text([forward inverseDifference].removals), "{remove:1:NSNotFound:b}"));
    NSOrderedCollectionDifference *const byHand =
        made([NSIndexSet indexSetWithIndex:0], objects_of("i"), [NSIndexSet indexSetWithIndex:2],
             objects_of("r"));
    CHECK(is_text(changes_text([byHand inverseDifference].insertions), "{insert:2:NSNotFound:r}"));
    CHECK(is_text(changes_text([byHand inverseDifference].removals), "{remove:0:NSNotFound:i}"));
    NSString *const nilChange = raised_by(^{
      (void)[forward differenceByTransformingChangesWithBlock:^(NSOrderedCollectionChange *change) {
        return (NSOrderedCollectionChange *)nil;
      }];
    });
    CHECK([nilChange hasPrefix:@"NSInvalidArgumentException: "]);
    CHECK([nilChange hasSuffix:@"insertObject:atIndex:]: object cannot be nil"]);

    /* measured, R200 `manual` */
    NSOrderedCollectionDifference *const basic =
        made([NSIndexSet indexSetWithIndex:1], objects_of("I"), [NSIndexSet indexSetWithIndex:2],
             objects_of("c"));
    CHECK(is_text(objects_text([abc arrayByApplyingDifference:basic]), "{a,I,b}"));
    NSMutableIndexSet *const inserts = [NSMutableIndexSet indexSet];
    NSMutableIndexSet *const removes = [NSMutableIndexSet indexSet];
    [inserts addIndex:3];
    [inserts addIndex:1];
    [removes addIndex:2];
    [removes addIndex:0];
    NSOrderedCollectionDifference *const unordered =
        made(inserts, objects_of("I1,I3"), removes, objects_of("R0,R2"));
    CHECK(is_text(changes_text(unordered.insertions),
                  "{insert:1:NSNotFound:I1,insert:3:NSNotFound:I3}"));
    CHECK(is_text(changes_text(unordered.removals),
                  "{remove:0:NSNotFound:R0,remove:2:NSNotFound:R2}"));
    CHECK(is_text(objects_text([objects_of("R0,q,R2,r") arrayByApplyingDifference:unordered]),
                  "{q,I1,r,I3}"));
    CHECK([[NSArray array]
              arrayByApplyingDifference:made(inserts, objects_of("first,second"),
                                             [NSIndexSet indexSet], [NSArray array])] == nil);
    NSOrderedCollectionDifference *const noObjects =
        made([NSIndexSet indexSetWithIndex:0], nil, [NSIndexSet indexSetWithIndex:0], nil);
    CHECK(is_text(changes_text(noObjects.insertions), "{insert:0:NSNotFound:nil}"));
    CHECK(is_text(changes_text(noObjects.removals), "{remove:0:NSNotFound:nil}"));
    CHECK([objects_of("a") arrayByApplyingDifference:noObjects] == nil);
    static const char countReason[] = "NSInvalidArgumentException: Count of inserted objects does "
                                      "not match count of inserted indexes";
    CHECK(is_text(raised_by(^{
                    (void)made([NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)],
                               objects_of("one"), [NSIndexSet indexSet], [NSArray array]);
                  }),
                  countReason));
    CHECK(is_text(raised_by(^{
                    (void)made([NSIndexSet indexSetWithIndex:0], objects_of("one,two"),
                               [NSIndexSet indexSet], [NSArray array]);
                  }),
                  countReason));
    NSOrderedCollectionChange *const extra =
        [NSOrderedCollectionChange changeWithObject:@"E" type:NSCollectionChangeInsert index:2];
    NSOrderedCollectionChange *const extraRemove =
        [NSOrderedCollectionChange changeWithObject:@"c" type:NSCollectionChangeRemove index:2];
    NSOrderedCollectionDifference *const additional = [[[NSOrderedCollectionDifference alloc]
        initWithInsertIndexes:[NSIndexSet indexSetWithIndex:0]
              insertedObjects:objects_of("I")
                removeIndexes:[NSIndexSet indexSetWithIndex:0]
               removedObjects:objects_of("a")
            additionalChanges:[NSArray arrayWithObjects:extra, extraRemove, nil]] autorelease];
    CHECK(is_text(changes_text(additional.insertions),
                  "{insert:0:NSNotFound:I,insert:2:NSNotFound:E}"));
    CHECK(is_text(changes_text(additional.removals),
                  "{remove:0:NSNotFound:a,remove:2:NSNotFound:c}"));
    NSOrderedCollectionDifference *const fromChanges = [[[NSOrderedCollectionDifference alloc]
        initWithChanges:[NSArray arrayWithObjects:[NSOrderedCollectionChange
                                                      changeWithObject:@"b"
                                                                  type:NSCollectionChangeRemove
                                                                 index:1],
                                                  [NSOrderedCollectionChange
                                                      changeWithObject:@"x"
                                                                  type:NSCollectionChangeInsert
                                                                 index:1],
                                                  nil]] autorelease];
    CHECK(is_text(objects_text([abc arrayByApplyingDifference:fromChanges]), "{a,x,c}"));
    CHECK([made([NSIndexSet indexSet], [NSArray array], [NSIndexSet indexSet], [NSArray array])
              hasChanges] == NO);

    /* measured, R200 `apply` */
    NSArray *const ab = objects_of("a,b");
    static const char removedReason[] = "NSInvalidArgumentException: Count of removed objects "
                                        "does not match count of removed indexes";
    /* remove-past-end, mutable-remove-past-end, set difference-past-end: the probe gave no
       object for its one index, so the initializer raises. */
    CHECK(is_text(raised_by(^{
                    (void)made([NSIndexSet indexSet], [NSArray array],
                               [NSIndexSet indexSetWithIndex:5], [NSArray array]);
                  }),
                  removedReason));
    NSOrderedCollectionDifference *const wrongObject = made(
        [NSIndexSet indexSet], [NSArray array], [NSIndexSet indexSetWithIndex:1], objects_of("x"));
    CHECK(is_text(objects_text([ab arrayByApplyingDifference:wrongObject]), "{a}"));
    NSMutableArray *const mutableAB = [NSMutableArray arrayWithArray:ab];
    [mutableAB applyDifference:wrongObject];
    CHECK(is_text(objects_text(mutableAB), "{a}"));
    CHECK([ab arrayByApplyingDifference:made([NSIndexSet indexSetWithIndex:5], objects_of("x"),
                                             [NSIndexSet indexSet], [NSArray array])] == nil);
    CHECK(is_text(
        objects_text(
            [ab arrayByApplyingDifference:made([NSIndexSet indexSetWithIndex:2], objects_of("x"),
                                               [NSIndexSet indexSet], [NSArray array])]),
        "{a,b,x}"));
    CHECK([ab arrayByApplyingDifference:made([NSIndexSet indexSetWithIndex:1], nil,
                                             [NSIndexSet indexSet], [NSArray array])] == nil);
    NSMutableArray *const order = [NSMutableArray arrayWithArray:abc];
    [order applyDifference:made([NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)],
                                objects_of("I0,I1"),
                                [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)], ab)];
    CHECK(is_text(objects_text(order), "{I0,I1,c}"));
    NSMutableArray *const afterFailure = [NSMutableArray arrayWithArray:abc];
    CHECK(is_text(raised_by(^{
                    [afterFailure
                        applyDifference:made([NSIndexSet indexSetWithIndex:1], objects_of("I"),
                                             [NSIndexSet indexSetWithIndex:2],
                                             objects_of("wrong"))];
                  }),
                  "none"));
    CHECK(is_text(objects_text(afterFailure), "{a,I,b}"));
    NSMutableArray *const wrongOrder = [NSMutableArray arrayWithObject:@"a"];
    [wrongOrder
        applyDifference:
            [[[NSOrderedCollectionDifference alloc]
                initWithChanges:[NSArray
                                    arrayWithObjects:[NSOrderedCollectionChange
                                                         changeWithObject:@"L"
                                                                     type:NSCollectionChangeInsert
                                                                    index:1],
                                                     [NSOrderedCollectionChange
                                                         changeWithObject:@"E"
                                                                     type:NSCollectionChangeInsert
                                                                    index:0],
                                                     nil]] autorelease]];
    CHECK(is_text(objects_text(wrongOrder), "{E,L,a}"));

    /* measured, R200 `set case=apply-invalid`, `nil-other` */
    NSOrderedSet *const xa = [NSOrderedSet orderedSetWithArray:objects_of("x,a")];
    CHECK(is_text(
        objects_text([[xa
            orderedSetByApplyingDifference:made([NSIndexSet indexSetWithIndex:1], objects_of("x"),
                                                [NSIndexSet indexSet], [NSArray array])] array]),
        "{x,a}"));
    CHECK(is_text(raised_by(^{
                    (void)[xa differenceFromOrderedSet:(NSOrderedSet *)nil withOptions:0];
                  }),
                  "NSInvalidArgumentException: Cannot diff nil parameter"));
}

/* Several removals: their indexes are all indexes of the array before any of them is applied. */
static void difference_applies(void)
{
    NSArray *const one = [NSArray arrayWithObject:@"a"];
    NSArray *const three = [NSArray arrayWithObjects:@"a", @"b", @"c", nil];
    NSOrderedCollectionDifference *const tail = [one differenceFromArray:three];

    CHECK([tail.removals count] == 2);
    CHECK([[three arrayByApplyingDifference:tail] isEqualToArray:one]);

    NSArray *const five = [NSArray arrayWithObjects:@"a", @"b", @"c", @"d", @"e", nil];
    NSArray *const middle = [NSArray arrayWithObjects:@"b", @"c", nil];
    NSOrderedCollectionDifference *const scattered = [middle differenceFromArray:five];
    CHECK([scattered.removals count] == 3);
    CHECK([[scattered.removals objectAtIndex:0] index] == 0);
    CHECK([[scattered.removals objectAtIndex:1] index] == 3);
    CHECK([[scattered.removals objectAtIndex:2] index] == 4);
    CHECK([[five arrayByApplyingDifference:scattered] isEqualToArray:middle]);
    CHECK([[middle arrayByApplyingDifference:[scattered inverseDifference]] isEqualToArray:five]);

    /* Enumeration: removals from the highest index down, then insertions from the lowest up
       (measured, R200). */
    NSArray *const swapped = [NSArray arrayWithObjects:@"x", @"b", @"c", @"y", nil];
    NSOrderedCollectionDifference *const both = [swapped differenceFromArray:five];
    NSUInteger position = 0, lastRemoval = NSNotFound, lastInsertion = NSNotFound;
    BOOL ordered = YES, insertionSeen = NO;
    for (NSOrderedCollectionChange *change in both) {
        if (change.changeType == NSCollectionChangeRemove) {
            ordered = ordered && !insertionSeen &&
                      (lastRemoval == NSNotFound || change.index < lastRemoval);
            lastRemoval = change.index;
        }
        else {
            ordered = ordered && (!insertionSeen || change.index > lastInsertion);
            lastInsertion = change.index;
            insertionSeen = YES;
        }
        position++;
    }
    CHECK(ordered);
    CHECK(position == [both.removals count] + [both.insertions count]);
    CHECK([both.removals count] == 3 && [both.insertions count] == 2);

    /* An ordered set in which a member moves in front of a new one. */
    NSOrderedSet *const setOther = [NSOrderedSet orderedSetWithObjects:@"c", @"a", nil];
    NSOrderedSet *const setReceiver = [NSOrderedSet orderedSetWithObjects:@"a", @"c", @"d", nil];
    NSOrderedCollectionDifference *const setMove = [setReceiver differenceFromOrderedSet:setOther];
    CHECK([[setOther orderedSetByApplyingDifference:setMove] isEqualToOrderedSet:setReceiver]);
    NSMutableOrderedSet *const mutableSet = [NSMutableOrderedSet orderedSetWithOrderedSet:setOther];
    [mutableSet applyDifference:setMove];
    CHECK([mutableSet isEqualToOrderedSet:setReceiver]);

    /* Random pairs: the difference of A from B applied to B gives A, and its inverse applied
       to A gives B, with and without moves. */
    NSMutableArray *const pool = [NSMutableArray array];
    for (int i = 0; i < 12; i++)
        [pool addObject:[NSString stringWithFormat:@"value-%d", i]];
    NSUInteger arrayFailures = 0, setFailures = 0;
    for (int round = 0; round < 400; round++) {
        NSUInteger const alphabet = round % 3 == 0 ? 3 : 12;
        NSMutableArray *const a = [NSMutableArray array];
        NSMutableArray *const b = [NSMutableArray array];
        NSMutableOrderedSet *const setA = [NSMutableOrderedSet orderedSet];
        NSMutableOrderedSet *const setB = [NSMutableOrderedSet orderedSet];
        NSOrderedCollectionDifferenceCalculationOptions const options =
            round % 2 == 0 ? 0 : NSOrderedCollectionDifferenceCalculationInferMoves;

        for (NSUInteger i = random_below(10); i > 0; i--) {
            [a addObject:[pool objectAtIndex:random_below(alphabet)]];
            [setA addObject:[pool objectAtIndex:random_below(12)]];
        }
        for (NSUInteger i = random_below(10); i > 0; i--) {
            [b addObject:[pool objectAtIndex:random_below(alphabet)]];
            [setB addObject:[pool objectAtIndex:random_below(12)]];
        }
        NSOrderedCollectionDifference *const d = [a differenceFromArray:b withOptions:options];
        NSMutableArray *const applied = [NSMutableArray arrayWithArray:b];
        [applied applyDifference:d];
        if (![[b arrayByApplyingDifference:d] isEqual:a] || ![applied isEqual:a] ||
            ![[a arrayByApplyingDifference:[d inverseDifference]] isEqual:b])
            arrayFailures++;

        NSOrderedCollectionDifference *const setD = [setA differenceFromOrderedSet:setB
                                                                       withOptions:options];
        NSMutableOrderedSet *const appliedSet = [NSMutableOrderedSet orderedSetWithOrderedSet:setB];
        [appliedSet applyDifference:setD];
        if (![[setB orderedSetByApplyingDifference:setD] isEqual:setA] ||
            ![appliedSet isEqual:setA] ||
            ![[setA orderedSetByApplyingDifference:[setD inverseDifference]] isEqual:setB])
            setFailures++;
    }
    CHECK(arrayFailures == 0);
    CHECK(setFailures == 0);
}

static void difference_objects(void)
{
    NSArray *const receiver = [NSArray arrayWithObjects:@"A", @"b", @"c", nil];
    NSArray *const other = [NSArray arrayWithObjects:@"a", @"b", @"d", nil];

    /* The block decides what is equal: here the case of a letter is ignored. */
    NSOrderedCollectionDifference *const folded =
        [receiver differenceFromArray:other
                          withOptions:0
                 usingEquivalenceTest:^BOOL(id left, id right) {
                   return ([(NSString *)left characterAtIndex:0] | 0x20) ==
                          ([(NSString *)right characterAtIndex:0] | 0x20);
                 }];
    CHECK([folded.removals count] == 1 && [folded.insertions count] == 1);
    CHECK([[folded.removals objectAtIndex:0] index] == 2);
    CHECK([[[folded.insertions objectAtIndex:0] object] isEqual:@"c"]);

    NSOrderedCollectionDifference *const bare =
        [receiver differenceFromArray:other
                          withOptions:NSOrderedCollectionDifferenceCalculationOmitInsertedObjects |
                                      NSOrderedCollectionDifferenceCalculationOmitRemovedObjects];
    CHECK([bare.removals count] == 2 && [bare.insertions count] == 2);
    for (NSOrderedCollectionChange *change in bare)
        CHECK(change.object == nil);

    NSOrderedCollectionDifference *const plain = [receiver differenceFromArray:other];
    NSOrderedCollectionDifference *const again = [receiver differenceFromArray:other];
    CHECK([plain isEqual:again] && [plain hash] == [again hash]);
    CHECK(![plain isEqual:bare]);
    CHECK([[[[NSOrderedCollectionDifference alloc] initWithChanges:[NSArray array]] autorelease]
              hasChanges] == NO);

    NSOrderedCollectionChange *const first =
        [NSOrderedCollectionChange changeWithObject:@"o"
                                               type:NSCollectionChangeRemove
                                              index:4
                                    associatedIndex:9];
    NSOrderedCollectionChange *const second =
        [NSOrderedCollectionChange changeWithObject:@"o"
                                               type:NSCollectionChangeRemove
                                              index:4
                                    associatedIndex:9];
    CHECK([first isEqual:second] && [first hash] == [second hash]);
    CHECK(![first isEqual:[NSOrderedCollectionChange changeWithObject:@"o"
                                                                 type:NSCollectionChangeInsert
                                                                index:4]]);
    CHECK(first.associatedIndex == 9 && first.changeType == NSCollectionChangeRemove);

    /* Every change goes through the block once; here the objects are dropped. */
    NSOrderedCollectionDifference *const transformed =
        [plain differenceByTransformingChangesWithBlock:^(NSOrderedCollectionChange *change) {
          return [NSOrderedCollectionChange changeWithObject:nil
                                                        type:change.changeType
                                                       index:change.index];
        }];
    CHECK([transformed isEqual:bare]);

    BOOL raised = NO;
    @try {
        (void)[[NSOrderedCollectionDifference alloc]
            initWithInsertIndexes:[NSIndexSet indexSetWithIndex:0]
                  insertedObjects:[NSArray array]
                    removeIndexes:[NSIndexSet indexSet]
                   removedObjects:nil];
    }
    @catch (NSException *exception) {
        /* measured (R200) */
        raised = [exception.reason
            isEqual:@"Count of inserted objects does not match count of inserted indexes"];
    }
    CHECK(raised);

    raised = NO;
    @try {
        (void)[[NSOrderedCollectionDifference alloc]
            initWithChanges:[NSArray arrayWithObject:@"not a change"]];
    }
    @catch (NSException *exception) {
        raised = [exception.name isEqual:NSInvalidArgumentException];
    }
    CHECK(raised);

    /* A deliberate difference: macOS crashes on a nil test (R200 equivalence nil-block). */
    raised = NO;
    @try {
        BOOL (^const none)(id, id) = nil;
        (void)[receiver differenceFromArray:other withOptions:0 usingEquivalenceTest:none];
    }
    @catch (NSException *exception) {
        raised = [exception.name isEqual:NSInvalidArgumentException];
    }
    CHECK(raised);

    raised = NO;
    @try {
        (void)[receiver differenceFromArray:other
                                withOptions:NSOrderedCollectionDifferenceCalculationInferMoves
                       usingEquivalenceTest:^BOOL(id left, id right) {
                         return left == right;
                       }];
    }
    @catch (NSException *exception) {
        raised = [exception.reason isEqual:@"Inferring moves is not supported when using a custom "
                                           @"equivalence test"];
    }
    CHECK(raised);
}

/* What a difference holds goes away with it, and an exception of -isEqual: or of the block
   comes out of the difference method as it was raised. */
static void difference_memory(void)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    NSOrderedCollectionDifference *direct = [[NSOrderedCollectionDifference alloc]
        initWithInsertIndexes:[NSIndexSet indexSetWithIndex:0]
              insertedObjects:[NSArray arrayWithObject:[F1DObject objectWithValue:1]]
                removeIndexes:[NSIndexSet indexSetWithIndex:1]
               removedObjects:[NSArray arrayWithObject:[F1DObject objectWithValue:2]]];
    CHECK([direct.removals count] == 1 && [direct.insertions count] == 1);
    CHECK(live_objects == 2);
    [direct release];
    [pool drain];
    CHECK(live_objects == 0);

    pool = [[NSAutoreleasePool alloc] init];
    NSMutableArray *const other = [NSMutableArray array];
    NSMutableArray *const receiver = [NSMutableArray array];
    for (int i = 0; i < 40; i++) {
        [other addObject:[F1DObject objectWithValue:i % 10]];
        [receiver addObject:[F1DObject objectWithValue:(i * 7) % 10]];
    }
    NSOrderedCollectionDifference *const whole = [receiver differenceFromArray:other];
    CHECK([[other arrayByApplyingDifference:whole] isEqualToArray:receiver]);

    NSString *name = nil;
    equality_raises = YES;
    @try {
        (void)[receiver differenceFromArray:other];
    }
    @catch (NSException *exception) {
        name = exception.name;
    }
    equality_raises = NO;
    CHECK([name isEqual:@"F1DEquality"]);

    name = nil;
    __block int calls = 0;
    @try {
        (void)[receiver differenceFromArray:other
                                withOptions:0
                       usingEquivalenceTest:^BOOL(id left, id right) {
                         if (++calls == 10)
                             [NSException raise:@"F1DBlock" format:@"no answer"];
                         return [left isEqual:right];
                       }];
    }
    @catch (NSException *exception) {
        name = exception.name;
    }
    CHECK([name isEqual:@"F1DBlock"]);
    CHECK(calls == 10);
    [pool drain];
    CHECK(live_objects == 0);
}

static int region_state(const void *bytes)
{
    int state = -1;

    if (vm_purgable_control(mach_task_self(), (vm_address_t)bytes, VM_PURGABLE_GET_STATE, &state) !=
        KERN_SUCCESS)
        return -1;
    return state & VM_PURGABLE_STATE_MASK;
}

static BOOL raises_generic(void (^use)(void))
{
    @try {
        use();
    }
    @catch (NSException *exception) {
        return [exception.name isEqual:NSGenericException];
    }
    return NO;
}

/* documented (NSPurgeableData, NSDiscardableContent): a new object is accessed once; the bytes
   may go when the count is zero; an access after that is refused. */
static void purgeable(void)
{
    NSPurgeableData *const data = [[NSPurgeableData alloc] initWithLength:4];
    CHECK([data conformsToProtocol:@protocol(NSDiscardableContent)]);
    CHECK([data isKindOfClass:[NSMutableData class]]);
    CHECK([data length] == 4);
    CHECK([data isContentDiscarded] == NO);
    CHECK([data beginContentAccess] == YES);
    [data discardContentIfPossible];
    CHECK([data isContentDiscarded] == NO);
    CHECK([data length] == 4);
    memcpy([data mutableBytes], "wxyz", 4);
    const void *const region = [data bytes];
    /* The bytes are a purgeable region, nonvolatile while they are accessed. */
    CHECK(region_state(region) == VM_PURGABLE_NONVOLATILE);
    [data endContentAccess];
    CHECK(region_state(region) == VM_PURGABLE_NONVOLATILE);
    [data endContentAccess];
    CHECK(region_state(region) == VM_PURGABLE_VOLATILE);
    CHECK([data isContentDiscarded] == NO);
    CHECK(raises_generic(^{
      (void)[data length];
    }));
    CHECK(raises_generic(^{
      (void)[data bytes];
    }));
    CHECK(raises_generic(^{
      [data setLength:8];
    }));
    CHECK(raises_generic(^{
      [data endContentAccess];
    }));

    /* Nothing took the pages: the access is given again and the bytes are there. */
    CHECK([data beginContentAccess] == YES);
    CHECK(region_state([data bytes]) == VM_PURGABLE_NONVOLATILE);
    CHECK([data length] == 4 && memcmp([data bytes], "wxyz", 4) == 0);
    [data endContentAccess];

    /* With no access the content is discarded on request, and for good. */
    [data discardContentIfPossible];
    CHECK([data isContentDiscarded] == YES);
    CHECK([data beginContentAccess] == NO);
    CHECK([data isContentDiscarded] == YES);
    CHECK(raises_generic(^{
      (void)[data length];
    }));
    CHECK([data autoContentAccessingProxy] == nil);
    [data release];

    /* What the kernel does under memory pressure, done by hand: the volatile region is emptied.
       The object learns it from the kernel, at the next question or the next access. */
    for (int asked = 0; asked < 2; asked++) {
        NSPurgeableData *const emptied = [[NSPurgeableData alloc] initWithLength:20000];
        const void *const bytes = [emptied bytes];
        int state = VM_PURGABLE_EMPTY;

        memset([emptied mutableBytes], 0x5a, 20000);
        [emptied endContentAccess];
        CHECK(vm_purgable_control(mach_task_self(), (vm_address_t)bytes, VM_PURGABLE_SET_STATE,
                                  &state) == KERN_SUCCESS);
        if (asked)
            CHECK([emptied isContentDiscarded] == YES);
        CHECK([emptied beginContentAccess] == NO);
        CHECK([emptied isContentDiscarded] == YES);
        [emptied release];
    }

    /* The kernel's own purge of everything volatile. */
    NSPurgeableData *const large = [[NSPurgeableData alloc] initWithLength:1024 * 1024];
    int all = 0;
    memset([large mutableBytes], 0x33, 1024 * 1024);
    [large endContentAccess];
    CHECK(vm_purgable_control(mach_task_self(), 0, VM_PURGABLE_PURGE_ALL, &all) == KERN_SUCCESS);
    CHECK([large beginContentAccess] == NO);
    CHECK([large isContentDiscarded] == YES);
    [large release];

    /* Growing moves the bytes to a larger region; what is cut off comes back as zeros. */
    NSPurgeableData *const growing = [[NSPurgeableData alloc] initWithCapacity:3];
    CHECK([growing length] == 0);
    for (int i = 0; i < 3000; i++)
        [growing appendBytes:"0123456789abcdef" length:16];
    CHECK([growing length] == 48000);
    BOOL intact = YES;
    for (int i = 0; i < 3000; i++)
        intact =
            intact && memcmp((const char *)[growing bytes] + i * 16, "0123456789abcdef", 16) == 0;
    CHECK(intact);
    [growing setLength:5];
    [growing setLength:40];
    CHECK(memcmp([growing bytes], "01234", 5) == 0);
    BOOL zeros = YES;
    for (int i = 5; i < 40; i++)
        zeros = zeros && ((const char *)[growing bytes])[i] == 0;
    CHECK(zeros);
    [growing replaceBytesInRange:NSMakeRange(1, 2) withBytes:"XYZW" length:4];
    CHECK([growing length] == 42 && memcmp([growing bytes], "0XYZW34", 7) == 0);

    /* A length that no object can have is refused with nothing written. */
    BOOL raised = NO;
    @try {
        [growing appendBytes:"x" length:NSUIntegerMax];
    }
    @catch (NSException *exception) {
        raised = YES;
    }
    CHECK(raised);
    raised = NO;
    @try {
        [growing replaceBytesInRange:NSMakeRange(0, 0) withBytes:"x" length:NSUIntegerMax - 3];
    }
    @catch (NSException *exception) {
        raised = YES;
    }
    CHECK(raised);
    CHECK([growing length] == 42 && memcmp([growing bytes], "0XYZW34", 7) == 0);

    NSData *const copy = [[growing copy] autorelease];
    NSMutableData *const mutableCopy = [[growing mutableCopy] autorelease];
    CHECK([copy isEqualToData:growing] && [mutableCopy isEqualToData:growing]);
    CHECK(![copy isKindOfClass:[NSPurgeableData class]]);
    [growing release];
}

/* measured (R201, the `counts`, `discard`, `mutate`, `proxy` and `big` lines), in the order of
   the probe. A new object holds one access that the probe never gives back, so every line was
   taken with the count at one or more: nothing is discarded and everything can be used. */
static void purgeable_measured(void)
{
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

    /* counts sequence */
    NSPurgeableData *data = [[[NSPurgeableData alloc] initWithLength:4] autorelease];
    CHECK([data isContentDiscarded] == NO && [data length] == 4);
    CHECK([data beginContentAccess] == YES);
    CHECK([data beginContentAccess] == YES);
    [data discardContentIfPossible];
    CHECK([data isContentDiscarded] == NO && [data length] == 4);
    [data endContentAccess];
    CHECK([data isContentDiscarded] == NO && [data length] == 4);
    [data endContentAccess];
    CHECK([data isContentDiscarded] == NO && [data length] == 4);
    [data discardContentIfPossible];
    CHECK([data isContentDiscarded] == NO && [data length] == 4);
    [data discardContentIfPossible];
    CHECK([data isContentDiscarded] == NO && [data length] == 4);
    CHECK([data beginContentAccess] == YES);
    CHECK([data isContentDiscarded] == NO);
    [data discardContentIfPossible];
    CHECK([data isContentDiscarded] == NO && [data length] == 4);
    [data endContentAccess];
    CHECK([data isContentDiscarded] == NO && [data length] == 4);

    /* discard fresh */
    data = [[[NSPurgeableData alloc] initWithLength:4] autorelease];
    [data discardContentIfPossible];
    CHECK([data isContentDiscarded] == NO && [data length] == 4 && [data bytes] != NULL);
    CHECK([[[data copy] autorelease] length] == 4);
    CHECK([[[data mutableCopy] autorelease] length] == 4);
    CHECK([data beginContentAccess] == YES && [data isContentDiscarded] == NO);
    CHECK(memcmp([data bytes], "\0\0\0\0", 4) == 0);
    [data appendBytes:"xyz" length:3];
    CHECK([data length] == 7 && memcmp([data bytes], "\0\0\0\0xyz", 7) == 0);
    [data endContentAccess];
    CHECK([data isContentDiscarded] == NO && [data length] == 7);

    /* mutate */
    data = [[[NSPurgeableData alloc] initWithLength:4] autorelease];
    [data beginContentAccess];
    ((unsigned char *)[data mutableBytes])[0] = 'A';
    [data setLength:8];
    ((unsigned char *)[data mutableBytes])[4] = 'B';
    CHECK([data length] == 8 && memcmp([data bytes], "A\0\0\0B\0\0\0", 8) == 0);
    [data endContentAccess];
    CHECK([data length] == 8 && [data isContentDiscarded] == NO);
    CHECK(memcmp([data bytes], "A\0\0\0B\0\0\0", 8) == 0);
    data = [[[NSPurgeableData alloc] initWithLength:3] autorelease];
    [data replaceBytesInRange:NSMakeRange(1, 1) withBytes:"ZZ"];
    CHECK([data length] == 3 && memcmp([data bytes], "\0Z\0", 3) == 0);
    CHECK([data isContentDiscarded] == NO);

    /* proxy */
    data = [[[NSPurgeableData alloc] initWithLength:2] autorelease];
    id const proxy = [data autoContentAccessingProxy];
    CHECK([proxy isProxy] && [proxy isKindOfClass:[NSData class]]);
    CHECK([proxy length] == 2);
    [data discardContentIfPossible];
    CHECK([data length] == 2);
    [proxy beginContentAccess];
    CHECK([data length] == 2 && [data isContentDiscarded] == NO);
    [proxy endContentAccess];
    CHECK([data length] == 2);
    NSMutableData *const plain = [NSMutableData dataWithLength:2];
    CHECK([plain autoContentAccessingProxy] == nil);

    /* big */
    static const NSUInteger sizes[] = {4096, 16384, 65536, 1048576};
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        data = [[[NSPurgeableData alloc] initWithLength:sizes[i]] autorelease];
        memset([data mutableBytes], 0x5a, sizes[i]);
        [data discardContentIfPossible];
        CHECK([data isContentDiscarded] == NO && [data length] == sizes[i]);
        [data beginContentAccess];
        const unsigned char *const bytes = [data bytes];
        CHECK(bytes[0] == 0x5a && bytes[sizes[i] - 1] == 0x5a);
        [data endContentAccess];
    }
    [pool drain];
}

static void content_proxy(void)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    NSPurgeableData *const plain = [[NSPurgeableData alloc] initWithBytes:"abc" length:3];
    CHECK([plain length] == 3);
    CHECK(memcmp([plain bytes], "abc", 3) == 0);
    id const proxy = [plain autoContentAccessingProxy];
    CHECK(proxy != nil);
    /* measured (R201): isProxy=1 isKind=1 */
    CHECK([proxy isProxy]);
    CHECK([proxy isKindOfClass:[NSData class]]);
    CHECK(object_getClass(proxy) == objc_getClass("NSAutoContentAccessingProxy"));
    CHECK([proxy length] == 3);
    CHECK([proxy respondsToSelector:@selector(rangeOfData:options:range:)]);
    CHECK([proxy respondsToSelector:@selector(getBytes:range:)]);
    CHECK([proxy conformsToProtocol:@protocol(NSDiscardableContent)]);
    CHECK([[proxy base64EncodedStringWithOptions:0] isEqual:@"YWJj"]);
    CHECK([proxy performSelector:@selector(self)] == proxy);

    /* The proxy holds an access of its own: the first one can end and the bytes stay. */
    [plain endContentAccess];
    CHECK([proxy length] == 3);
    [plain discardContentIfPossible];
    CHECK([plain isContentDiscarded] == NO);
    char got[3] = {0, 0, 0};
    [proxy getBytes:got length:3];
    CHECK(memcmp(got, "abc", 3) == 0);
    [pool drain];
    /* With the proxy gone no access is left. */
    CHECK(raises_generic(^{
      (void)[plain length];
    }));
    [plain release];

    /* measured (R201 plain class=(nil)) */
    CHECK([[[[NSObject alloc] init] autorelease] autoContentAccessingProxy] == nil);
}

enum { THREADS = 4, TURNS = 3000 };

static void *access_in_turns(void *argument)
{
    NSPurgeableData *const data = argument;
    intptr_t wrong = 0;

    for (int turn = 0; turn < TURNS; turn++) {
        if (![data beginContentAccess])
            break;
        if ([data length] != 64 || ((const char *)[data bytes])[turn % 64] != 'k')
            wrong++;
        [data endContentAccess];
    }
    return (void *)wrong;
}

/* Several threads take and give back accesses while this one asks for a discard: a discard
   happens only between accesses, and nobody reads bytes that are gone. */
static void purgeable_threads(void)
{
    NSPurgeableData *const data = [[NSPurgeableData alloc] initWithLength:64];
    pthread_t threads[THREADS];
    intptr_t wrong = 0;
    int started = 0;

    memset([data mutableBytes], 'k', 64);
    for (int i = 0; i < THREADS; i++) {
        if (pthread_create(&threads[i], NULL, access_in_turns, data) == 0)
            started++;
    }
    CHECK(started == THREADS);
    /* While this thread holds the first access nothing can be discarded. */
    for (int turn = 0; turn < TURNS; turn++) {
        [data discardContentIfPossible];
        if ([data isContentDiscarded])
            wrong++;
    }
    [data endContentAccess];
    for (int turn = 0; turn < TURNS; turn++)
        [data discardContentIfPossible];
    for (int i = 0; i < started; i++) {
        void *result = NULL;

        pthread_join(threads[i], &result);
        wrong += (intptr_t)result;
    }
    CHECK(wrong == 0);
    /* Every access was given back, so the discard goes through now if it did not before. */
    [data discardContentIfPossible];
    CHECK([data isContentDiscarded] == YES);
    CHECK([data beginContentAccess] == NO);
    [data release];
}

/* The layout of a string the compiler writes for -fconstant-string-class=NSConstantString is
   public (NSString.h), and is the only way an instance of these two classes comes about. */
static void simple_string(void)
{
    static struct {
        Class isa;
        char *bytes;
        int numBytes;
        int unused;
    } constant = {Nil, "hello", 5, 0};
    NSString *const string = (NSString *)(void *)&constant;
    unichar characters[3] = {0, 0, 0};

    constant.isa = [NSConstantString class];
    CHECK([NSConstantString superclass] == [NSSimpleCString class]);
    CHECK([NSSimpleCString superclass] == [NSString class]);
    CHECK([string length] == 5);
    CHECK([string characterAtIndex:1] == 'e');
    [string getCharacters:characters range:NSMakeRange(2, 3)];
    CHECK(characters[0] == 'l' && characters[1] == 'l' && characters[2] == 'o');
    CHECK([string isEqual:@"hello"]);
    CHECK([@"hello" isEqualToString:string]);
    CHECK([string hash] == [@"hello" hash]);
    CHECK([string retain] == string);
    [string release];
    [string release];
    CHECK([string length] == 5);
    CHECK([string copy] == string);

    BOOL raised = NO;
    @try {
        [string characterAtIndex:5];
    }
    @catch (NSException *exception) {
        raised = [exception.name isEqual:NSRangeException];
    }
    CHECK(raised);
}

struct tally f1d_checks(void)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    difference_fixed();
    difference_measured();
    difference_applies();
    difference_objects();
    difference_memory();
    purgeable();
    purgeable_measured();
    content_proxy();
    purgeable_threads();
    simple_string();
    [pool drain];
    return (struct tally){checks, failures};
}
