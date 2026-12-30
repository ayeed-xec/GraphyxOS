// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "../f2.h"
#include "accessors.h"

static void order_of_getters(const char *name, NSArray *candidates)
{
    child("get-order", name, ^{
      NSMutableArray *const left = [candidates mutableCopy];
      NSMutableArray *const order = [NSMutableArray array];
      while ([left count] != 0) {
          Holder *const holder = holder_with(left);
          NSString *winner;
          @try {
              winner = [holder valueForKey:@"item"];
          }
          @catch (NSException *exception) {
              [order addObject:[exception name]];
              break;
          }
          [order addObject:winner];
          if (![left containsObject:winner])
              break;
          [left removeObject:winner];
      }
      return [NSString stringWithFormat:@"%@ never=%@", [order componentsJoinedByString:@" "],
                                        [left componentsJoinedByString:@","]];
    });
}

static void order_of_setters(const char *name, NSArray *candidates)
{
    child("set-order", name, ^{
      NSMutableArray *const left = [candidates mutableCopy];
      NSMutableArray *const order = [NSMutableArray array];
      while ([left count] != 0) {
          Holder *const holder = holder_with(left);
          NSString *winner = nil;
          @try {
              [holder setValue:@"new" forKey:@"item"];
          }
          @catch (NSException *exception) {
              [order addObject:[exception name]];
              break;
          }
          if ([events count] != 0) {
              winner = events_taken();
          }
          else {
              for (NSString *candidate in left)
                  if ([candidate hasPrefix:@"ivar:"] &&
                      [ivar_value(holder, candidate) isEqual:@"new"])
                      winner = candidate;
          }
          [order addObject:winner != nil ? winner : @"nothing"];
          if (winner == nil || ![left containsObject:winner])
              break;
          [left removeObject:winner];
      }
      return [NSString stringWithFormat:@"%@ never=%@", [order componentsJoinedByString:@" "],
                                        [left componentsJoinedByString:@","]];
    });
}

static void probe_orders(void)
{
    NSArray *const getters = @[
        @"isItem", @"item", @"_isItem", @"_item", @"_getItem", @"getItem", @"ivar:isItem",
        @"ivar:item", @"ivar:_isItem", @"ivar:_item", @"ivar:__item", @"ivar:item_"
    ];
    NSArray *const setters = @[
        @"_setIsItem:", @"setIsItem:", @"_setItem:", @"setItem:", @"ivar:isItem", @"ivar:item",
        @"ivar:_isItem", @"ivar:_item", @"ivar:__item"
    ];

    order_of_getters("all", getters);
    order_of_getters("no-direct-ivars", [getters arrayByAddingObject:@"no-ivars"]);
    order_of_setters("all", setters);
    order_of_setters("no-direct-ivars", [setters arrayByAddingObject:@"no-ivars"]);
    child("direct-ivars", "default", ^{
      return [NSString stringWithFormat:@"%d", [NSObject accessInstanceVariablesDirectly]];
    });
}

static void collection(const char *name, NSArray *names)
{
    child("collection-get", name, ^{
      Holder *const holder = holder_with(names);
      id const value = [holder valueForKey:@"items"];
      NSString *const got = events_taken();
      return [NSString stringWithFormat:@"%s array=%d set=%d ordered=%d calls=%@", kind(value),
                                        [value isKindOfClass:[NSArray class]],
                                        [value isKindOfClass:[NSSet class]],
                                        [value isKindOfClass:[NSOrderedSet class]], got];
    });
}

static void probe_proxy_classes(void)
{
    static const char *const names[] = {
        "NSKeyValueArray",
        "NSKeyValueSet",
        "NSKeyValueOrderedSet",
        "NSKeyValueFastMutableArray1",
        "NSKeyValueFastMutableArray2",
        "NSKeyValueSlowMutableArray",
        "NSKeyValueIvarMutableArray",
        "NSKeyValueNotifyingMutableArray",
        "NSKeyValueFastMutableSet1",
        "NSKeyValueSlowMutableSet",
        "NSKeyValueIvarMutableSet",
        "NSKeyValueNotifyingMutableSet",
        "NSKeyValueFastMutableOrderedSet1",
        "NSKeyValueSlowMutableOrderedSet",
        "NSKeyValueIvarMutableOrderedSet",
        "NSKeyValueNotifyingMutableOrderedSet",
    };

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        describe_class(names[i]);
}

static void probe_collections(void)
{
    collection("count-objectIn", @[ @"countOfItems", @"objectInItemsAtIndex:" ]);
    collection("count-atIndexes", @[ @"countOfItems", @"itemsAtIndexes:" ]);
    collection("count-only", @[ @"countOfItems" ]);
    collection("objectIn-only", @[ @"objectInItemsAtIndex:" ]);
    collection("count-indexIn-objectIn",
               @[ @"countOfItems", @"indexInItemsOfObject:", @"objectInItemsAtIndex:" ]);
    collection("count-indexIn-atIndexes",
               @[ @"countOfItems", @"indexInItemsOfObject:", @"itemsAtIndexes:" ]);
    collection("count-enumerator-member",
               @[ @"countOfItems", @"enumeratorOfItems", @"memberOfItems:" ]);
    collection("count-enumerator", @[ @"countOfItems", @"enumeratorOfItems" ]);
    collection(
        "array-and-set",
        @[ @"countOfItems", @"objectInItemsAtIndex:", @"enumeratorOfItems", @"memberOfItems:" ]);
    collection("everything", @[
        @"countOfItems", @"objectInItemsAtIndex:", @"itemsAtIndexes:", @"indexInItemsOfObject:",
        @"enumeratorOfItems", @"memberOfItems:", @"getItems:range:"
    ]);
    collection("array-and-ivar", @[ @"countOfItems", @"objectInItemsAtIndex:", @"ivar:_items" ]);
    collection("array-and-items", @[ @"countOfItems", @"objectInItemsAtIndex:", @"items" ]);
    collection("array-and-underscore-items",
               @[ @"countOfItems", @"objectInItemsAtIndex:", @"_items" ]);

    for (int form = 0; form < 4; form++) {
        static const char *const names[] = {"objectIn", "atIndexes", "both", "both-and-range"};
        child("array-proxy", names[form], ^{
          NSMutableArray *const accessors = [NSMutableArray arrayWithObject:@"countOfItems"];
          if (form != 1)
              [accessors addObject:@"objectInItemsAtIndex:"];
          if (form != 0)
              [accessors addObject:@"itemsAtIndexes:"];
          if (form == 3)
              [accessors addObject:@"getItems:range:"];
          Holder *const holder = holder_with(accessors);
          NSArray *const proxy = [holder valueForKey:@"items"];
          NSMutableString *const text = [NSMutableString string];
          __unsafe_unretained id buffer[3];
          (void)events_taken();
          (void)[proxy count];
          [text appendFormat:@"count:%@", events_taken()];
          (void)[proxy objectAtIndex:1];
          [text appendFormat:@" objectAtIndex:%@", events_taken()];
          (void)[proxy objectsAtIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)]];
          [text appendFormat:@" objectsAtIndexes:%@", events_taken()];
          [proxy getObjects:buffer range:NSMakeRange(0, 3)];
          [text appendFormat:@" getObjects:%@", events_taken()];
          (void)[proxy indexOfObject:@"b"];
          [text appendFormat:@" indexOfObject:%@", events_taken()];
          (void)[proxy lastObject];
          [text appendFormat:@" lastObject:%@", events_taken()];
          for (id object in proxy)
              (void)object;
          [text appendFormat:@" for-in:%@", events_taken()];
          [text appendFormat:@" copy:%s", kind([proxy copy])];
          return text;
        });
    }
    child("array-proxy", "bounds", ^{
      Holder *const holder = holder_with(@[ @"countOfItems", @"objectInItemsAtIndex:" ]);
      return shown([[holder valueForKey:@"items"] objectAtIndex:9]);
    });
    child("array-proxy", "same-proxy-twice", ^{
      Holder *const holder = holder_with(@[ @"countOfItems", @"objectInItemsAtIndex:" ]);
      return
          [NSString stringWithFormat:@"same=%d equal-to-array=%d",
                                     [holder valueForKey:@"items"] == [holder valueForKey:@"items"],
                                     [[holder valueForKey:@"items"] isEqual:@[ @"a", @"b", @"c" ]]];
    });
    child("set-proxy", "calls", ^{
      Holder *const holder =
          holder_with(@[ @"countOfItems", @"enumeratorOfItems", @"memberOfItems:" ]);
      NSSet *const proxy = [holder valueForKey:@"items"];
      NSMutableString *const text = [NSMutableString string];
      (void)events_taken();
      (void)[proxy count];
      [text appendFormat:@"count:%@", events_taken()];
      (void)[proxy member:@"a"];
      [text appendFormat:@" member:%@", events_taken()];
      (void)[proxy objectEnumerator];
      [text appendFormat:@" enumerator:%@", events_taken()];
      return text;
    });
}

static void change_array(const char *name, NSArray *names)
{
    child("mutable-array", name, ^{
      Holder *const holder = holder_with(names);
      NSMutableString *const text = [NSMutableString string];
      NSMutableArray *const proxy = [holder mutableArrayValueForKey:@"items"];
      void (^const step)(NSString *, void (^)(void)) = ^(NSString *label, void (^body)(void)) {
        @try {
            body();
            [text appendFormat:@" %@:%@", label, events_taken()];
        }
        @catch (NSException *exception) {
            [text appendFormat:@" %@:%@raised(%@: %@)", label, events_taken(), [exception name],
                               [exception reason]];
        }
      };
      [text appendFormat:@"%s made:%@", kind(proxy), events_taken()];
      step(@"count", ^{
        (void)[proxy count];
      });
      step(@"add", ^{
        [proxy addObject:@"x"];
      });
      step(@"insert", ^{
        [proxy insertObject:@"y" atIndex:0];
      });
      step(@"insertMany", ^{
        [proxy insertObjects:@[ @"m", @"n" ]
                   atIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)]];
      });
      step(@"addMany", ^{
        [proxy addObjectsFromArray:@[ @"p", @"q" ]];
      });
      step(@"replace", ^{
        [proxy replaceObjectAtIndex:0 withObject:@"z"];
      });
      step(@"replaceMany", ^{
        [proxy replaceObjectsAtIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)]
                           withObjects:@[ @"r", @"s" ]];
      });
      step(@"exchange", ^{
        [proxy exchangeObjectAtIndex:0 withObjectAtIndex:1];
      });
      step(@"removeAt", ^{
        [proxy removeObjectAtIndex:0];
      });
      step(@"removeMany", ^{
        [proxy removeObjectsAtIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)]];
      });
      step(@"removeLast", ^{
        [proxy removeLastObject];
      });
      step(@"removeObject", ^{
        [proxy removeObject:@"b"];
      });
      step(@"setArray", ^{
        [proxy setArray:@[ @"1", @"2" ]];
      });
      step(@"removeAll", ^{
        [proxy removeAllObjects];
      });
      return text;
    });
}

static void change_set(const char *name, NSArray *names, BOOL ordered)
{
    child(ordered ? "mutable-ordered-set" : "mutable-set", name, ^{
      Holder *const holder = holder_with(names);
      NSMutableString *const text = [NSMutableString string];
      id const proxy = ordered ? (id)[holder mutableOrderedSetValueForKey:@"items"]
                               : (id)[holder mutableSetValueForKey:@"items"];
      void (^const step)(NSString *, void (^)(void)) = ^(NSString *label, void (^body)(void)) {
        @try {
            body();
            [text appendFormat:@" %@:%@", label, events_taken()];
        }
        @catch (NSException *exception) {
            [text appendFormat:@" %@:%@raised(%@: %@)", label, events_taken(), [exception name],
                               [exception reason]];
        }
      };
      [text appendFormat:@"%s made:%@", kind(proxy), events_taken()];
      step(@"count", ^{
        (void)[proxy count];
      });
      step(@"add", ^{
        [proxy addObject:@"x"];
      });
      step(@"add-present", ^{
        [proxy addObject:@"x"];
      });
      step(@"addMany", ^{
        [proxy addObjectsFromArray:@[ @"p", @"q" ]];
      });
      step(@"union", ^{
        [proxy unionSet:[NSSet setWithObject:@"u"]];
      });
      step(@"minus", ^{
        [proxy minusSet:[NSSet setWithObject:@"u"]];
      });
      step(@"intersect", ^{
        [proxy intersectSet:[NSSet setWithObjects:@"x", @"a", nil]];
      });
      step(@"remove", ^{
        [proxy removeObject:@"x"];
      });
      step(@"remove-absent", ^{
        [proxy removeObject:@"never"];
      });
      if (!ordered)
          step(@"setSet", ^{
            [proxy setSet:[NSSet setWithObject:@"1"]];
          });
      step(@"removeAll", ^{
        [proxy removeAllObjects];
      });
      return text;
    });
}

static void probe_mutable_proxies(void)
{
    NSArray *const reading = @[ @"countOfItems", @"objectInItemsAtIndex:" ];
    NSArray *const set_reading = @[ @"countOfItems", @"enumeratorOfItems", @"memberOfItems:" ];
    NSArray *const ordered_reading =
        @[ @"countOfItems", @"objectInItemsAtIndex:", @"indexInItemsOfObject:" ];

    change_array("one-by-one", [reading arrayByAddingObjectsFromArray:@[
                     @"insertObject:inItemsAtIndex:", @"removeObjectFromItemsAtIndex:"
                 ]]);
    change_array("one-by-one-and-replace", [reading arrayByAddingObjectsFromArray:@[
                     @"insertObject:inItemsAtIndex:", @"removeObjectFromItemsAtIndex:",
                     @"replaceObjectInItemsAtIndex:withObject:"
                 ]]);
    change_array("by-indexes", [reading arrayByAddingObjectsFromArray:@[
                     @"insertItems:atIndexes:", @"removeItemsAtIndexes:"
                 ]]);
    change_array(
        "by-indexes-and-replace", [reading arrayByAddingObjectsFromArray:@[
            @"insertItems:atIndexes:", @"removeItemsAtIndexes:", @"replaceItemsAtIndexes:withItems:"
        ]]);
    change_array("both-forms", [reading arrayByAddingObjectsFromArray:@[
                     @"insertObject:inItemsAtIndex:", @"removeObjectFromItemsAtIndex:",
                     @"replaceObjectInItemsAtIndex:withObject:", @"insertItems:atIndexes:",
                     @"removeItemsAtIndexes:", @"replaceItemsAtIndexes:withItems:"
                 ]]);
    change_array("insert-only-and-setter",
                 @[ @"items", @"insertObject:inItemsAtIndex:", @"setItems:" ]);
    change_array("setter", @[ @"items", @"setItems:" ]);
    change_array("setter-and-indexed", @[
        @"items", @"setItems:", @"insertObject:inItemsAtIndex:", @"removeObjectFromItemsAtIndex:"
    ]);
    change_array("underscore-setter", @[ @"items", @"_setItems:" ]);
    change_array("ivar", @[ @"ivar:_items" ]);
    change_array("ivar-without-access", @[ @"ivar:_items", @"no-ivars" ]);
    change_array("getter-only", @[ @"items" ]);
    change_array("nothing", @[]);

    change_set(
        "objects",
        [set_reading arrayByAddingObjectsFromArray:@[ @"addItemsObject:", @"removeItemsObject:" ]],
        NO);
    change_set("sets",
               [set_reading arrayByAddingObjectsFromArray:@[ @"addItems:", @"removeItems:" ]], NO);
    change_set("all", [set_reading arrayByAddingObjectsFromArray:@[
                   @"addItemsObject:", @"removeItemsObject:", @"addItems:", @"removeItems:",
                   @"intersectItems:", @"setItems:"
               ]],
               NO);
    change_set("add-only-and-setter", @[ @"itemSet", @"addItemsObject:", @"setItems:" ], NO);
    change_set("setter", @[ @"itemSet", @"setItems:" ], NO);
    change_set("ivar", @[ @"ivar:_items" ], NO);
    change_set("nothing", @[], NO);

    change_set("one-by-one", [ordered_reading arrayByAddingObjectsFromArray:@[
                   @"insertObject:inItemsAtIndex:", @"removeObjectFromItemsAtIndex:"
               ]],
               YES);
    change_set(
        "by-indexes",
        [ordered_reading
            arrayByAddingObjectsFromArray:@[ @"insertItems:atIndexes:", @"removeItemsAtIndexes:" ]],
        YES);
    change_set("setter", @[ @"itemOrdered", @"setItems:" ], YES);
    change_set("ivar", @[ @"ivar:_items" ], YES);
    change_set("nothing", @[], YES);

    child("mutable-array", "nil-value-with-setter", ^{
      Holder *const holder = holder_with(@[ @"items", @"setItems:" ]);
      holder.backing = nil;
      NSMutableArray *const proxy = [holder mutableArrayValueForKey:@"items"];
      event([NSString stringWithFormat:@"count=%lu", (unsigned long)[proxy count]]);
      [proxy addObject:@"x"];
      event([NSString stringWithFormat:@"now=%lu", (unsigned long)[holder.backing count]]);
      return events_taken();
    });
    child("mutable-array", "nil-ivar", ^{
      Plain *const plain = [Plain new];
      NSMutableArray *const proxy = [plain mutableArrayValueForKey:@"list"];
      [proxy addObject:@"x"];
      return shown([plain valueForKey:@"list"]);
    });
    child("mutable-array", "immutable-in-ivar", ^{
      Plain *const plain = [Plain new];
      [plain setValue:@[ @"a" ] forKey:@"list"];
      NSMutableArray *const proxy = [plain mutableArrayValueForKey:@"list"];
      [proxy addObject:@"x"];
      return shown([plain valueForKey:@"list"]);
    });
    child("mutable-array", "retains-owner", ^{
      __weak Holder *weak;
      NSMutableArray *proxy;
      @autoreleasepool {
          Holder *const holder = holder_with(@[ @"items", @"setItems:" ]);
          weak = holder;
          proxy = [holder mutableArrayValueForKey:@"items"];
      }
      return [NSString stringWithFormat:@"owner-alive=%d proxy=%d", weak != nil, proxy != nil];
    });
    child("mutable-array", "same-proxy-twice", ^{
      Holder *const holder = holder_with(@[ @"items", @"setItems:" ]);
      return [NSString stringWithFormat:@"%d", [holder mutableArrayValueForKey:@"items"] ==
                                                   [holder mutableArrayValueForKey:@"items"]];
    });
    child("mutable-array", "key-path", ^{
      Plain *const outer = [Plain new];
      Plain *const inner = [Plain new];
      outer.next = inner;
      [[outer mutableArrayValueForKeyPath:@"next.list"] addObject:@"x"];
      event(shown([inner valueForKey:@"list"]));
      outer.next = nil;
      id const none = [outer mutableArrayValueForKeyPath:@"next.list"];
      event([NSString stringWithFormat:@"nil-middle=%s", kind(none)]);
      return events_taken();
    });
}

static void probe_types(void)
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
        for (int form = 0; form < 2; form++) {
            NSString *const key = keys[i];
            Class const class = form == 0 ? [Typed class] : [TypedIvars class];
            child(form == 0 ? "type-get" : "type-get-ivar", text_of(key), ^{
              id const value = [[class new] valueForKey:key];
              const char *const type =
                  [value isKindOfClass:[NSValue class]] ? [value objCType] : "-";
              BOOL const plain_text = [value isKindOfClass:[NSNumber class]];
              return [NSString stringWithFormat:@"%s type=%s value=%@", kind(value), type,
                                                plain_text ? value : @"-"];
            });
            child(form == 0 ? "type-set-nil" : "type-set-nil-ivar", text_of(key), ^{
              id const object = [class new];
              [object setValue:nil forKey:key];
              return [NSString stringWithFormat:@"set %s", kind([object valueForKey:key])];
            });
            child(form == 0 ? "type-set-same" : "type-set-same-ivar", text_of(key), ^{
              id const object = [class new];
              id const value = [object valueForKey:key];
              [object setValue:value forKey:key];
              return [NSString
                  stringWithFormat:@"equal=%d", value == [object valueForKey:key] ||
                                                    [value isEqual:[object valueForKey:key]]];
            });
            if (i < 15) {
                child(form == 0 ? "type-set-number" : "type-set-number-ivar", text_of(key), ^{
                  id const object = [class new];
                  NSMutableArray *const got = [NSMutableArray array];
                  for (NSNumber *number in @[ @3.75, @-1, @300, @70000, @YES ]) {
                      [object setValue:number forKey:key];
                      [got addObject:[[object valueForKey:key] description]];
                  }
                  return [got componentsJoinedByString:@","];
                });
                child(form == 0 ? "type-set-string" : "type-set-string-ivar", text_of(key), ^{
                  id const object = [class new];
                  [object setValue:@"12" forKey:key];
                  return [[object valueForKey:key] description];
                });
            }
        }
    }
    child("type-set-wrong", "object-into-int", ^{
      [[Typed new] setValue:[NSObject new] forKey:@"aInt"];
      return @"done";
    });
    child("type-set-wrong", "value-into-int", ^{
      [[Typed new] setValue:[NSValue valueWithRange:NSMakeRange(1, 2)] forKey:@"aInt"];
      return @"done";
    });
    child("type-set-wrong", "range-into-point", ^{
      Typed *const typed = [Typed new];
      [typed setValue:[NSValue valueWithRange:NSMakeRange(1, 2)] forKey:@"aPoint"];
      return @"done";
    });
    child("type-set-wrong", "range-into-rect", ^{
      Typed *const typed = [Typed new];
      [typed setValue:[NSValue valueWithRange:NSMakeRange(1, 2)] forKey:@"aRect"];
      return @"done";
    });
    child("type-set-wrong", "number-into-point", ^{
      [[Typed new] setValue:@5 forKey:@"aPoint"];
      return @"done";
    });
    child("type-set-wrong", "string-into-custom", ^{
      [[Typed new] setValue:@"x" forKey:@"aCustom"];
      return @"done";
    });
    child("type-set-wrong", "null-into-int", ^{
      [[Typed new] setValue:[NSNull null] forKey:@"aInt"];
      return @"done";
    });
}

static void probe_keys(void)
{
    static NSString *const keys[] = {@"missing",   @"",       @" ",     @"a b",
                                     @"1",         @"_plain", @"Plain", @"\u00e9",
                                     @"next.text", @"@count", @"@",     @"text:"};

    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        char name[60];
        snprintf(name, sizeof(name), "\"%s\"", text_of(keys[i]));
        child("undefined-get", name, ^{
          return shown([[Plain new] valueForKey:keys[i]]);
        });
        child("undefined-set", name, ^{
          [[Plain new] setValue:@"v" forKey:keys[i]];
          return @"done";
        });
    }
    child("undefined-get", "nil", ^{
      return shown([[Plain new] valueForKey:nothing]);
    });
    child("undefined-set", "nil", ^{
      [[Plain new] setValue:@"v" forKey:nothing];
      return @"done";
    });
    child("undefined-get", "nil-key-path", ^{
      return shown([[Plain new] valueForKeyPath:nothing]);
    });
    child("undefined-get", "user-info", ^{
      Plain *const plain = [Plain new];
      @try {
          [plain valueForKey:@"missing"];
      }
      @catch (NSException *exception) {
          NSDictionary *const info = [exception userInfo];
          return [NSString
              stringWithFormat:@"name=%@ constant=%d count=%lu target=%d key=%@", [exception name],
                               [[exception name] isEqualToString:NSUndefinedKeyException],
                               (unsigned long)[info count],
                               info[@"NSTargetObjectUserInfoKey"] == plain,
                               info[@"NSUnknownUserInfoKey"]];
      }
      return @"none";
    });
    child("undefined-get", "retained-description", ^{
      return shown([[Described new] valueForKey:@"missing"]);
    });
    child("undefined-get", "class-object", ^{
      return shown([(id)[Plain class] valueForKey:@"missing"]);
    });
    child("undefined-get", "class-object-method", ^{
      return shown([(id)[Plain class] valueForKey:@"classText"]);
    });
    child("undefined-get", "override", ^{
      Lenient *const lenient = [Lenient new];
      event(shown([lenient valueForKey:@"any"]));
      [lenient setValue:@"v" forKey:@"any"];
      [lenient setValue:nil forKey:@"number"];
      return events_taken();
    });
    child("getter-form", "void-getter", ^{
      return shown([[Odd new] valueForKey:@"nothingAtAll"]);
    });
    child("getter-form", "getter-with-argument", ^{
      return shown([[Odd new] valueForKey:@"withArgument"]);
    });
    child("getter-form", "setter-returning-value", ^{
      Odd *const odd = [Odd new];
      [odd setValue:@5 forKey:@"returning"];
      return events_taken();
    });
    child("getter-form", "setter-with-two-arguments", ^{
      [[Odd new] setValue:@5 forKey:@"two"];
      return events_taken();
    });
    child("getter-form", "class-method-only", ^{
      return shown([[Odd new] valueForKey:@"classOnly"]);
    });
    child("getter-form", "forwarded-only", ^{
      return shown([[Odd new] valueForKey:@"forwarded"]);
    });
    child("self", "object", ^{
      Plain *const plain = [Plain new];
      return [NSString stringWithFormat:@"%d", [plain valueForKey:@"self"] == plain];
    });
    child("self", "array", ^{
      return shown([@[ @1, @2 ] valueForKey:@"self"]);
    });
    child("self", "set-self", ^{
      [[Plain new] setValue:@1 forKey:@"self"];
      return @"done";
    });
    child("self", "class", ^{
      return shown([[Plain new] valueForKey:@"class"]);
    });
    child("self", "string-length", ^{
      return shown([@"four" valueForKey:@"length"]);
    });
    child("self", "null", ^{
      return shown([[NSNull null] valueForKey:@"text"]);
    });
}

static void probe_paths(void)
{
    static NSString *const paths[] = {
        @"next.next.text", @"next.none.text", @"none.text",    @"",           @".", @"next.",
        @".next",          @"next..text",     @"next.missing", @"text.length"};

    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        char name[60];
        snprintf(name, sizeof(name), "\"%s\"", text_of(paths[i]));
        child("path-get", name, ^{
          return shown([linked() valueForKeyPath:paths[i]]);
        });
        child("path-set", name, ^{
          Plain *const plain = linked();
          [plain setValue:@"v" forKeyPath:paths[i]];
          return [NSString stringWithFormat:@"text=%@", plain.next.next.text];
        });
    }
    child("path-get", "through-override", ^{
      Lenient *const lenient = [Lenient new];
      event(shown([lenient valueForKeyPath:@"any.uppercaseString"]));
      return events_taken();
    });
    child("validate", "no-method", ^{
      id value = @"v";
      NSError *error = nil;
      BOOL const good = [[Plain new] validateValue:&value forKey:@"text" error:&error];
      return [NSString stringWithFormat:@"%d", good];
    });
    child("validate", "missing-key", ^{
      id value = @"v";
      NSError *error = nil;
      BOOL const good = [[Plain new] validateValue:&value forKey:@"missing" error:&error];
      return [NSString stringWithFormat:@"%d", good];
    });
    child("validate", "accepts-and-replaces", ^{
      id value = @"low";
      NSError *error = nil;
      BOOL const good = [[Checked new] validateValue:&value forKey:@"name" error:&error];
      return [NSString stringWithFormat:@"%d value=%@", good, value];
    });
    child("validate", "rejects", ^{
      id value = @"";
      NSError *error = nil;
      BOOL const good = [[Checked new] validateValue:&value forKey:@"name" error:&error];
      return [NSString stringWithFormat:@"%d error=%@", good, [error domain]];
    });
    child("validate", "nil-value", ^{
      id value = nil;
      NSError *error = nil;
      BOOL const good = [[Checked new] validateValue:&value forKey:@"name" error:&error];
      return [NSString stringWithFormat:@"%d value=%s %@", good, kind(value), events_taken()];
    });
    child("validate", "scalar-is-boxed", ^{
      id value = @7;
      NSError *error = nil;
      BOOL const good = [[Checked new] validateValue:&value forKey:@"total" error:&error];
      return [NSString stringWithFormat:@"%d %@", good, events_taken()];
    });
    child("validate", "key-path", ^{
      Plain *const plain = [Plain new];
      plain.other = [Checked new];
      id value = @"low";
      NSError *error = nil;
      BOOL const good = [plain validateValue:&value forKeyPath:@"other.name" error:&error];
      return [NSString stringWithFormat:@"%d value=%@", good, value];
    });
    child("validate", "not-called-by-set", ^{
      [[Checked new] setValue:@"" forKey:@"name"];
      return events_taken();
    });
    child("validate", "NULL-pointer", ^{
      __autoreleasing id *volatile none = NULL;
      NSError *error = nil;
      return [NSString stringWithFormat:@"%d", [[Checked new] validateValue:none
                                                                     forKey:@"name"
                                                                      error:&error]];
    });
    child("validate", "nil-key", ^{
      id value = @"v";
      NSError *error = nil;
      return [NSString stringWithFormat:@"%d", [[Plain new] validateValue:&value
                                                                   forKey:nothing
                                                                    error:&error]];
    });
}

static NSArray *people(void)
{
    NSMutableArray *const list = [NSMutableArray array];
    static double const values[] = {3, 1.5, 2, 3};

    for (int i = 0; i < 4; i++) {
        Plain *const plain = [Plain new];
        plain.number = @(values[i]);
        plain.text = [NSString stringWithFormat:@"t%d", i % 3];
        plain.other = @[ @(i), @(i + 1) ];
        [list addObject:plain];
    }
    return list;
}

static NSString *sorted(id value)
{
    if ([value isKindOfClass:[NSArray class]] || [value isKindOfClass:[NSSet class]]) {
        NSArray *const items = [[value valueForKey:@"description"] isKindOfClass:[NSSet class]]
                                   ? [[value valueForKey:@"description"] allObjects]
                                   : [value valueForKey:@"description"];
        return [NSString stringWithFormat:@"%s(%lu):%@", kind(value), (unsigned long)[value count],
                                          [[items sortedArrayUsingSelector:@selector(compare:)]
                                              componentsJoinedByString:@","]];
    }
    return shown(value);
}

static void numbers_on(const char *name, NSArray *numbers, NSString *path)
{
    child("operator-numbers", name, ^{
      return sorted([numbers valueForKeyPath:path]);
    });
}

static void operator_on(const char *check, id collection, NSString *path)
{
    child(check, text_of(path), ^{
      return sorted([collection valueForKeyPath:path]);
    });
}

static void probe_operators(void)
{
    NSArray *const constants = @[
        NSAverageKeyValueOperator, NSCountKeyValueOperator, NSDistinctUnionOfArraysKeyValueOperator,
        NSDistinctUnionOfObjectsKeyValueOperator, NSDistinctUnionOfSetsKeyValueOperator,
        NSMaximumKeyValueOperator, NSMinimumKeyValueOperator, NSSumKeyValueOperator,
        NSUnionOfArraysKeyValueOperator, NSUnionOfObjectsKeyValueOperator,
        NSUnionOfSetsKeyValueOperator
    ];
    NSArray *const paths = @[
        @"@count",
        @"@count.number",
        @"@sum.number",
        @"@avg.number",
        @"@min.number",
        @"@max.number",
        @"@min.text",
        @"@max.text",
        @"@sum.text",
        @"@unionOfObjects.number",
        @"@distinctUnionOfObjects.number",
        @"@unionOfArrays.other",
        @"@distinctUnionOfArrays.other",
        @"@distinctUnionOfSets.other",
        @"@unionOfSets.other",
        @"@unionOfArrays.number",
        @"@sum",
        @"@avg",
        @"@max",
        @"@unionOfObjects",
        @"@bogus",
        @"@bogus.number",
        @"@",
        @"@sum.missing",
        @"@count.missing",
        @"number.@count",
        @"@unionOfObjects.other.@count",
        @"@sum.other.@count",
        @"@max.number.stringValue"
    ];
    NSMutableArray *const mixed = [people() mutableCopy];

    ((Plain *)mixed[1]).number = nil;
    ((Plain *)mixed[1]).text = nil;
    ((Plain *)mixed[1]).other = nil;
    probe_note("operator-constants", "%s", text_of([constants componentsJoinedByString:@","]));
    for (NSString *path in paths) {
        operator_on("operator-array", people(), path);
        operator_on("operator-empty", @[], path);
        operator_on("operator-with-nil", mixed, path);
    }
    for (NSString *path in @[
             @"@count", @"@sum.number", @"@unionOfObjects.number",
             @"@distinctUnionOfObjects.number", @"@distinctUnionOfSets.other",
             @"@distinctUnionOfArrays.other", @"number"
         ]) {
        operator_on("operator-set", [NSSet setWithArray:people()], path);
        operator_on("operator-ordered-set", [NSOrderedSet orderedSetWithArray:people()], path);
    }
    child("operator-set", "sets-in-set", ^{
      Plain *const one = [Plain new];
      Plain *const two = [Plain new];
      one.other = [NSSet setWithObjects:@1, @2, nil];
      two.other = [NSSet setWithObjects:@2, @3, nil];
      return sorted(
          [[NSSet setWithObjects:one, two, nil] valueForKeyPath:@"@distinctUnionOfSets.other"]);
    });
    numbers_on("sum-integers", @[ @1, @2, @3 ], @"@sum.self");
    numbers_on("average-integers", @[ @1, @2 ], @"@avg.self");
    numbers_on("sum-doubles", @[ @0.1, @0.2 ], @"@sum.self");
    numbers_on("average-thirds", @[ @1, @1, @2 ], @"@avg.intValue");
    child("operator-numbers", "2^53+1-twice", ^{
      return sorted([@[ @((1LL << 53) + 1), @0 ] valueForKeyPath:@"@sum.self"]);
    });
    child("operator-numbers", "2^62-twice", ^{
      return sorted([@[ @(1LL << 62), @(1LL << 62) ] valueForKeyPath:@"@sum.self"]);
    });
    child("operator-numbers", "nan", ^{
      return sorted([@[ @(NAN), @1 ] valueForKeyPath:@"@sum.self"]);
    });
    child("operator-numbers", "infinity", ^{
      return sorted([@[ @(INFINITY), @1 ] valueForKeyPath:@"@sum.self"]);
    });
    child("operator-numbers", "decimals", ^{
      return sorted([@[
          [NSDecimalNumber decimalNumberWithString:@"0.1"],
          [NSDecimalNumber decimalNumberWithString:@"0.2"]
      ] valueForKeyPath:@"@sum.self"]);
    });
    child("operator-numbers", "strings", ^{
      return sorted([@[ @"1.5", @"2" ] valueForKeyPath:@"@sum.self"]);
    });
    child("operator-numbers", "null", ^{
      return sorted([@[ @1, [NSNull null] ] valueForKeyPath:@"@sum.self"]);
    });
    child("operator-numbers", "max-null", ^{
      return sorted([@[ @1, [NSNull null] ] valueForKeyPath:@"@max.self"]);
    });
    child("operator-numbers", "max-mixed", ^{
      return sorted([@[ @1, @"2" ] valueForKeyPath:@"@max.self"]);
    });
    child("operator-numbers", "min-of-equal-returns-first", ^{
      NSArray *const list = @[ @1, @1.0 ];
      return [NSString stringWithFormat:@"min=%d max=%d",
                                        [list valueForKeyPath:@"@min.self"] == list[0],
                                        [list valueForKeyPath:@"@max.self"] == list[0]];
    });
    child("operator-plain", "@count", ^{
      return sorted([[Plain new] valueForKeyPath:@"@count"]);
    });
    child("operator-plain", "@sum.number", ^{
      return sorted([[Plain new] valueForKeyPath:@"@sum.number"]);
    });
    child("operator-custom", "own-method", ^{
      return sorted([@[ @4, @5 ] valueForKeyPath:@"@halfOfAll.self"]);
    });
}

static void probe_containers(void)
{
    child("dictionary", "with-values", ^{
      Plain *const plain = [Plain new];
      plain.text = @"t";
      NSDictionary *const values = [plain dictionaryWithValuesForKeys:@[ @"text", @"number" ]];
      return
          [NSString stringWithFormat:@"count=%lu text=%@ number=%s", (unsigned long)[values count],
                                     values[@"text"], kind(values[@"number"])];
    });
    child("dictionary", "with-values-missing", ^{
      return shown([[Plain new] dictionaryWithValuesForKeys:@[ @"missing" ]]);
    });
    child("dictionary", "with-values-nil", ^{
      return shown([[Plain new] dictionaryWithValuesForKeys:nothing]);
    });
    child("dictionary", "set-values", ^{
      Plain *const plain = [Plain new];
      plain.number = @1;
      [plain setValuesForKeysWithDictionary:@{@"text" : @"t", @"number" : [NSNull null]}];
      return [NSString stringWithFormat:@"text=%@ number=%s", plain.text, kind(plain.number)];
    });
    child("dictionary", "plain-key", ^{
      return shown([@{@"a" : @1} valueForKey:@"a"]);
    });
    child("dictionary", "missing-key", ^{
      return shown([@{@"a" : @1} valueForKey:@"b"]);
    });
    child("dictionary", "@count", ^{
      return shown([@{@"a" : @1} valueForKey:@"@count"]);
    });
    child("dictionary", "@allKeys", ^{
      return sorted([@{@"a" : @1} valueForKey:@"@allKeys"]);
    });
    child("dictionary", "@missing", ^{
      return shown([@{@"@missing" : @1} valueForKey:@"@missing"]);
    });
    child("dictionary", "count-entry", ^{
      return shown([@{@"count" : @"mine"} valueForKey:@"count"]);
    });
    child("dictionary", "count-without-entry", ^{
      return shown([@{} valueForKey:@"count"]);
    });
    child("dictionary", "path", ^{
      return shown([@{@"a" : @{@"b" : @2}} valueForKeyPath:@"a.b"]);
    });
    child("dictionary", "path-@count", ^{
      return shown([@{@"a" : @1, @"b" : @2} valueForKeyPath:@"@count"]);
    });
    child("dictionary", "path-@sum", ^{
      return shown([@{@"a" : @1, @"b" : @2} valueForKeyPath:@"@sum.self"]);
    });
    child("dictionary", "nil-key", ^{
      return shown([@{@"a" : @1} valueForKey:nothing]);
    });
    child("dictionary", "immutable-set", ^{
      [@{@"a" : @1} setValue:@2 forKey:@"a"];
      return @"done";
    });
    child("dictionary", "mutable-set", ^{
      NSMutableDictionary *const map = [@{@"a" : @1} mutableCopy];
      [map setValue:@2 forKey:@"b"];
      [map setValue:nil forKey:@"a"];
      [map setValue:nil forKey:@"never"];
      [map setValue:@3 forKey:@"@count"];
      return [[[map allKeys] sortedArrayUsingSelector:@selector(compare:)]
          componentsJoinedByString:@","];
    });
    child("dictionary", "mutable-set-path", ^{
      NSMutableDictionary *const map = [@{@"a" : [@{} mutableCopy]} mutableCopy];
      [map setValue:@2 forKeyPath:@"a.b"];
      [map setValue:@2 forKeyPath:@"c.d"];
      return [NSString stringWithFormat:@"%@ %s", [map valueForKeyPath:@"a.b"], kind(map[@"c"])];
    });
    child("dictionary", "mutable-set-nil-key", ^{
      [[NSMutableDictionary dictionary] setValue:@2 forKey:nothing];
      return @"done";
    });
    child("array", "valueForKey-with-nil", ^{
      Plain *const one = [Plain new];
      one.text = @"t";
      return shown([@[ one, [Plain new] ] valueForKey:@"text"]);
    });
    child("array", "valueForKey-empty", ^{
      return shown([@[] valueForKey:@"anything"]);
    });
    child("array", "valueForKey-@count", ^{
      return shown([@[ @1, @2 ] valueForKey:@"@count"]);
    });
    child("array", "valueForKey-count", ^{
      return shown([@[ @[ @1 ], @[] ] valueForKey:@"count"]);
    });
    child("array", "valueForKey-missing", ^{
      return shown([@[ [Plain new] ] valueForKey:@"missing"]);
    });
    child("array", "setValue", ^{
      NSArray *const list = @[ [Plain new], [Plain new] ];
      [list setValue:@"v" forKey:@"text"];
      return [[list valueForKey:@"text"] componentsJoinedByString:@","];
    });
    child("array", "nested-path", ^{
      return shown([@[ linked(), linked() ] valueForKeyPath:@"next.next.text"]);
    });
    child("set", "valueForKey-with-nil", ^{
      Plain *const one = [Plain new];
      one.text = @"t";
      return shown([[NSSet setWithObjects:one, [Plain new], nil] valueForKey:@"text"]);
    });
    child("set", "valueForKey-same-values", ^{
      Plain *const one = [Plain new];
      Plain *const two = [Plain new];
      one.text = two.text = @"t";
      return shown([[NSSet setWithObjects:one, two, nil] valueForKey:@"text"]);
    });
    child("set", "valueForKey-@count", ^{
      return shown([[NSSet setWithObject:@1] valueForKey:@"@count"]);
    });
    child("set", "setValue", ^{
      Plain *const one = [Plain new];
      [[NSSet setWithObject:one] setValue:@"v" forKey:@"text"];
      return one.text;
    });
    child("ordered-set", "valueForKey-with-nil", ^{
      Plain *const one = [Plain new];
      one.text = @"t";
      return shown(
          [[NSOrderedSet orderedSetWithObjects:one, [Plain new], nil] valueForKey:@"text"]);
    });
    child("ordered-set", "setValue", ^{
      Plain *const one = [Plain new];
      [[NSOrderedSet orderedSetWithObject:one] setValue:@"v" forKey:@"text"];
      return one.text;
    });
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        probe_enter(argc, argv);
        events = [NSMutableArray array];
        probe_proxy_classes();
        probe_orders();
        probe_collections();
        probe_mutable_proxies();
        probe_types();
        probe_keys();
        probe_paths();
        probe_operators();
        probe_containers();
    }
    return 0;
}
