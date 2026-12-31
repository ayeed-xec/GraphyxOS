// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R200: what NSOrderedCollectionDifference and NSOrderedCollectionChange are, how the
// difference methods of arrays and ordered sets compute and apply a difference, and
// what happens when a difference does not fit the collection it is applied to.

#import <Foundation/Foundation.h>
#include <objc/runtime.h>

#include "../../probe.h"

static NSString *without_addresses(NSString *text)
{
    if (text == nil)
        return @"(nil)";
    NSRegularExpression *const expression =
        [NSRegularExpression regularExpressionWithPattern:@"0x[0-9a-f]{6,}" options:0 error:NULL];
    return [expression stringByReplacingMatchesInString:text
                                                options:0
                                                  range:NSMakeRange(0, [text length])
                                           withTemplate:@"0xADDRESS"];
}

static const char *text_of(NSString *string)
{
    const char *const text = string != nil ? [string UTF8String] : NULL;

    return text != NULL ? text : "(null)";
}

static id no_object(void)
{
    return nil;
}

static BOOL (^no_equivalence)(id, id);
static NSOrderedCollectionChange * (^no_transform)(NSOrderedCollectionChange *);

static NSString *clean(NSString *text)
{
    return without_addresses(text);
}

static void attempt(const char *check, const char *name, NSString * (^body)(void))
{
    @autoreleasepool {
        @try {
            probe_note(check, "case=%s value=%s", name, text_of(body()));
        }
        @catch (NSException *exception) {
            probe_note(check, "case=%s raised=%s reason=%s", name, text_of([exception name]),
                       text_of(clean([exception reason])));
        }
    }
}

static void child(const char *check, const char *name, NSString * (^body)(void))
{
    int status = 0;
    pid_t process;

    fflush(stdout);
    process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        alarm(10);
        attempt(check, name, body);
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) != 0)
        probe_note(check, "case=%s signal=%d", name, signal_of(status));
}

static NSString *const names[] = {@"a", @"b", @"c", @"d", @"e"};

static NSString *objects_text(NSArray *objects)
{
    if (objects == nil)
        return @"nil";
    NSMutableArray *parts = [NSMutableArray array];

    for (id object in objects) {
        if (object == nil)
            [parts addObject:@"nil"];
        else if ([object isKindOfClass:[NSNumber class]])
            [parts addObject:[NSString stringWithFormat:@"%@", object]];
        else
            [parts addObject:[NSString stringWithFormat:@"%@", object]];
    }
    return [NSString stringWithFormat:@"{%@}", [parts componentsJoinedByString:@","]];
}

static NSString *object_text(id object)
{
    if (object == nil)
        return @"nil";
    return [NSString stringWithFormat:@"%@<%@>", object, NSStringFromClass([object class])];
}

static NSString *change_text(NSOrderedCollectionChange *change)
{
    NSString *type;

    if (change.changeType == NSCollectionChangeInsert)
        type = @"insert";
    else if (change.changeType == NSCollectionChangeRemove)
        type = @"remove";
    else
        type = [NSString stringWithFormat:@"type%ld", (long)change.changeType];
    NSString *const associated =
        change.associatedIndex == NSNotFound
            ? @"NSNotFound"
            : [NSString stringWithFormat:@"%lu", (unsigned long)change.associatedIndex];
    return [NSString stringWithFormat:@"%@:%lu:%@:%@", type, (unsigned long)change.index,
                                      associated, object_text(change.object)];
}

static NSString *changes_text(NSArray *changes)
{
    NSMutableArray *parts = [NSMutableArray array];

    for (NSOrderedCollectionChange *change in changes)
        [parts addObject:change_text(change)];
    return [NSString stringWithFormat:@"{%@}", [parts componentsJoinedByString:@","]];
}

static NSString *difference_text(NSOrderedCollectionDifference *difference)
{
    if (difference == nil)
        return @"nil";
    return
        [NSString stringWithFormat:@"ins=%@ rem=%@ has=%d", changes_text(difference.insertions),
                                   changes_text(difference.removals), (int)difference.hasChanges];
}

static void diff_case(const char *name, NSArray *from, NSArray *to,
                      NSOrderedCollectionDifferenceCalculationOptions options)
{
    @autoreleasepool {
        @try {
            NSOrderedCollectionDifference *const difference = [from differenceFromArray:to
                                                                            withOptions:options];
            NSArray *const applied = [to arrayByApplyingDifference:difference];
            NSMutableArray *const mutable = [to mutableCopy];
            [mutable applyDifference:difference];
            NSArray *const inverse =
                [from arrayByApplyingDifference:[difference inverseDifference]];
            NSString *direct = nil;
            @try {
                direct = objects_text([from arrayByApplyingDifference:difference]);
            }
            @catch (NSException *exception) {
                direct = [NSString stringWithFormat:@"raised=%@", [exception name]];
            }
            probe_note("diff",
                       "case=%s options=%lu %s class=%s applied=%s mutable=%s inverse=%s direct=%s",
                       name, (unsigned long)options, text_of(difference_text(difference)),
                       class_getName(object_getClass(difference)), text_of(objects_text(applied)),
                       text_of(objects_text(mutable)), text_of(objects_text(inverse)),
                       text_of(direct));
        }
        @catch (NSException *exception) {
            probe_note("diff", "case=%s options=%lu raised=%s reason=%s", name,
                       (unsigned long)options, text_of([exception name]),
                       text_of(clean([exception reason])));
        }
    }
}

static void set_case(const char *name, NSArray *from, NSArray *to,
                     NSOrderedCollectionDifferenceCalculationOptions options)
{
    @autoreleasepool {
        @try {
            NSOrderedSet *const source = [NSOrderedSet orderedSetWithArray:from];
            NSOrderedSet *const target = [NSOrderedSet orderedSetWithArray:to];
            NSOrderedCollectionDifference *const difference =
                [source differenceFromOrderedSet:target withOptions:options];
            NSOrderedSet *const applied = [target orderedSetByApplyingDifference:difference];
            NSMutableOrderedSet *const mutable = [target mutableCopy];
            [mutable applyDifference:difference];
            probe_note("set", "case=%s options=%lu %s class=%s applied=%s mutable=%s", name,
                       (unsigned long)options, text_of(difference_text(difference)),
                       class_getName(object_getClass(difference)),
                       text_of(objects_text([applied array])),
                       text_of(objects_text([mutable array])));
        }
        @catch (NSException *exception) {
            probe_note("set", "case=%s options=%lu raised=%s reason=%s", name,
                       (unsigned long)options, text_of([exception name]),
                       text_of(clean([exception reason])));
        }
    }
}

static void class_line(const char *name, Class class)
{
    if (class == Nil) {
        probe_note("class", "case=%s found=no", name);
        return;
    }
    const char *const path = class_getImageName(class);
    const char *const slash = path != NULL ? strrchr(path, '/') : NULL;

    probe_note("class", "case=%s name=%s super=%s image=%s size=%zu", name, class_getName(class),
               class_getSuperclass(class) != Nil ? class_getName(class_getSuperclass(class)) : "-",
               slash != NULL ? slash + 1 : "-", class_getInstanceSize(class));
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    probe_note("constant",
               "insert=%ld remove=%ld omit-inserted=%lu omit-removed=%lu infer-moves=%lu",
               (long)NSCollectionChangeInsert, (long)NSCollectionChangeRemove,
               (unsigned long)NSOrderedCollectionDifferenceCalculationOmitInsertedObjects,
               (unsigned long)NSOrderedCollectionDifferenceCalculationOmitRemovedObjects,
               (unsigned long)NSOrderedCollectionDifferenceCalculationInferMoves);

    class_line("change-class", [NSOrderedCollectionChange class]);
    class_line("difference-class", [NSOrderedCollectionDifference class]);
    class_line("moves-class", NSClassFromString(@"_NSOrderedCollectionDifferenceMoves"));

    /* The change object. */
    attempt("change", "insert", ^NSString * {
      NSOrderedCollectionChange *const change =
          [NSOrderedCollectionChange changeWithObject:@"x" type:NSCollectionChangeInsert index:5];
      return [NSString stringWithFormat:@"%@ class=%s assoc-nsnotfound=%d", change_text(change),
                                        class_getName(object_getClass(change)),
                                        (int)(change.associatedIndex == NSNotFound)];
    });
    attempt("change", "remove", ^NSString * {
      NSOrderedCollectionChange *const change =
          [NSOrderedCollectionChange changeWithObject:@"x" type:NSCollectionChangeRemove index:0];
      return change_text(change);
    });
    attempt("change", "associated", ^NSString * {
      NSOrderedCollectionChange *const change =
          [NSOrderedCollectionChange changeWithObject:@"x"
                                                 type:NSCollectionChangeInsert
                                                index:5
                                      associatedIndex:7];
      return change_text(change);
    });
    attempt("change", "nil-object", ^NSString * {
      NSOrderedCollectionChange *const change =
          [NSOrderedCollectionChange changeWithObject:nil type:NSCollectionChangeRemove index:5];
      return change_text(change);
    });
    attempt("change", "init", ^NSString * {
      NSOrderedCollectionChange *const change =
          [[NSOrderedCollectionChange alloc] initWithObject:@"q"
                                                       type:NSCollectionChangeInsert
                                                      index:2
                                            associatedIndex:9];
      return change_text(change);
    });
    attempt("change", "nil", ^NSString * {
      NSOrderedCollectionChange *const change =
          [NSOrderedCollectionChange changeWithObject:@"x" type:(NSCollectionChangeType)7 index:1];
      return change_text(change);
    });
    attempt("change", "equality", ^NSString * {
      NSOrderedCollectionChange *const one =
          [NSOrderedCollectionChange changeWithObject:@"x" type:NSCollectionChangeInsert index:1];
      NSMutableString *const equalText = [NSMutableString stringWithString:@"x"];
      NSOrderedCollectionChange *const same =
          [NSOrderedCollectionChange changeWithObject:(id)equalText
                                                 type:NSCollectionChangeInsert
                                                index:1];
      NSOrderedCollectionChange *const otherIndex =
          [NSOrderedCollectionChange changeWithObject:@"x" type:NSCollectionChangeInsert index:2];
      NSOrderedCollectionChange *const otherType =
          [NSOrderedCollectionChange changeWithObject:@"x" type:NSCollectionChangeRemove index:1];
      NSOrderedCollectionChange *const otherAssoc =
          [NSOrderedCollectionChange changeWithObject:@"x"
                                                 type:NSCollectionChangeInsert
                                                index:1
                                      associatedIndex:2];
      return [NSString stringWithFormat:@"same-equal=%d same-hash=%d index=%d type=%d assoc=%d "
                                        @"equals-string=%d hash=%lu",
                                        (int)[one isEqual:same], (int)([one hash] == [same hash]),
                                        (int)[one isEqual:otherIndex], (int)[one isEqual:otherType],
                                        (int)[one isEqual:otherAssoc], (int)[one isEqual:@"x"],
                                        (unsigned long)[one hash]];
    });
    attempt("change", "description", ^NSString * {
      NSOrderedCollectionChange *const insert =
          [NSOrderedCollectionChange changeWithObject:@"x" type:NSCollectionChangeInsert index:1];
      NSOrderedCollectionChange *const remove =
          [NSOrderedCollectionChange changeWithObject:nil type:NSCollectionChangeRemove index:3];
      return [NSString stringWithFormat:@"insert=<%@> remove=<%@> debug=<%@>", insert, remove,
                                        [insert debugDescription]];
    });
    attempt("change", "protocols", ^NSString * {
      NSOrderedCollectionChange *const change =
          [NSOrderedCollectionChange changeWithObject:@"x" type:NSCollectionChangeInsert index:1];
      BOOL copying = [change respondsToSelector:@selector(copyWithZone:)];
      BOOL mutableCopying = [change respondsToSelector:@selector(mutableCopyWithZone:)];
      BOOL coding = [change conformsToProtocol:@protocol(NSCoding)];
      id copy = nil;
      if (copying)
          copy = [change copy];
      return [NSString stringWithFormat:@"copying=%d mutableCopying=%d coding=%d copy-class=%s "
                                        @"copy-is-self=%d copy-equal=%d",
                                        (int)copying, (int)mutableCopying, (int)coding,
                                        copy != nil ? class_getName(object_getClass(copy)) : "-",
                                        (int)(copy == change), (int)[copy isEqual:change]];
    });
    attempt("change", "mutable-ivar", ^NSString * {
      NSOrderedCollectionChange *const change =
          [[NSOrderedCollectionChange alloc] initWithObject:@"x"
                                                       type:NSCollectionChangeInsert
                                                      index:1];
      NSMutableString *const text = [NSMutableString stringWithString:@"m"];
      NSOrderedCollectionChange *const held =
          [NSOrderedCollectionChange changeWithObject:text type:NSCollectionChangeInsert index:1];
      [text appendString:@"!"];
      return [NSString stringWithFormat:@"init=%@ held=%@", change_text(change), change_text(held)];
    });

    /* Fixed differences of arrays. */
    diff_case("equal", @[ @"a", @"b" ], @[ @"a", @"b" ], 0);
    diff_case("insert-one", @[ @"a", @"c" ], @[ @"a", @"b", @"c" ], 0);
    diff_case("remove-one", @[ @"a", @"b", @"c" ], @[ @"a", @"c" ], 0);
    diff_case("empty-to-one", @[], @[ @"a" ], 0);
    diff_case("one-to-empty", @[ @"a" ], @[], 0);
    diff_case("replace", @[ @"a", @"b", @"c" ], @[ @"a", @"x", @"c" ], 0);
    diff_case("prefix", @[ @"a", @"b", @"c" ], @[ @"a", @"b" ], 0);
    diff_case("suffix", @[ @"a", @"b", @"c" ], @[ @"b", @"c" ], 0);
    diff_case("reverse", @[ @"a", @"b", @"c" ], @[ @"c", @"b", @"a" ], 0);
    diff_case("rotate", @[ @"a", @"b", @"c", @"d" ], @[ @"b", @"c", @"d", @"a" ], 0);
    diff_case("rotate-infer", @[ @"a", @"b", @"c", @"d" ], @[ @"b", @"c", @"d", @"a" ],
              NSOrderedCollectionDifferenceCalculationInferMoves);
    diff_case("reverse-infer", @[ @"a", @"b", @"c" ], @[ @"c", @"b", @"a" ],
              NSOrderedCollectionDifferenceCalculationInferMoves);
    diff_case("replace-infer", @[ @"a", @"b", @"c" ], @[ @"a", @"x", @"c" ],
              NSOrderedCollectionDifferenceCalculationInferMoves);
    diff_case("rotate-long", @[ @"a", @"b", @"c", @"d", @"e" ], @[ @"c", @"d", @"e", @"a", @"b" ],
              NSOrderedCollectionDifferenceCalculationInferMoves);
    diff_case("reverse-omit", @[ @"a", @"b", @"c" ], @[ @"c", @"b", @"a" ],
              NSOrderedCollectionDifferenceCalculationOmitRemovedObjects |
                  NSOrderedCollectionDifferenceCalculationOmitInsertedObjects);
    diff_case("swap-infer", @[ @"a", @"b", @"c", @"d", @"e" ], @[ @"b", @"a", @"d", @"c", @"e" ],
              NSOrderedCollectionDifferenceCalculationInferMoves);
    diff_case("swap", @[ @"a", @"b", @"c", @"d", @"e" ], @[ @"b", @"a", @"d", @"c", @"e" ], 0);
    diff_case("duplicate-insert", @[ @"a", @"b" ], @[ @"a", @"a", @"b" ], 0);
    diff_case("duplicate-remove", @[ @"a", @"a", @"b" ], @[ @"a", @"b" ], 0);
    diff_case("duplicate-move", @[ @"a", @"b", @"a", @"c" ], @[ @"a", @"c", @"a", @"b" ], 0);
    diff_case("duplicate-rotate", @[ @"a", @"b", @"a", @"c" ], @[ @"b", @"a", @"c", @"a" ],
              NSOrderedCollectionDifferenceCalculationInferMoves);
    diff_case("duplicate-infer", @[ @"a", @"b", @"a", @"c" ], @[ @"a", @"c", @"a", @"b" ],
              NSOrderedCollectionDifferenceCalculationInferMoves);
    diff_case("scattered-omit", @[ @"a", @"b", @"c", @"d", @"e" ],
              @[ @"x", @"b", @"d", @"y", @"z" ],
              NSOrderedCollectionDifferenceCalculationOmitRemovedObjects |
                  NSOrderedCollectionDifferenceCalculationOmitInsertedObjects);
    diff_case("scattered-plain", @[ @"a", @"b", @"c", @"d", @"e" ],
              @[ @"x", @"b", @"d", @"y", @"z" ], 0);
    diff_case("scattered-infer", @[ @"a", @"b", @"c", @"d", @"e" ],
              @[ @"x", @"b", @"d", @"y", @"z" ],
              NSOrderedCollectionDifferenceCalculationInferMoves);
    diff_case("numbers", @[ @1, @2, @3, @4 ], @[ @1, @4, @2, @3, @5 ], 0);
    diff_case("numbers-different", @[ @1, @2 ], @[ @3, @4 ], 0);
    {
        NSMutableString *const moved = [NSMutableString stringWithString:@"m"];
        NSArray *const from = @[ moved, @"b", @"c" ];
        NSArray *const to = @[ @"b", @"c", moved ];
        diff_case("identity-infer", from, to, NSOrderedCollectionDifferenceCalculationInferMoves);
        [moved appendString:@"!"];
        diff_case("identity-equal", from, to, NSOrderedCollectionDifferenceCalculationInferMoves);
    }

    /* Options that leave the objects out. */
    diff_case("omit-inserted", @[ @"a", @"c" ], @[ @"a", @"b", @"c" ],
              NSOrderedCollectionDifferenceCalculationOmitInsertedObjects);
    diff_case("omit-removed", @[ @"a", @"b", @"c" ], @[ @"a", @"c" ],
              NSOrderedCollectionDifferenceCalculationOmitRemovedObjects);
    diff_case("omit-both", @[ @"a", @"b", @"c" ], @[ @"a", @"x", @"c" ],
              NSOrderedCollectionDifferenceCalculationOmitInsertedObjects |
                  NSOrderedCollectionDifferenceCalculationOmitRemovedObjects);
    diff_case("omit-infer", @[ @"a", @"b", @"c", @"d" ], @[ @"b", @"c", @"d", @"x" ],
              NSOrderedCollectionDifferenceCalculationOmitRemovedObjects |
                  NSOrderedCollectionDifferenceCalculationOmitInsertedObjects |
                  NSOrderedCollectionDifferenceCalculationInferMoves);
    child("omit-apply", "omit-removed", ^NSString * {
      NSOrderedCollectionDifference *const difference = [@[ @"a", @"b", @"c" ]
          differenceFromArray:@[ @"a", @"c" ]
                  withOptions:NSOrderedCollectionDifferenceCalculationOmitRemovedObjects];
      NSArray *const applied = [@[ @"a", @"b", @"c" ] arrayByApplyingDifference:difference];
      return [NSString
          stringWithFormat:@"%@ applied=%@", difference_text(difference), objects_text(applied)];
    });
    child("omit-apply", "omit-inserted", ^NSString * {
      NSOrderedCollectionDifference *const difference = [@[ @"a", @"c" ]
          differenceFromArray:@[ @"a", @"b", @"c" ]
                  withOptions:NSOrderedCollectionDifferenceCalculationOmitInsertedObjects];
      NSArray *const applied = [@[ @"a", @"c" ] arrayByApplyingDifference:difference];
      return [NSString
          stringWithFormat:@"%@ applied=%@", difference_text(difference), objects_text(applied)];
    });

    /* Equivalence test. */
    attempt("equivalence", "identity", ^NSString * {
      NSObject *const one = [NSObject new];
      NSObject *const two = [NSObject new];
      NSObject *const three = [NSObject new];
      NSArray *const from = @[ one, two ];
      NSArray *const to = @[ two, three ];
      NSOrderedCollectionDifference *const difference =
          [from differenceFromArray:to
                        withOptions:NSOrderedCollectionDifferenceCalculationInferMoves
               usingEquivalenceTest:^BOOL(id left, id right) {
                 return left == right;
               }];
      return
          [NSString stringWithFormat:@"%@ applied=%d", difference_text(difference),
                                     (int)[to isEqualToArray:@[ two, three ]] &&
                                         [[from arrayByApplyingDifference:difference] count] == 2];
    });
    child("equivalence", "apply", ^NSString * {
      NSOrderedCollectionDifference *const difference = [@[ @"a", @"b" ]
           differenceFromArray:@[ @"b", @"c" ]
                   withOptions:0
          usingEquivalenceTest:^BOOL(id left, id right) {
            return [left isEqual:right] || ([left isEqual:@"b"] && [right isEqual:@"x"]);
          }];
      NSArray *const applied = [@[ @"a", @"b" ] arrayByApplyingDifference:difference];
      return [NSString
          stringWithFormat:@"%@ applied=%@", difference_text(difference), objects_text(applied)];
    });
    child("equivalence", "nil-block", ^NSString * {
      NSOrderedCollectionDifference *const difference =
          [@[ @"a" ] differenceFromArray:@[ @"b" ]
                             withOptions:0
                    usingEquivalenceTest:no_equivalence];
      return difference_text(difference);
    });
    attempt("equivalence", "nil-other", ^NSString * {
      NSOrderedCollectionDifference *const difference =
          [@[ @"a" ] differenceFromArray:(NSArray *)no_object() withOptions:0];
      return difference_text(difference);
    });

    /* The class and shape of arrays and differences. */
    attempt("shape", "difference", ^NSString * {
      NSOrderedCollectionDifference *const difference =
          [@[ @"a", @"b", @"c" ] differenceFromArray:@[ @"a", @"x", @"c" ] withOptions:0];
      BOOL copying = [difference respondsToSelector:@selector(copyWithZone:)];
      BOOL coding = [difference conformsToProtocol:@protocol(NSCoding)];
      BOOL fast = [difference conformsToProtocol:@protocol(NSFastEnumeration)];
      NSMutableArray *const yielded = [NSMutableArray array];
      for (id item in difference)
          [yielded
              addObject:[NSString stringWithFormat:@"%s", class_getName(object_getClass(item))]];
      NSOrderedCollectionDifference *const same =
          [@[ @"a", @"b", @"c" ] differenceFromArray:@[ @"a", @"x", @"c" ] withOptions:0];
      NSArray *const held =
          [@[ @"a", @"b" ] differenceFromArray:@[ @"a", @"b" ] withOptions:0].insertions;
      return [NSString
          stringWithFormat:@"difference=%s ins=%s rem=%s copying=%d coding=%d "
                           @"fast=%d yielded=%s equal=%d same-hash=%d empty-ins=%s",
                           class_getName(object_getClass(difference)),
                           class_getName(object_getClass(difference.insertions)),
                           class_getName(object_getClass(difference.removals)), (int)copying,
                           (int)coding, (int)fast, text_of(objects_text(yielded)),
                           (int)[difference isEqual:same], (int)([difference hash] == [same hash]),
                           class_getName(object_getClass(held))];
    });
    attempt("shape", "empty", ^NSString * {
      NSOrderedCollectionDifference *const difference = [@[ @"a" ] differenceFromArray:@[ @"a" ]
                                                                           withOptions:0];
      return [NSString stringWithFormat:@"%@", difference_text(difference)];
    });
    attempt("shape", "enumerated", ^NSString * {
      NSOrderedCollectionDifference *const difference =
          [@[ @"a", @"b", @"c", @"d" ] differenceFromArray:@[ @"x", @"b", @"c", @"y" ]
                                               withOptions:0];
      NSMutableArray *const yielded = [NSMutableArray array];
      for (id item in difference)
          [yielded addObject:change_text(item)];
      return [NSString
          stringWithFormat:@"%@ yielded=%s count-ivars=%lu", difference_text(difference),
                           text_of(objects_text(yielded)),
                           (unsigned long)class_getInstanceSize(object_getClass(difference))];
    });
    attempt("shape", "transform", ^NSString * {
      NSOrderedCollectionDifference *const difference =
          [@[ @"a", @"b", @"c" ] differenceFromArray:@[ @"a", @"x", @"c" ] withOptions:0];
      NSOrderedCollectionDifference *const mapped =
          [difference differenceByTransformingChangesWithBlock:^NSOrderedCollectionChange *(
                          NSOrderedCollectionChange *change) {
            return [NSOrderedCollectionChange changeWithObject:[change.object uppercaseString]
                                                          type:change.changeType
                                                         index:change.index
                                               associatedIndex:change.associatedIndex];
          }];
      NSOrderedCollectionDifference *const nilMapped =
          [difference differenceByTransformingChangesWithBlock:^NSOrderedCollectionChange *(
                          NSOrderedCollectionChange *change) {
            (void)change;
            return nil;
          }];
      return [NSString
          stringWithFormat:@"%@ nil-mapped=%s", difference_text(mapped),
                           nilMapped != nil ? text_of(difference_text(nilMapped)) : "nil"];
    });
    child("shape", "transform-nil-block", ^NSString * {
      NSOrderedCollectionDifference *const difference =
          [@[ @"a", @"b", @"c" ] differenceFromArray:@[ @"a", @"x", @"c" ] withOptions:0];
      NSOrderedCollectionDifference *const mapped =
          [difference differenceByTransformingChangesWithBlock:no_transform];
      return [NSString
          stringWithFormat:@"%@ is-self=%d", difference_text(mapped), (int)(mapped == difference)];
    });
    attempt("shape", "inverse", ^NSString * {
      NSOrderedCollectionDifference *const difference =
          [@[ @"a", @"b", @"c" ] differenceFromArray:@[ @"a", @"x", @"c", @"d" ] withOptions:0];
      return [NSString stringWithFormat:@"forward=%@ inverse=%@", difference_text(difference),
                                        difference_text([difference inverseDifference])];
    });
    attempt("shape", "inverse-of-manual", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSetWithIndex:0]
                insertedObjects:@[ @"i" ]
                  removeIndexes:[NSIndexSet indexSetWithIndex:2]
                 removedObjects:@[ @"r" ]];
      return [NSString stringWithFormat:@"init=%@ inverse=%@", difference_text(difference),
                                        difference_text([difference inverseDifference])];
    });
    attempt("shape", "moves", ^NSString * {
      NSOrderedCollectionDifference *const difference = [@[ @"a", @"b", @"c", @"d" ]
          differenceFromArray:@[ @"b", @"c", @"d", @"a" ]
                  withOptions:NSOrderedCollectionDifferenceCalculationInferMoves];
      NSMutableArray *const classes = [NSMutableArray array];

      for (NSOrderedCollectionChange *change in difference)
          [classes
              addObject:[NSString stringWithFormat:@"%s", class_getName(object_getClass(change))]];
      return [NSString stringWithFormat:@"%@ classes=%s", difference_text(difference),
                                        text_of(objects_text(classes))];
    });

    /* Differences made by hand. */
    attempt("manual", "basic", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(1, 1)]
                insertedObjects:@[ @"I" ]
                  removeIndexes:[NSIndexSet indexSetWithIndex:2]
                 removedObjects:@[ @"c" ]];
      NSArray *const applied = [@[ @"a", @"b", @"c" ] arrayByApplyingDifference:difference];
      return [NSString
          stringWithFormat:@"%@ applied=%@", difference_text(difference), objects_text(applied)];
    });
    attempt("manual", "unordered-indexes", ^NSString * {
      NSMutableIndexSet *const inserts = [NSMutableIndexSet indexSet];

      [inserts addIndex:3];
      [inserts addIndex:1];
      NSMutableIndexSet *const removes = [NSMutableIndexSet indexSet];
      [removes addIndex:2];
      [removes addIndex:0];
      NSOrderedCollectionDifference *const difference =
          [[NSOrderedCollectionDifference alloc] initWithInsertIndexes:inserts
                                                       insertedObjects:@[ @"I1", @"I3" ]
                                                         removeIndexes:removes
                                                        removedObjects:@[ @"R0", @"R2" ]];
      NSArray *const applied = [@[ @"R0", @"q", @"R2", @"r" ] arrayByApplyingDifference:difference];
      return [NSString
          stringWithFormat:@"%@ applied=%@", difference_text(difference), objects_text(applied)];
    });
    attempt("manual", "unordered-indexes-reversed-objects", ^NSString * {
      NSMutableIndexSet *const inserts = [NSMutableIndexSet indexSet];

      [inserts addIndex:3];
      [inserts addIndex:1];
      NSOrderedCollectionDifference *const difference =
          [[NSOrderedCollectionDifference alloc] initWithInsertIndexes:inserts
                                                       insertedObjects:@[ @"first", @"second" ]
                                                         removeIndexes:[NSIndexSet indexSet]
                                                        removedObjects:@[]];
      NSArray *const applied = [@[] arrayByApplyingDifference:difference];
      return [NSString
          stringWithFormat:@"%@ applied=%@", difference_text(difference), objects_text(applied)];
    });
    attempt("manual", "nil-objects", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSetWithIndex:0]
                insertedObjects:nil
                  removeIndexes:[NSIndexSet indexSetWithIndex:0]
                 removedObjects:nil];
      NSArray *const applied = [@[ @"a" ] arrayByApplyingDifference:difference];
      return [NSString
          stringWithFormat:@"%@ applied=%@", difference_text(difference), objects_text(applied)];
    });
    attempt("manual", "few-objects", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)]
                insertedObjects:@[ @"one" ]
                  removeIndexes:[NSIndexSet indexSet]
                 removedObjects:@[]];
      return difference_text(difference);
    });
    attempt("manual", "many-objects", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSetWithIndex:0]
                insertedObjects:@[ @"one", @"two" ]
                  removeIndexes:[NSIndexSet indexSet]
                 removedObjects:@[]];
      return difference_text(difference);
    });
    attempt("manual", "no-inserted-objects", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSetWithIndex:1]
                insertedObjects:nil
                  removeIndexes:[NSIndexSet indexSet]
                 removedObjects:nil];
      return difference_text(difference);
    });
    attempt("manual", "additional", ^NSString * {
      NSOrderedCollectionChange *const extra =
          [NSOrderedCollectionChange changeWithObject:@"E" type:NSCollectionChangeInsert index:2];
      NSOrderedCollectionChange *const extraRemove =
          [NSOrderedCollectionChange changeWithObject:@"c" type:NSCollectionChangeRemove index:2];
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSetWithIndex:0]
                insertedObjects:@[ @"I" ]
                  removeIndexes:[NSIndexSet indexSetWithIndex:0]
                 removedObjects:@[ @"a" ]
              additionalChanges:@[ extra, extraRemove ]];
      return [NSString stringWithFormat:@"%@ ins=%@ rem=%@", difference_text(difference),
                                        change_text(extra), change_text(extraRemove)];
    });
    attempt("manual", "init-with-changes", ^NSString * {
      NSOrderedCollectionChange *const remove =
          [NSOrderedCollectionChange changeWithObject:@"b" type:NSCollectionChangeRemove index:1];
      NSOrderedCollectionChange *const insert =
          [NSOrderedCollectionChange changeWithObject:@"x" type:NSCollectionChangeInsert index:1];
      NSOrderedCollectionDifference *const difference =
          [[NSOrderedCollectionDifference alloc] initWithChanges:@[ remove, insert ]];
      NSArray *const applied = [@[ @"a", @"b", @"c" ] arrayByApplyingDifference:difference];
      return [NSString
          stringWithFormat:@"%@ applied=%@", difference_text(difference), objects_text(applied)];
    });
    child("manual", "init-with-changes-two", ^NSString * {
      NSOrderedCollectionChange *const one =
          [NSOrderedCollectionChange changeWithObject:@"x" type:NSCollectionChangeInsert index:0];
      NSOrderedCollectionChange *const two =
          [NSOrderedCollectionChange changeWithObject:@"y" type:NSCollectionChangeInsert index:2];
      NSOrderedCollectionDifference *const difference =
          [[NSOrderedCollectionDifference alloc] initWithChanges:@[ two, one ]];
      return [NSString stringWithFormat:@"%@", difference_text(difference)];
    });
    attempt("manual", "empty", ^NSString * {
      NSOrderedCollectionDifference *const difference =
          [[NSOrderedCollectionDifference alloc] initWithInsertIndexes:[NSIndexSet indexSet]
                                                       insertedObjects:@[]
                                                         removeIndexes:[NSIndexSet indexSet]
                                                        removedObjects:@[]];
      return difference_text(difference);
    });

    /* Applying a difference that does not fit. */
    child("apply", "remove-past-end", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSet]
                insertedObjects:@[]
                  removeIndexes:[NSIndexSet indexSetWithIndex:5]
                 removedObjects:@[]];
      return [NSString stringWithFormat:@"%@", objects_text([@[ @"a", @"b" ]
                                                   arrayByApplyingDifference:difference])];
    });
    child("apply", "remove-wrong-object", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSet]
                insertedObjects:@[]
                  removeIndexes:[NSIndexSet indexSetWithIndex:1]
                 removedObjects:@[ @"x" ]];
      return [NSString stringWithFormat:@"%@", objects_text([@[ @"a", @"b" ]
                                                   arrayByApplyingDifference:difference])];
    });
    child("apply", "remove-nil-object", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSet]
                insertedObjects:@[]
                  removeIndexes:[NSIndexSet indexSetWithIndex:1]
                 removedObjects:@[ [NSNull null] ]];
      return [NSString stringWithFormat:@"%@", difference_text(difference)];
    });
    child("apply", "insert-past-end", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSetWithIndex:5]
                insertedObjects:@[ @"x" ]
                  removeIndexes:[NSIndexSet indexSet]
                 removedObjects:@[]];
      return [NSString stringWithFormat:@"%@", objects_text([@[ @"a", @"b" ]
                                                   arrayByApplyingDifference:difference])];
    });
    child("apply", "insert-at-end", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSetWithIndex:2]
                insertedObjects:@[ @"x" ]
                  removeIndexes:[NSIndexSet indexSet]
                 removedObjects:@[]];
      return [NSString stringWithFormat:@"%@", objects_text([@[ @"a", @"b" ]
                                                   arrayByApplyingDifference:difference])];
    });
    child("apply", "insert-nil", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSetWithIndex:1]
                insertedObjects:nil
                  removeIndexes:[NSIndexSet indexSet]
                 removedObjects:@[]];
      return [NSString stringWithFormat:@"%@", objects_text([@[ @"a", @"b" ]
                                                   arrayByApplyingDifference:difference])];
    });
    child("apply", "mutable-remove-past-end", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSet]
                insertedObjects:@[]
                  removeIndexes:[NSIndexSet indexSetWithIndex:5]
                 removedObjects:@[]];
      NSMutableArray *const array = [@[ @"a", @"b" ] mutableCopy];
      [array applyDifference:difference];
      return objects_text(array);
    });
    child("apply", "mutable-remove-wrong-object", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSet]
                insertedObjects:@[]
                  removeIndexes:[NSIndexSet indexSetWithIndex:1]
                 removedObjects:@[ @"x" ]];
      NSMutableArray *const array = [@[ @"a", @"b" ] mutableCopy];
      [array applyDifference:difference];
      return objects_text(array);
    });
    child("apply", "mutable-order", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)]
                insertedObjects:@[ @"I0", @"I1" ]
                  removeIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)]
                 removedObjects:@[ @"a", @"b" ]];
      NSMutableArray *const array = [@[ @"a", @"b", @"c" ] mutableCopy];
      [array applyDifference:difference];
      return [NSString stringWithFormat:@"at-end=%s", text_of(objects_text(array))];
    });
    child("apply", "mutable-after-failure", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSetWithIndex:1]
                insertedObjects:@[ @"I" ]
                  removeIndexes:[NSIndexSet indexSetWithIndex:2]
                 removedObjects:@[ @"wrong" ]];
      NSMutableArray *const array = [@[ @"a", @"b", @"c" ] mutableCopy];
      NSString *raised = @"none";
      @try {
          [array applyDifference:difference];
      }
      @catch (NSException *exception) {
          raised = [exception name];
      }
      return
          [NSString stringWithFormat:@"raised=%@ array=%s", raised, text_of(objects_text(array))];
    });
    child("apply", "insert-wrong-order", ^NSString * {
      NSOrderedCollectionChange *const late =
          [NSOrderedCollectionChange changeWithObject:@"L" type:NSCollectionChangeInsert index:1];
      NSOrderedCollectionChange *const early =
          [NSOrderedCollectionChange changeWithObject:@"E" type:NSCollectionChangeInsert index:0];
      NSOrderedCollectionDifference *const difference =
          [[NSOrderedCollectionDifference alloc] initWithChanges:@[ late, early ]];
      NSMutableArray *const array = [@[ @"a" ] mutableCopy];
      [array applyDifference:difference];
      return objects_text(array);
    });

    /* Ordered sets. */
    set_case("equal", @[ @"a", @"b" ], @[ @"a", @"b" ], 0);
    set_case("insert", @[ @"a", @"c" ], @[ @"a", @"b", @"c" ], 0);
    set_case("remove", @[ @"a", @"b", @"c" ], @[ @"a", @"c" ], 0);
    set_case("replace", @[ @"a", @"b", @"c" ], @[ @"a", @"x", @"c" ], 0);
    set_case("move", @[ @"a", @"b", @"c" ], @[ @"c", @"a", @"b" ],
             NSOrderedCollectionDifferenceCalculationInferMoves);
    set_case("move-plain", @[ @"a", @"b", @"c" ], @[ @"c", @"a", @"b" ], 0);
    set_case("swap", @[ @"a", @"b", @"c", @"d" ], @[ @"b", @"a", @"d", @"c" ],
             NSOrderedCollectionDifferenceCalculationInferMoves);
    attempt("set", "apply-invalid", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSetWithIndex:1]
                insertedObjects:@[ @"x" ]
                  removeIndexes:[NSIndexSet indexSet]
                 removedObjects:@[]];
      NSOrderedSet *const set = [NSOrderedSet orderedSetWithArray:@[ @"x", @"a" ]];
      NSOrderedSet *const applied = [set orderedSetByApplyingDifference:difference];
      return applied != nil ? objects_text([applied array]) : @"nil";
    });
    attempt("set", "difference-past-end", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedCollectionDifference alloc]
          initWithInsertIndexes:[NSIndexSet indexSet]
                insertedObjects:@[]
                  removeIndexes:[NSIndexSet indexSetWithIndex:5]
                 removedObjects:@[]];
      NSOrderedSet *const set = [NSOrderedSet orderedSetWithArray:@[ @"a" ]];
      NSOrderedSet *const applied = [set orderedSetByApplyingDifference:difference];
      return applied != nil ? objects_text([applied array]) : @"nil";
    });
    attempt("set", "nil-other", ^NSString * {
      NSOrderedCollectionDifference *const difference = [[NSOrderedSet
          orderedSetWithArray:@[ @"a" ]] differenceFromOrderedSet:(NSOrderedSet *)no_object()
                                                      withOptions:0];
      return difference_text(difference);
    });

    return 0;
}
