// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#import <objc/message.h>
#include <stdatomic.h>

#include "../f2.h"
#include "../kvc/typed.h"

static NSString *brief(id value)
{
    if (value == nil)
        return @"absent";
    if ([value isKindOfClass:[NSArray class]])
        return [NSString stringWithFormat:@"(%@)", [value componentsJoinedByString:@","]];
    if ([value isKindOfClass:[NSSet class]])
        return [NSString stringWithFormat:@"{%@}", [[[value allObjects]
                                                       sortedArrayUsingSelector:@selector(compare:)]
                                                       componentsJoinedByString:@","]];
    if ([value isKindOfClass:[NSOrderedSet class]])
        return [NSString stringWithFormat:@"<%@>", [[value array] componentsJoinedByString:@","]];
    if ([value isKindOfClass:[NSNull class]])
        return @"NSNull";
    if ([value isKindOfClass:[NSString class]] || [value isKindOfClass:[NSNumber class]])
        return [value description];
    return [NSString stringWithFormat:@"%s", kind(value)];
}

static NSString *index_text(NSIndexSet *indexes)
{
    NSMutableArray *const list = [NSMutableArray array];

    if (indexes == nil)
        return @"";
    [indexes enumerateIndexesUsingBlock:^(NSUInteger index, BOOL *stop) {
      (void)stop;
      [list addObject:@(index)];
    }];
    return [NSString stringWithFormat:@",at=%@", [list componentsJoinedByString:@"+"]];
}

@interface Watcher : NSObject
@property(copy) NSString *label;
@property(copy) void (^action)(id object, NSDictionary *change);
@end
@implementation Watcher
- (void)observeValueForKeyPath:(NSString *)path
                      ofObject:(id)object
                        change:(NSDictionary *)change
                       context:(void *)context
{
    NSString *const mark =
        context != NULL ? [NSString stringWithFormat:@"#%s", (const char *)context] : @"";

    event([NSString
        stringWithFormat:@"%@%@:%@[%@,old=%@,new=%@%@%@]", self.label != nil ? self.label : @"",
                         mark, path, change[NSKeyValueChangeKindKey],
                         brief(change[NSKeyValueChangeOldKey]),
                         brief(change[NSKeyValueChangeNewKey]),
                         index_text(change[NSKeyValueChangeIndexesKey]),
                         change[NSKeyValueChangeNotificationIsPriorKey] != nil
                             ? [NSString
                                   stringWithFormat:@",prior=%@",
                                                    change[NSKeyValueChangeNotificationIsPriorKey]]
                             : @""]);
    if (self.action != nil)
        self.action(object, change);
}
@end

static Watcher *watcher(NSString *label)
{
    Watcher *const made = [Watcher new];

    made.label = label;
    return made;
}

@interface Mute : NSObject
@end
@implementation Mute
@end

@interface Quiet : NSObject
@end
@implementation Quiet
- (void)observeValueForKeyPath:(NSString *)path
                      ofObject:(id)object
                        change:(NSDictionary *)change
                       context:(void *)context
{
    (void)path;
    (void)object;
    (void)change;
    (void)context;
}
@end

#define ASSIGN_TYPED(type, name, value) typed.name = value;

@interface Box : NSObject {
    id bare;
}
@property(copy) NSString *text;
@property(strong) Box *next;
@property(strong) NSNumber *silent;
@property(strong) NSNumber *halfSilent;
@property(strong) id first;
@property(strong) id last;
@property(strong) NSMutableArray *items;
@property(strong) NSMutableSet *tags;
@property(strong) NSMutableOrderedSet *ranks;
@property(readonly) NSString *full;
@property(readonly) NSString *viaNext;
@property(readonly) NSString *twice;
@property(readonly) NSString *old;
@end
@implementation Box
- (instancetype)init
{
    self = [super init];
    _items = [NSMutableArray arrayWithObjects:@"a", @"b", nil];
    _tags = [NSMutableSet setWithObjects:@"a", @"b", nil];
    _ranks = [NSMutableOrderedSet orderedSetWithObjects:@"a", @"b", nil];
    return self;
}
+ (BOOL)automaticallyNotifiesObserversForKey:(NSString *)key
{
    if ([key isEqualToString:@"silent"])
        return NO;
    return [super automaticallyNotifiesObserversForKey:key];
}
+ (BOOL)automaticallyNotifiesObserversOfHalfSilent
{
    return NO;
}
+ (NSSet *)keyPathsForValuesAffectingFull
{
    return [NSSet setWithObjects:@"first", @"last", nil];
}
+ (NSSet *)keyPathsForValuesAffectingValueForKey:(NSString *)key
{
    if ([key isEqualToString:@"viaNext"])
        return [NSSet setWithObject:@"next.text"];
    if ([key isEqualToString:@"twice"])
        return [NSSet setWithObjects:@"full", @"first", nil];
    return [super keyPathsForValuesAffectingValueForKey:key];
}
- (NSString *)full
{
    return [NSString stringWithFormat:@"%@-%@", self.first, self.last];
}
- (NSString *)viaNext
{
    return self.next.text;
}
- (NSString *)twice
{
    return [NSString stringWithFormat:@"%@/%@", self.full, self.first];
}
- (NSString *)old
{
    return self.text;
}
- (void)insertObject:(id)object inItemsAtIndex:(NSUInteger)index
{
    [self.items insertObject:object atIndex:index];
}
- (void)removeObjectFromItemsAtIndex:(NSUInteger)index
{
    [self.items removeObjectAtIndex:index];
}
- (void)replaceObjectInItemsAtIndex:(NSUInteger)index withObject:(id)object
{
    [self.items replaceObjectAtIndex:index withObject:object];
}
- (void)insertItems:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    [self.items insertObjects:objects atIndexes:indexes];
}
- (void)removeItemsAtIndexes:(NSIndexSet *)indexes
{
    [self.items removeObjectsAtIndexes:indexes];
}
- (void)addTagsObject:(id)object
{
    [self.tags addObject:object];
}
- (void)removeTagsObject:(id)object
{
    [self.tags removeObject:object];
}
- (void)addTags:(NSSet *)objects
{
    [self.tags unionSet:objects];
}
- (void)removeTags:(NSSet *)objects
{
    [self.tags minusSet:objects];
}
@end

@interface SubBox : Box
@end
@implementation SubBox
- (void)setText:(NSString *)text
{
    [super setText:[text uppercaseString]];
}
@end

@interface Manual : NSObject
@property(copy) NSString *text;
@property int number;
@end
@implementation Manual
@synthesize text = _text;
- (NSString *)text
{
    return _text;
}
- (void)setText:(NSString *)text
{
    [self willChangeValueForKey:@"text"];
    _text = [text copy];
    [self didChangeValueForKey:@"text"];
}
- (int)setReturning:(int)value
{
    self->_number = value;
    return value * 2;
}
- (int)returning
{
    return self->_number;
}
@end

@interface TaggedBox : Box
@end
@implementation TaggedBox
@end

static NSKeyValueObservingOptions const all_options =
    NSKeyValueObservingOptionNew | NSKeyValueObservingOptionOld;

static void watch(id object, id observer, NSString *path, NSKeyValueObservingOptions options)
{
    [object addObserver:observer forKeyPath:path options:options context:NULL];
}

static NSString *class_state(id object)
{
    return [NSString stringWithFormat:@"isa=%s class=%@", object_getClassName(object),
                                      NSStringFromClass([object class])];
}

static void probe_options(void)
{
    for (NSUInteger options = 0; options < 16; options++) {
        char name[20];
        snprintf(name, sizeof(name), "options-%lu", (unsigned long)options);
        isolated("options", name, ^{
          Box *const box = [Box new];
          Watcher *const one = watcher(@"");
          box.text = @"a";
          watch(box, one, @"text", options);
          event(@"|");
          box.text = @"b";
          [box removeObserver:one forKeyPath:@"text"];
          return events_taken();
        });
    }
    isolated("options", "high-bits", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"text", (NSKeyValueObservingOptions)0xfff0);
      box.text = @"b";
      [box removeObserver:one forKeyPath:@"text"];
      return events_taken();
    });
    isolated("change", "nil-values", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"text", all_options | NSKeyValueObservingOptionInitial);
      box.text = @"b";
      box.text = nil;
      [box removeObserver:one forKeyPath:@"text"];
      return events_taken();
    });
    isolated("change", "same-value", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      box.text = @"a";
      watch(box, one, @"text", all_options);
      box.text = box.text;
      [box removeObserver:one forKeyPath:@"text"];
      return events_taken();
    });
    isolated("change", "dictionary", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      __block NSDictionary *kept = nil;
      one.action = ^(id object, NSDictionary *change) {
        event([NSString
            stringWithFormat:@"class=%s kind-class=%s count=%lu keys=%@ object=%d", kind(change),
                             kind(change[NSKeyValueChangeKindKey]), (unsigned long)[change count],
                             [[[change allKeys] sortedArrayUsingSelector:@selector(compare:)]
                                 componentsJoinedByString:@"+"],
                             object == box]);
        kept = change;
      };
      watch(box, one, @"text", all_options);
      box.text = @"b";
      event([NSString stringWithFormat:@"later-count=%lu", (unsigned long)[kept count]]);
      one.action = nil;
      [box removeObserver:one forKeyPath:@"text"];
      return events_taken();
    });
    isolated("change", "constants", ^{
      return [@[
          NSKeyValueChangeKindKey, NSKeyValueChangeNewKey, NSKeyValueChangeOldKey,
          NSKeyValueChangeIndexesKey, NSKeyValueChangeNotificationIsPriorKey
      ] componentsJoinedByString:@","];
    });
}

static void probe_typed(void)
{
    static NSString *const keys[] = {
        @"aChar",        @"aUnsignedChar",
        @"aShort",       @"aUnsignedShort",
        @"aInt",         @"aUnsignedInt",
        @"aLong",        @"aUnsignedLong",
        @"aLongLong",    @"aUnsignedLongLong",
        @"aBOOL",        @"aBool",
        @"aFloat",       @"aDouble",
        @"aLongDouble",  @"aPoint",
        @"aRange",       @"aRect",
        @"aSize",        @"aCustom",
        @"aSmallStruct", @"aUnion",
        @"aPointer",     @"aString",
        @"aSelector",    @"aClass",
        @"aBlock",       @"aObject",
    };

    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        isolated("setter-type", text_of(keys[i]), ^{
          Typed *const typed = [Typed new];
          Watcher *const one = watcher(@"");
          NSString *const setter_name = [NSString
              stringWithFormat:@"set%@%@:", [[keys[i] substringToIndex:1] uppercaseString],
                               [keys[i] substringFromIndex:1]];
          SEL const setter = NSSelectorFromString(setter_name);
          watch(typed, one, keys[i], 0);
          TYPED_FIELDS(ASSIGN_TYPED)
          int calls = 0;
          for (NSString *line in events)
              calls += [line hasPrefix:@":"];
          return [NSString
              stringWithFormat:@"notified=%d setter-replaced=%d", calls,
                               class_getMethodImplementation(object_getClass(typed), setter) !=
                                   class_getMethodImplementation([Typed class], setter)];
        });
    }
}

static void probe_automatic(void)
{
    isolated("automatic", "off-by-general-method", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"silent", all_options);
      box.silent = @1;
      event(@"|kvc");
      [box setValue:@2 forKey:@"silent"];
      event(@"|manual");
      [box willChangeValueForKey:@"silent"];
      box.silent = @3;
      [box didChangeValueForKey:@"silent"];
      event(class_state(box));
      return events_taken();
    });
    isolated("automatic", "off-by-key-method", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"halfSilent", all_options);
      box.halfSilent = @1;
      event([NSString
          stringWithFormat:@"answer=%d", [Box automaticallyNotifiesObserversForKey:@"halfSilent"]]);
      event(class_state(box));
      return events_taken();
    });
    isolated("automatic", "answers", ^{
      return [NSString stringWithFormat:@"text=%d missing=%d nil=%d",
                                        [Box automaticallyNotifiesObserversForKey:@"text"],
                                        [Box automaticallyNotifiesObserversForKey:@"missing"],
                                        [Box automaticallyNotifiesObserversForKey:nothing]];
    });
    isolated("automatic", "kvc-with-setter", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"text", all_options);
      [box setValue:@"v" forKey:@"text"];
      return events_taken();
    });
    isolated("automatic", "ivar-only", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"bare", all_options);
      event(class_state(box));
      [box setValue:@"v" forKey:@"bare"];
      return events_taken();
    });
    isolated("automatic", "setter-calls-will-and-did", ^{
      Manual *const manual = [Manual new];
      Watcher *const one = watcher(@"");
      watch(manual, one, @"text", all_options);
      manual.text = @"v";
      return events_taken();
    });
    isolated("automatic", "setter-returning-value", ^{
      Manual *const manual = [Manual new];
      Watcher *const one = watcher(@"");
      watch(manual, one, @"returning", all_options);
      int const result = [manual setReturning:4];
      event([NSString stringWithFormat:@"result-kept=%d", result == 8]);
      [manual setValue:@5 forKey:@"returning"];
      return events_taken();
    });
    isolated("automatic", "subclass-calling-super", ^{
      SubBox *const box = [SubBox new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"text", all_options);
      box.text = @"v";
      return events_taken();
    });
    isolated("automatic", "undefined-key-no-options", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"missing", 0);
      event(@"added");
      [box willChangeValueForKey:@"missing"];
      [box didChangeValueForKey:@"missing"];
      return events_taken();
    });
    isolated("automatic", "undefined-key-initial-new", ^{
      Box *const box = [Box new];
      watch(box, watcher(@""), @"missing",
            NSKeyValueObservingOptionInitial | NSKeyValueObservingOptionNew);
      return events_taken();
    });
    isolated("automatic", "undefined-key-old", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"missing", NSKeyValueObservingOptionOld);
      event(@"added");
      [box willChangeValueForKey:@"missing"];
      return events_taken();
    });
}

static void probe_manual(void)
{
    isolated("manual", "nested-same-key", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"text", all_options | NSKeyValueObservingOptionPrior);
      [box willChangeValueForKey:@"text"];
      event(@"|1");
      [box willChangeValueForKey:@"text"];
      event(@"|2");
      [box didChangeValueForKey:@"text"];
      event(@"|3");
      [box didChangeValueForKey:@"text"];
      return events_taken();
    });
    isolated("manual", "setter-inside", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"text", all_options);
      [box willChangeValueForKey:@"text"];
      box.text = @"x";
      event(@"|");
      box.text = @"y";
      event(@"|");
      [box didChangeValueForKey:@"text"];
      return events_taken();
    });
    isolated("manual", "will-without-did", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"text", all_options);
      [box willChangeValueForKey:@"text"];
      [box removeObserver:one forKeyPath:@"text"];
      event(@"removed");
      return events_taken();
    });
    isolated("manual", "did-without-will", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"text", all_options);
      [box didChangeValueForKey:@"text"];
      event(@"returned");
      return events_taken();
    });
    isolated("manual", "crossed-keys", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"text", all_options);
      watch(box, one, @"first", all_options);
      [box willChangeValueForKey:@"text"];
      [box willChangeValueForKey:@"first"];
      [box didChangeValueForKey:@"text"];
      event(@"|");
      [box didChangeValueForKey:@"first"];
      return events_taken();
    });
    isolated("manual", "unobserved", ^{
      Box *const box = [Box new];
      [box willChangeValueForKey:@"text"];
      [box didChangeValueForKey:@"text"];
      [box didChangeValueForKey:@"text"];
      return @"done";
    });
    isolated("manual", "nil-key", ^{
      Box *const box = [Box new];
      watch(box, watcher(@""), @"text", 0);
      [box willChangeValueForKey:nothing];
      [box didChangeValueForKey:nothing];
      return events_taken();
    });
    isolated("manual", "added-between", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      [box willChangeValueForKey:@"text"];
      watch(box, one, @"text", all_options);
      [box didChangeValueForKey:@"text"];
      event(@"end");
      return events_taken();
    });
    isolated("manual", "removed-between-with-two", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"1");
      Watcher *const two = watcher(@"2");
      watch(box, one, @"text", all_options);
      watch(box, two, @"text", all_options);
      [box willChangeValueForKey:@"text"];
      [box removeObserver:one forKeyPath:@"text"];
      [box didChangeValueForKey:@"text"];
      return events_taken();
    });
}

static void probe_dependent(void)
{
    isolated("dependent", "by-key-method", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"full", all_options);
      box.first = @"f";
      box.last = @"l";
      return events_taken();
    });
    isolated("dependent", "prior", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"full", all_options | NSKeyValueObservingOptionPrior);
      box.first = @"f";
      return events_taken();
    });
    isolated("dependent", "both-observed-order", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"full", all_options);
      watch(box, one, @"first", all_options);
      box.first = @"f";
      return events_taken();
    });
    isolated("dependent", "both-observed-other-order", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"first", all_options);
      watch(box, one, @"full", all_options);
      box.first = @"f";
      return events_taken();
    });
    isolated("dependent", "diamond", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"twice", all_options);
      box.first = @"f";
      return events_taken();
    });
    isolated("dependent", "through-object", ^{
      Box *const box = [Box new];
      Box *const second = [Box new];
      Watcher *const one = watcher(@"");
      second.text = @"s";
      watch(box, one, @"viaNext", all_options);
      box.next = [Box new];
      box.next.text = @"n";
      box.next = second;
      second.text = @"t";
      return events_taken();
    });
    isolated("dependent", "manual-notification", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"full", all_options);
      [box willChangeValueForKey:@"first"];
      [box didChangeValueForKey:@"first"];
      return events_taken();
    });
    isolated("dependent", "default-answer", ^{
      return
          [NSString stringWithFormat:@"text=%@ full=%@ missing=%@ nil=%@",
                                     brief([Box keyPathsForValuesAffectingValueForKey:@"text"]),
                                     brief([Box keyPathsForValuesAffectingValueForKey:@"full"]),
                                     brief([Box keyPathsForValuesAffectingValueForKey:@"missing"]),
                                     brief([Box keyPathsForValuesAffectingValueForKey:nothing])];
    });
    isolated("dependent", "setKeys-trigger", ^{
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
      [TaggedBox setKeys:@[ @"text" ] triggerChangeNotificationsForDependentKey:@"old"];
#pragma clang diagnostic pop
      TaggedBox *const box = [TaggedBox new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"old", all_options);
      box.text = @"t";
      event(brief([TaggedBox keyPathsForValuesAffectingValueForKey:@"old"]));
      return events_taken();
    });
}

static void probe_paths(void)
{
    isolated("path", "leaf-and-middle", ^{
      Box *const box = [Box new];
      Box *const first = [Box new];
      Box *const second = [Box new];
      Watcher *const one = watcher(@"");
      first.text = @"1";
      second.text = @"2";
      box.next = first;
      watch(box, one, @"next.text", all_options);
      first.text = @"1b";
      event(@"|middle");
      box.next = second;
      event(@"|old-leaf");
      first.text = @"gone";
      event(@"|new-leaf");
      second.text = @"2b";
      event(@"|nil");
      box.next = nil;
      event(@"|again");
      box.next = first;
      event([NSString stringWithFormat:@"first=%s second=%s", object_getClassName(first),
                                       object_getClassName(second)]);
      return events_taken();
    });
    isolated("path", "nil-middle-at-start", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"next.text",
            all_options | NSKeyValueObservingOptionInitial | NSKeyValueObservingOptionPrior);
      event(@"|");
      box.next = [Box new];
      event(@"|");
      box.next.text = @"x";
      return events_taken();
    });
    isolated("path", "three-levels", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      box.next = [Box new];
      box.next.next = [Box new];
      watch(box, one, @"next.next.text", all_options);
      box.next.next.text = @"x";
      box.next.next = [Box new];
      box.next = [Box new];
      return events_taken();
    });
    isolated("path", "removal-restores-all", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      box.next = [Box new];
      watch(box, one, @"next.text", 0);
      event([NSString
          stringWithFormat:@"%s %s", object_getClassName(box), object_getClassName(box.next)]);
      [box removeObserver:one forKeyPath:@"next.text"];
      event([NSString
          stringWithFormat:@"%s %s", object_getClassName(box), object_getClassName(box.next)]);
      return events_taken();
    });
    isolated("path", "object-reported", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      box.next = [Box new];
      one.action = ^(id object, NSDictionary *change) {
        (void)change;
        event(object == box ? @"root" : @"leaf");
      };
      watch(box, one, @"next.text", 0);
      box.next.text = @"x";
      one.action = nil;
      return events_taken();
    });
    isolated("path", "undefined-leaf", ^{
      Box *const box = [Box new];
      box.next = [Box new];
      watch(box, watcher(@""), @"next.missing", 0);
      return @"added";
    });
    isolated("path", "undefined-middle", ^{
      Box *const box = [Box new];
      watch(box, watcher(@""), @"missing.text", 0);
      return @"added";
    });
    for (int i = 0; i < 4; i++) {
        static NSString *const paths[] = {@"", @".", @"next.", @"items.@count"};
        char name[40];
        snprintf(name, sizeof(name), "\"%s\"", text_of(paths[i]));
        isolated("path", name, ^{
          Box *const box = [Box new];
          Watcher *const one = watcher(@"");
          watch(box, one, paths[i], 0);
          event(@"added");
          [[box mutableArrayValueForKey:@"items"] addObject:@"x"];
          return events_taken();
        });
    }
}

static void probe_to_many(void)
{
    isolated("array", "proxy", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"items", all_options);
      NSMutableArray *const proxy = [box mutableArrayValueForKey:@"items"];
      event([NSString stringWithFormat:@"%s", kind(proxy)]);
      [proxy addObject:@"c"];
      [proxy insertObject:@"d" atIndex:0];
      [proxy replaceObjectAtIndex:1 withObject:@"e"];
      [proxy removeObjectAtIndex:0];
      event(@"|many");
      [proxy insertObjects:@[ @"x", @"y" ]
                 atIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(1, 2)]];
      [proxy removeObjectsAtIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(1, 2)]];
      event(@"|clear");
      [proxy removeAllObjects];
      return events_taken();
    });
    isolated("array", "proxy-made-before-observing", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      NSMutableArray *const proxy = [box mutableArrayValueForKey:@"items"];
      watch(box, one, @"items", all_options);
      event([NSString stringWithFormat:@"%s", kind(proxy)]);
      [proxy addObject:@"c"];
      return events_taken();
    });
    isolated("array", "prior", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"items", all_options | NSKeyValueObservingOptionPrior);
      [[box mutableArrayValueForKey:@"items"] addObject:@"c"];
      [[box mutableArrayValueForKey:@"items"] removeObjectAtIndex:0];
      [[box mutableArrayValueForKey:@"items"] replaceObjectAtIndex:0 withObject:@"z"];
      return events_taken();
    });
    isolated("array", "accessors-called-directly", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"items", all_options);
      [box insertObject:@"c" inItemsAtIndex:0];
      [box replaceObjectInItemsAtIndex:0 withObject:@"d"];
      [box removeObjectFromItemsAtIndex:0];
      [box insertItems:@[ @"x", @"y" ]
             atIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)]];
      [box removeItemsAtIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)]];
      event(@"|setter");
      box.items = [NSMutableArray arrayWithObject:@"s"];
      event(@"|plain-array");
      [box.items addObject:@"hidden"];
      return events_taken();
    });
    isolated("array", "manual-indexes", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      NSIndexSet *const indexes = [NSIndexSet indexSetWithIndex:0];
      watch(box, one, @"items", all_options);
      [box willChange:NSKeyValueChangeInsertion valuesAtIndexes:indexes forKey:@"items"];
      [box.items insertObject:@"m" atIndex:0];
      [box didChange:NSKeyValueChangeInsertion valuesAtIndexes:indexes forKey:@"items"];
      [box willChange:NSKeyValueChangeSetting valuesAtIndexes:indexes forKey:@"items"];
      [box didChange:NSKeyValueChangeSetting valuesAtIndexes:indexes forKey:@"items"];
      return events_taken();
    });
    isolated("array", "manual-kind-mismatch", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      NSIndexSet *const indexes = [NSIndexSet indexSetWithIndex:0];
      watch(box, one, @"items", all_options);
      [box willChange:NSKeyValueChangeInsertion valuesAtIndexes:indexes forKey:@"items"];
      [box didChange:NSKeyValueChangeRemoval valuesAtIndexes:indexes forKey:@"items"];
      return events_taken();
    });
    isolated("array", "through-path", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      box.next = [Box new];
      watch(box, one, @"next.items", all_options);
      [[box mutableArrayValueForKeyPath:@"next.items"] addObject:@"c"];
      [box.next insertObject:@"d" inItemsAtIndex:0];
      return events_taken();
    });
    isolated("array", "dependent-on-to-many", ^{
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
      [TaggedBox setKeys:@[ @"items" ] triggerChangeNotificationsForDependentKey:@"old"];
#pragma clang diagnostic pop
      TaggedBox *const box = [TaggedBox new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"old", all_options);
      [box insertObject:@"c" inItemsAtIndex:0];
      return events_taken();
    });
    isolated("set", "proxy", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"tags", all_options);
      NSMutableSet *const proxy = [box mutableSetValueForKey:@"tags"];
      event([NSString stringWithFormat:@"%s", kind(proxy)]);
      [proxy addObject:@"c"];
      [proxy addObject:@"c"];
      [proxy removeObject:@"a"];
      [proxy removeObject:@"never"];
      [proxy unionSet:[NSSet setWithObjects:@"b", @"d", nil]];
      [proxy minusSet:[NSSet setWithObjects:@"d", @"q", nil]];
      event(@"|intersect");
      [proxy intersectSet:[NSSet setWithObject:@"b"]];
      event(@"|set");
      [proxy setSet:[NSSet setWithObject:@"z"]];
      event(@"|clear");
      [proxy removeAllObjects];
      return events_taken();
    });
    isolated("set", "accessors-called-directly", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"tags", all_options);
      [box addTagsObject:@"c"];
      [box removeTagsObject:@"c"];
      [box addTags:[NSSet setWithObject:@"d"]];
      [box removeTags:[NSSet setWithObject:@"d"]];
      return events_taken();
    });
    isolated("set", "manual-mutations", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"tags", all_options);
      for (NSUInteger kind_of = 1; kind_of <= 4; kind_of++) {
          NSSet *const objects = [NSSet setWithObjects:@"a", @"n", nil];
          [box willChangeValueForKey:@"tags"
                     withSetMutation:(NSKeyValueSetMutationKind)kind_of
                        usingObjects:objects];
          if (kind_of == 1)
              [box.tags unionSet:objects];
          if (kind_of == 2)
              [box.tags minusSet:objects];
          if (kind_of == 3)
              [box.tags intersectSet:objects];
          if (kind_of == 4)
              [box.tags setSet:objects];
          [box didChangeValueForKey:@"tags"
                    withSetMutation:(NSKeyValueSetMutationKind)kind_of
                       usingObjects:objects];
      }
      return events_taken();
    });
    isolated("ordered-set", "proxy", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"ranks", all_options);
      NSMutableOrderedSet *const proxy = [box mutableOrderedSetValueForKey:@"ranks"];
      event([NSString stringWithFormat:@"%s", kind(proxy)]);
      [proxy addObject:@"c"];
      [proxy insertObject:@"d" atIndex:0];
      [proxy removeObject:@"a"];
      [proxy replaceObjectAtIndex:0 withObject:@"e"];
      return events_taken();
    });
    isolated("collection-observer", "array-itself", ^{
      [@[ @1 ] addObserver:watcher(@"") forKeyPath:@"count" options:0 context:NULL];
      return @"added";
    });
    isolated("collection-observer", "set-itself", ^{
      [[NSSet setWithObject:@1] addObserver:watcher(@"") forKeyPath:@"x" options:0 context:NULL];
      return @"added";
    });
    isolated("collection-observer", "ordered-set-itself", ^{
      [[NSOrderedSet orderedSetWithObject:@1] addObserver:watcher(@"")
                                               forKeyPath:@"x"
                                                  options:0
                                                  context:NULL];
      return @"added";
    });
    isolated("collection-observer", "objects-at-indexes", ^{
      NSArray *const boxes = @[ [Box new], [Box new], [Box new] ];
      NSIndexSet *const indexes = [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)];
      Watcher *const one = watcher(@"");
      [boxes addObserver:one
          toObjectsAtIndexes:indexes
                  forKeyPath:@"text"
                     options:all_options
                     context:NULL];
      for (Box *box in boxes)
          box.text = @"x";
      [boxes removeObserver:one fromObjectsAtIndexes:indexes forKeyPath:@"text"];
      event(@"removed");
      for (Box *box in boxes)
          box.text = @"y";
      return events_taken();
    });
}

static void probe_registration(void)
{
    isolated("register", "order-of-observers", ^{
      Box *const box = [Box new];
      NSMutableArray *const all = [NSMutableArray array];
      for (int i = 1; i <= 4; i++) {
          Watcher *const each = watcher([NSString stringWithFormat:@"%d", i]);
          [all addObject:each];
          watch(box, each, @"text", NSKeyValueObservingOptionPrior);
      }
      box.text = @"x";
      return events_taken();
    });
    isolated("register", "twice-same-context", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"text", 0);
      watch(box, one, @"text", all_options);
      box.text = @"x";
      [box removeObserver:one forKeyPath:@"text"];
      event(@"|one-left");
      box.text = @"y";
      [box removeObserver:one forKeyPath:@"text"];
      event(@"|none-left");
      box.text = @"z";
      event(class_state(box));
      return events_taken();
    });
    isolated("register", "two-contexts-plain-removal", ^{
      static char first[] = "first";
      static char second[] = "second";
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      [box addObserver:one forKeyPath:@"text" options:0 context:first];
      [box addObserver:one forKeyPath:@"text" options:0 context:second];
      box.text = @"x";
      [box removeObserver:one forKeyPath:@"text"];
      event(@"|");
      box.text = @"y";
      return events_taken();
    });
    isolated("register", "two-contexts-removal-by-context", ^{
      static char first[] = "first";
      static char second[] = "second";
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      [box addObserver:one forKeyPath:@"text" options:0 context:first];
      [box addObserver:one forKeyPath:@"text" options:0 context:second];
      [box removeObserver:one forKeyPath:@"text" context:first];
      box.text = @"y";
      return events_taken();
    });
    isolated("register", "remove-wrong-context", ^{
      static char first[] = "first";
      static char second[] = "second";
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      [box addObserver:one forKeyPath:@"text" options:0 context:first];
      [box removeObserver:one forKeyPath:@"text" context:second];
      return @"done";
    });
    isolated("register", "remove-NULL-context-when-other", ^{
      static char first[] = "first";
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      [box addObserver:one forKeyPath:@"text" options:0 context:first];
      [box removeObserver:one forKeyPath:@"text" context:NULL];
      return @"done";
    });
    isolated("register", "remove-never-added", ^{
      [[Box new] removeObserver:watcher(@"") forKeyPath:@"text"];
      return @"done";
    });
    isolated("register", "remove-never-added-context", ^{
      static char first[] = "first";
      [[Box new] removeObserver:watcher(@"") forKeyPath:@"text" context:first];
      return @"done";
    });
    isolated("register", "remove-twice", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"text", 0);
      [box removeObserver:one forKeyPath:@"text"];
      [box removeObserver:one forKeyPath:@"text"];
      return @"done";
    });
    isolated("register", "remove-other-key", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"text", 0);
      [box removeObserver:one forKeyPath:@"first"];
      return @"done";
    });
    isolated("register", "remove-path-never-added", ^{
      Box *const box = [Box new];
      box.next = [Box new];
      [box removeObserver:watcher(@"") forKeyPath:@"next.text"];
      return @"done";
    });
    isolated("register", "remove-nil-observer", ^{
      [[Box new] removeObserver:nothing forKeyPath:@"text"];
      return @"done";
    });
    isolated("register", "add-nil-observer", ^{
      Box *const box = [Box new];
      [box addObserver:nothing forKeyPath:@"text" options:0 context:NULL];
      event(class_state(box));
      box.text = @"x";
      return events_taken();
    });
    isolated("register", "add-nil-path", ^{
      [[Box new] addObserver:watcher(@"") forKeyPath:nothing options:0 context:NULL];
      return @"done";
    });
    isolated("register", "remove-nil-path", ^{
      [[Box new] removeObserver:watcher(@"") forKeyPath:nothing];
      return @"done";
    });
    isolated("register", "observer-without-method", ^{
      Box *const box = [Box new];
      Mute *const mute = [Mute new];
      watch(box, mute, @"text", 0);
      box.text = @"x";
      return @"done";
    });
    isolated("register", "observer-raises", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"1");
      Watcher *const two = watcher(@"2");
      __block BOOL raise = YES;
      void (^const action)(id, NSDictionary *) = ^(id object, NSDictionary *change) {
        (void)object;
        (void)change;
        if (raise)
            [NSException raise:@"Planned" format:@"by an observer"];
      };
      one.action = action;
      two.action = action;
      watch(box, one, @"text", 0);
      watch(box, two, @"text", 0);
      @try {
          box.text = @"x";
      }
      @catch (NSException *exception) {
          event([NSString stringWithFormat:@"caught text=%@", box.text]);
      }
      raise = NO;
      box.text = @"y";
      return events_taken();
    });
    isolated("register", "object-observes-itself", ^{
      Box *const box = [Box new];
      watch(box, box, @"text", 0);
      box.text = @"x";
      return @"done";
    });
    isolated("inside", "remove-self", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"1");
      Watcher *const two = watcher(@"2");
      __weak Watcher *const weak = one;
      __block BOOL removed = NO;
      one.action = ^(id object, NSDictionary *change) {
        (void)change;
        if (!removed)
            [object removeObserver:weak forKeyPath:@"text"];
        removed = YES;
      };
      watch(box, two, @"text", 0);
      watch(box, one, @"text", 0);
      box.text = @"x";
      event(@"|");
      box.text = @"y";
      return events_taken();
    });
    isolated("inside", "remove-others", ^{
      Box *const box = [Box new];
      NSMutableArray *const all = [NSMutableArray array];
      for (int i = 1; i <= 3; i++)
          [all addObject:watcher([NSString stringWithFormat:@"%d", i])];
      ((Watcher *)all[1]).action = ^(id object, NSDictionary *change) {
        (void)change;
        [object removeObserver:all[0] forKeyPath:@"text"];
        [object removeObserver:all[2] forKeyPath:@"text"];
      };
      for (Watcher *each in all)
          watch(box, each, @"text", 0);
      box.text = @"x";
      ((Watcher *)all[1]).action = nil;
      event(@"|");
      box.text = @"y";
      return events_taken();
    });
    isolated("inside", "remove-last-one", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"1");
      __weak Watcher *const weak = one;
      one.action = ^(id object, NSDictionary *change) {
        (void)change;
        [object removeObserver:weak forKeyPath:@"text"];
      };
      watch(box, one, @"text", 0);
      box.text = @"x";
      box.text = @"y";
      event(class_state(box));
      return events_taken();
    });
    isolated("inside", "remove-in-prior", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"1");
      __weak Watcher *const weak = one;
      one.action = ^(id object, NSDictionary *change) {
        (void)change;
        [object removeObserver:weak forKeyPath:@"text"];
      };
      watch(box, one, @"text", NSKeyValueObservingOptionPrior);
      box.text = @"x";
      event([NSString stringWithFormat:@"text=%@", box.text]);
      return events_taken();
    });
    isolated("inside", "add-another", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"1");
      Watcher *const late = watcher(@"late");
      __block BOOL added = NO;
      one.action = ^(id object, NSDictionary *change) {
        (void)change;
        if (!added)
            watch(object, late, @"text", 0);
        added = YES;
      };
      watch(box, one, @"text", 0);
      box.text = @"x";
      event(@"|");
      box.text = @"y";
      return events_taken();
    });
    isolated("inside", "change-again", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"1");
      Watcher *const two = watcher(@"2");
      one.action = ^(id object, NSDictionary *change) {
        (void)change;
        if (![[object text] isEqualToString:@"inner"])
            [object setText:@"inner"];
      };
      watch(box, two, @"text", all_options);
      watch(box, one, @"text", all_options);
      box.text = @"outer";
      return events_taken();
    });
}

static void probe_classes(void)
{
    isolated("class", "names", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      event(class_state(box));
      watch(box, one, @"text", 0);
      Class const made = object_getClass(box);
      event(class_state(box));
      event([NSString
          stringWithFormat:@"super=%s registered=%d kind=%d member=%d same-size=%d image=%s "
                           @"meta=%s",
                           class_getName(class_getSuperclass(made)),
                           objc_getClass("NSKVONotifying_Box") == made,
                           [box isKindOfClass:[Box class]], [box isMemberOfClass:[Box class]],
                           class_getInstanceSize(made) == class_getInstanceSize([Box class]),
                           class_getImageName(made) != NULL ? "some" : "none",
                           class_getName(object_getClass(made))]);
      event([@"superclass=" stringByAppendingString:NSStringFromClass([box superclass])]);
      [box removeObserver:one forKeyPath:@"text"];
      event(class_state(box));
      event([NSString
          stringWithFormat:@"still-registered=%d", objc_getClass("NSKVONotifying_Box") != Nil]);
      return events_taken();
    });
    isolated("class", "methods", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"text", 0);
      event([@"text=" stringByAppendingString:method_names(object_getClass(box))]);
      watch(box, one, @"items", 0);
      event([@"+items=" stringByAppendingString:method_names(object_getClass(box))]);
      watch(box, one, @"tags", 0);
      event([@"+tags=" stringByAppendingString:method_names(object_getClass(box))]);
      watch(box, one, @"full", 0);
      event([@"+full=" stringByAppendingString:method_names(object_getClass(box))]);
      watch(box, one, @"silent", 0);
      event([@"+silent=" stringByAppendingString:method_names(object_getClass(box))]);
      return events_taken();
    });
    isolated("class", "second-object-shares", ^{
      Box *const one = [Box new];
      Box *const two = [Box new];
      Watcher *const observer = watcher(@"");
      watch(one, observer, @"text", 0);
      watch(two, observer, @"first", 0);
      event([NSString stringWithFormat:@"same=%d", object_getClass(one) == object_getClass(two)]);
      two.text = @"unobserved-key";
      event(@"end");
      return events_taken();
    });
    isolated("class", "responds", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"full", 0);
      watch(box, one, @"first", 0);
      return [NSString stringWithFormat:@"missing-setter=%d setter-same=%d getter-same=%d",
                                        [box respondsToSelector:NSSelectorFromString(@"setFull:")],
                                        [box methodForSelector:@selector(setFirst:)] ==
                                            [[Box new] methodForSelector:@selector(setFirst:)],
                                        [box methodForSelector:@selector(first)] ==
                                            [[Box new] methodForSelector:@selector(first)]];
    });
    isolated("class", "name-already-taken", ^{
      Class const taken = objc_allocateClassPair([NSObject class], "NSKVONotifying_Box", 0);
      objc_registerClassPair(taken);
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"text", all_options);
      event(class_state(box));
      box.text = @"x";
      event(@"|kvc");
      [box setValue:@"y" forKey:@"text"];
      return events_taken();
    });
    isolated("class", "dynamic-class", ^{
      Class const class = objc_allocateClassPair([Box class], "MadeAtRunTime", 0);
      objc_registerClassPair(class);
      Box *const box = [class new];
      Watcher *const one = watcher(@"");
      watch(box, one, @"text", 0);
      event(class_state(box));
      box.text = @"x";
      return events_taken();
    });
    isolated("class", "setter-added-after-observing", ^{
      Manual *const manual = [Manual new];
      Watcher *const one = watcher(@"");
      watch(manual, one, @"number", 0);
      class_replaceMethod([Manual class], @selector(setNumber:),
                          imp_implementationWithBlock(^(id receiver, int value) {
                            (void)receiver;
                            event([NSString stringWithFormat:@"replaced:%d", value]);
                          }),
                          "v@:i");
      manual.number = 4;
      return events_taken();
    });
    isolated("class", "observation-info", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      BOOL const before = [box observationInfo] != NULL;
      watch(box, one, @"text", 0);
      BOOL const during = [box observationInfo] != NULL;
      event([NSString stringWithFormat:@"class=%s", kind((__bridge id)[box observationInfo])]);
      [box removeObserver:one forKeyPath:@"text"];
      event([NSString stringWithFormat:@"before=%d during=%d after=%d", before, during,
                                       [box observationInfo] != NULL]);
      return events_taken();
    });
}

static void probe_lifetime(void)
{
    isolated("lifetime", "observed-freed-while-observed", ^{
      Watcher *const one = watcher(@"");
      __weak Box *weak;
      @autoreleasepool {
          Box *const box = [Box new];
          weak = box;
          watch(box, one, @"text", 0);
      }
      return [NSString stringWithFormat:@"freed=%d", weak == nil];
    });
    isolated("lifetime", "observed-leaf-freed", ^{
      Watcher *const one = watcher(@"");
      Box *const box = [Box new];
      @autoreleasepool {
          box.next = [Box new];
      }
      watch(box, one, @"next.text", all_options);
      @autoreleasepool {
          box.next = nil;
      }
      [box removeObserver:one forKeyPath:@"next.text"];
      return events_taken();
    });
    isolated("lifetime", "observer-freed-then-change", ^{
      Box *const box = [Box new];
      __weak Watcher *weak;
      @autoreleasepool {
          Watcher *const one = watcher(@"");
          weak = one;
          watch(box, one, @"text", 0);
      }
      event([NSString stringWithFormat:@"observer-freed=%d", weak == nil]);
      box.text = @"x";
      event(@"changed");
      return events_taken();
    });
    isolated("lifetime", "observer-freed-then-other-added", ^{
      Box *const box = [Box new];
      @autoreleasepool {
          Watcher *const one = watcher(@"1");
          watch(box, one, @"text", 0);
      }
      Watcher *const two = watcher(@"2");
      watch(box, two, @"text", 0);
      box.text = @"x";
      return events_taken();
    });
    isolated("lifetime", "values-not-kept-after-notification", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      __weak Box *weak;
      watch(box, one, @"next", all_options);
      @autoreleasepool {
          Box *const value = [Box new];
          weak = value;
          box.next = value;
          box.next = nil;
      }
      return [NSString stringWithFormat:@"freed=%d", weak == nil];
    });
}

static void probe_threads(void)
{
    isolated("threads", "observer-thread", ^{
      Box *const box = [Box new];
      Watcher *const one = watcher(@"");
      __block NSThread *called = nil;
      __block NSThread *changer = nil;
      dispatch_semaphore_t const done = dispatch_semaphore_create(0);
      one.action = ^(id object, NSDictionary *change) {
        (void)object;
        (void)change;
        called = [NSThread currentThread];
      };
      watch(box, one, @"text", 0);
      [NSThread detachNewThreadWithBlock:^{
        changer = [NSThread currentThread];
        box.text = @"x";
        dispatch_semaphore_signal(done);
      }];
      dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
      return [NSString stringWithFormat:@"on-changing-thread=%d", called == changer];
    });
    for (int which = 0; which < 2; which++) {
        isolated("threads", which ? "remove-waiting-elsewhere" : "remove-running-elsewhere", ^{
          Box *const box = [Box new];
          Watcher *const waiting = watcher(@"waiting");
          Watcher *const running = watcher(@"running");
          dispatch_semaphore_t const entered = dispatch_semaphore_create(0);
          dispatch_semaphore_t const leave = dispatch_semaphore_create(0);
          dispatch_semaphore_t const done = dispatch_semaphore_create(0);
          __block BOOL waited = NO;
          running.action = ^(id object, NSDictionary *change) {
            (void)object;
            (void)change;
            dispatch_semaphore_signal(entered);
            waited = dispatch_semaphore_wait(
                         leave, dispatch_time(DISPATCH_TIME_NOW, 2 * (int64_t)NSEC_PER_SEC)) != 0;
            event(@"running-ends");
          };
          watch(box, waiting, @"text", 0);
          watch(box, running, @"text", 0);
          [NSThread detachNewThreadWithBlock:^{
            box.text = @"x";
            dispatch_semaphore_signal(done);
          }];
          dispatch_semaphore_wait(entered, DISPATCH_TIME_FOREVER);
          [box removeObserver:which ? waiting : running forKeyPath:@"text"];
          event(@"removed");
          dispatch_semaphore_signal(leave);
          dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
          return [NSString stringWithFormat:@"%@ removal-waited=%d", events_taken(), waited];
        });
    }
    for (int which = 0; which < 3; which++) {
        static const char *const names[] = {"stress-own-observers", "stress-shared-object",
                                            "stress-shared-object-with-changes"};
        isolated("threads", names[which], ^{
          Box *const shared = [Box new];
          __block atomic_int stop = 0;
          __block atomic_int raised = 0;
          dispatch_group_t const group = dispatch_group_create();
          for (int i = 0; i < 6; i++) {
              dispatch_group_enter(group);
              [NSThread detachNewThreadWithBlock:^{
                @try {
                    while (!stop) {
                        @autoreleasepool {
                            Box *const box = which == 0 ? [Box new] : shared;
                            Quiet *const one = [Quiet new];
                            watch(box, one, @"text", 0);
                            if (which != 1)
                                box.text = @"x";
                            [box removeObserver:one forKeyPath:@"text"];
                        }
                    }
                }
                @catch (NSException *exception) {
                    (void)exception;
                    raised = 1;
                }
                dispatch_group_leave(group);
              }];
          }
          usleep(700000);
          stop = 1;
          dispatch_group_wait(group, DISPATCH_TIME_FOREVER);
          return [NSString stringWithFormat:@"survived raised=%d", (int)raised];
        });
    }
}

static void probe_shared(void)
{
    isolated("shared", "basic", ^{
      static char mark[] = "mark";
      NSKeyValueSharedObservers *const observers =
          [[NSKeyValueSharedObservers alloc] initWithObservableClass:[Box class]];
      Watcher *const one = watcher(@"1");
      Watcher *const two = watcher(@"2");
      [observers addSharedObserver:one forKey:@"text" options:all_options context:mark];
      [observers addSharedObserver:two forKey:@"text" options:0 context:NULL];
      NSKeyValueSharedObserversSnapshot *const snapshot = [observers snapshot];
      Box *const box = [Box new];
      Box *const other = [Box new];
      box.text = @"before";
      [box setSharedObservers:snapshot];
      [other setSharedObservers:snapshot];
      event(class_state(box));
      box.text = @"a";
      other.text = @"b";
      event(@"|with-own");
      Watcher *const own = watcher(@"own");
      watch(box, own, @"text", 0);
      box.text = @"c";
      event(@"|own-removed");
      [box removeObserver:own forKeyPath:@"text"];
      box.text = @"d";
      event(@"|nil");
      [box setSharedObservers:nil];
      box.text = @"e";
      event(class_state(box));
      return events_taken();
    });
    isolated("shared", "initial-option", ^{
      NSKeyValueSharedObservers *const observers =
          [[NSKeyValueSharedObservers alloc] initWithObservableClass:[Box class]];
      Watcher *const one = watcher(@"1");
      [observers addSharedObserver:one
                            forKey:@"text"
                           options:all_options | NSKeyValueObservingOptionInitial
                           context:NULL];
      Box *const box = [Box new];
      [box setSharedObservers:[observers snapshot]];
      event(@"|");
      box.text = @"x";
      return events_taken();
    });
    isolated("shared", "removal-of-shared", ^{
      NSKeyValueSharedObservers *const observers =
          [[NSKeyValueSharedObservers alloc] initWithObservableClass:[Box class]];
      Watcher *const one = watcher(@"1");
      [observers addSharedObserver:one forKey:@"text" options:0 context:NULL];
      Box *const box = [Box new];
      [box setSharedObservers:[observers snapshot]];
      [box removeObserver:one forKeyPath:@"text"];
      box.text = @"x";
      return events_taken();
    });
    isolated("shared", "added-after-snapshot", ^{
      NSKeyValueSharedObservers *const observers =
          [[NSKeyValueSharedObservers alloc] initWithObservableClass:[Box class]];
      Watcher *const one = watcher(@"1");
      Watcher *const late = watcher(@"late");
      [observers addSharedObserver:one forKey:@"text" options:0 context:NULL];
      NSKeyValueSharedObserversSnapshot *const snapshot = [observers snapshot];
      [observers addSharedObserver:late forKey:@"text" options:0 context:NULL];
      Box *const box = [Box new];
      [box setSharedObservers:snapshot];
      box.text = @"x";
      return events_taken();
    });
    isolated("shared", "other-class", ^{
      NSKeyValueSharedObservers *const observers =
          [[NSKeyValueSharedObservers alloc] initWithObservableClass:[Box class]];
      [observers addSharedObserver:watcher(@"") forKey:@"text" options:0 context:NULL];
      [[Manual new] setSharedObservers:[observers snapshot]];
      return @"done";
    });
    isolated("shared", "subclass", ^{
      NSKeyValueSharedObservers *const observers =
          [[NSKeyValueSharedObservers alloc] initWithObservableClass:[Box class]];
      [observers addSharedObserver:watcher(@"") forKey:@"text" options:0 context:NULL];
      [[SubBox new] setSharedObservers:[observers snapshot]];
      return @"done";
    });
    isolated("shared", "computed-key", ^{
      NSKeyValueSharedObservers *const observers =
          [[NSKeyValueSharedObservers alloc] initWithObservableClass:[Box class]];
      [observers addSharedObserver:watcher(@"") forKey:@"full" options:0 context:NULL];
      return @"done";
    });
    isolated("shared", "nested-key", ^{
      NSKeyValueSharedObservers *const observers =
          [[NSKeyValueSharedObservers alloc] initWithObservableClass:[Box class]];
      [observers addSharedObserver:watcher(@"") forKey:@"next.text" options:0 context:NULL];
      return @"done";
    });
    isolated("shared", "nil-class", ^{
      return shown([[NSKeyValueSharedObservers alloc] initWithObservableClass:nothing]);
    });
    isolated("shared", "observer-retained", ^{
      NSKeyValueSharedObservers *const observers =
          [[NSKeyValueSharedObservers alloc] initWithObservableClass:[Box class]];
      __weak Watcher *weak;
      @autoreleasepool {
          Watcher *const one = watcher(@"1");
          weak = one;
          [observers addSharedObserver:one forKey:@"text" options:0 context:NULL];
      }
      return [NSString stringWithFormat:@"alive=%d", weak != nil];
    });
    isolated("shared", "empty-snapshot", ^{
      NSKeyValueSharedObservers *const observers =
          [[NSKeyValueSharedObservers alloc] initWithObservableClass:[Box class]];
      Box *const box = [Box new];
      [box setSharedObservers:[observers snapshot]];
      box.text = @"x";
      return class_state(box);
    });
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        events = [NSMutableArray array];
        if (!enter_isolated(argc, argv)) {
            describe_class("NSKeyValueSharedObservers");
            describe_class("NSKeyValueSharedObserversSnapshot");
        }
        probe_options();
        probe_typed();
        probe_automatic();
        probe_manual();
        probe_dependent();
        probe_paths();
        probe_to_many();
        probe_registration();
        probe_classes();
        probe_lifetime();
        probe_threads();
        probe_shared();
    }
    return 0;
}
