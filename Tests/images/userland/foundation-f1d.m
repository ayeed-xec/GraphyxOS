/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Ordered collection differences, NSPurgeableData and NSSimpleCString, as a program uses them. */

#include "foundation.h"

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

    NSArray *const duplicateReceiver = [NSArray arrayWithObjects:@"x", @"y", @"x", nil];
    NSArray *const duplicateOther = [NSArray arrayWithObjects:@"y", @"x", @"x", nil];
    NSOrderedCollectionDifference *const ambiguous =
        [duplicateReceiver differenceFromArray:duplicateOther
                                   withOptions:NSOrderedCollectionDifferenceCalculationInferMoves];
    for (NSOrderedCollectionChange *change in ambiguous.insertions)
        CHECK(change.associatedIndex == NSNotFound);
    for (NSOrderedCollectionChange *change in ambiguous.removals)
        CHECK(change.associatedIndex == NSNotFound);

    NSArray *const gap = [NSArray arrayWithObjects:@"p", @"q", nil];
    NSOrderedCollectionDifference *const invalid = [[[NSOrderedCollectionDifference alloc]
        initWithInsertIndexes:[NSIndexSet indexSetWithIndex:5]
              insertedObjects:[NSArray arrayWithObject:@"z"]
                removeIndexes:[NSIndexSet indexSet]
               removedObjects:nil
            additionalChanges:(NSArray *)nil] autorelease];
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
    [data endContentAccess];
    [data endContentAccess];
    [data discardContentIfPossible];
    CHECK([data isContentDiscarded] == YES);
    CHECK([data beginContentAccess] == YES);
    CHECK([data isContentDiscarded] == NO);
    CHECK([data length] == 0);
    [data setLength:8];
    CHECK([data length] == 8);
    CHECK([data mutableBytes] != NULL);
    [data endContentAccess];

    BOOL raised = NO;
    @try {
        [data endContentAccess];
    }
    @catch (NSException *exception) {
        raised = [exception.name isEqual:NSGenericException];
    }
    CHECK(raised);

    NSPurgeableData *const plain = [NSPurgeableData dataWithBytes:"abc" length:3];
    CHECK([plain length] == 3);
    CHECK(memcmp([plain bytes], "abc", 3) == 0);
    id const proxy = [plain autoContentAccessingProxy];
    CHECK(proxy != nil);
    CHECK([proxy length] == 3);
    CHECK([proxy isKindOfClass:[NSData class]] == NO);
    [plain release];
    [data release];
    CHECK([[NSObject new] autorelease] != nil);
}

static void simple_string(void)
{
    Class const simple = (Class)objc_getClass("NSSimpleCString");
    CHECK(simple != Nil);
    if (simple == Nil)
        return;
    NSString *const viaCharacters =
        [[(NSString *)[simple alloc] initWithCharacters:(const unichar[]){'a', 'b', 'c'}
                                                 length:3] autorelease];
    CHECK([viaCharacters length] == 3);
    CHECK([viaCharacters characterAtIndex:1] == 'b');
    CHECK([viaCharacters isEqual:@"abc"]);
    CHECK([viaCharacters copy] == viaCharacters);

    NSString *const viaBytes =
        [[(NSString *)[simple alloc] initWithBytes:"xyz" length:3
                                          encoding:NSUTF8StringEncoding] autorelease];
    CHECK([viaBytes isEqual:@"xyz"]);

    NSString *const viaCString =
        [[(NSString *)[simple alloc] initWithCString:"hello"
                                            encoding:NSASCIIStringEncoding] autorelease];
    CHECK([viaCString isEqual:@"hello"]);

    NSString *const unmappable =
        [[(NSString *)[simple alloc] initWithBytes:"\xff\xfe"
                                            length:2
                                          encoding:NSASCIIStringEncoding] autorelease];
    CHECK(unmappable == nil);

    BOOL raised = NO;
    @try {
        [viaBytes characterAtIndex:3];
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
    purgeable();
    simple_string();
    [pool drain];
    return (struct tally){checks, failures};
}
