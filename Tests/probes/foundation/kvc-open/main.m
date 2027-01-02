// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R248: what R68 left open about key-value coding: methods added after a key was first
// used, values of another size than the property, validation with an empty key, array
// operators from a category, names that start with "@", and the mutable proxies at their
// edges.

#import <Foundation/Foundation.h>
#import <objc/runtime.h>

#include "../../probe.h"

static const char *text_of(NSString *string)
{
    const char *const text = string != nil ? [string UTF8String] : NULL;

    return text != NULL ? text : "(null)";
}

static NSMutableArray *events;

static void event(NSString *text)
{
    [events addObject:text];
}

static NSString *taken(void)
{
    NSString *const text = events.count ? [events componentsJoinedByString:@" "] : @"-";

    [events removeAllObjects];
    return text;
}

// The check of the lines that show prints; set by question.
static const char *current;

static void show(const char *name, id (^body)(void))
{
    @try {
        id const value = body();
        probe_note(current, "case=%s value=<%s> calls=<%s>", name,
                   text_of([[value description] stringByReplacingOccurrencesOfString:@"\n"
                                                                          withString:@" "]),
                   text_of(taken()));
    }
    @catch (NSException *exception) {
        probe_note(current, "case=%s raised=%s reason=<%s> calls=<%s>", name,
                   text_of([exception name]), text_of([exception reason]), text_of(taken()));
    }
}

// Each question runs in its own process: a crash or a hang in one is a result and the
// others still print.
static void question(const char *check, void (^body)(void))
{
    int status = 0;

    fflush(stdout);
    alarm(30);
    pid_t const process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        alarm(10);
        current = check;
        @try {
            @autoreleasepool {
                events = [NSMutableArray new];
                body();
            }
        }
        @catch (NSException *exception) {
            probe_note(check, "case=outside raised=%s reason=<%s>", text_of([exception name]),
                       text_of([exception reason]));
        }
        fflush(stdout);
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) != 0)
        probe_note(check, "signal=%d", signal_of(status));
}

@interface Late : NSObject {
  @public
    id _stored;
}
- (id)_lower;
- (id)first;
- (id)second;
@end

@implementation Late
- (id)_lower
{
    return @"_lower";
}

- (id)first
{
    return @"first";
}

- (id)second
{
    return @"second";
}
@end

static id added(__unused id self, __unused SEL _cmd)
{
    return @"added";
}

static void added_set(__unused id self, __unused SEL _cmd, __unused id value)
{
    event(@"added-setter");
}

static NSUInteger added_count(__unused id self, __unused SEL _cmd)
{
    event(@"added-countOf");
    return 0;
}

static id added_object(__unused id self, __unused SEL _cmd, __unused NSUInteger i)
{
    return nil;
}

@interface Sized : NSObject
@property NSRect rect;
@property NSPoint point;
@property NSRange range;
@end

@implementation Sized
@end

@interface Checked : NSObject
@end

@implementation Checked
- (BOOL)validate:(__unused id *)value error:(__unused NSError **)error
{
    event(@"validate:error:");
    return YES;
}

- (void)refresh
{
    event(@"refresh");
}
@end

@interface NSArray (Mine)
@end

@implementation NSArray (Mine)
- (id)_mineForKeyPath:(__unused NSString *)path
{
    return @"_mineForKeyPath:";
}

- (id)mineForKeyPath:(__unused NSString *)path
{
    return @"mineForKeyPath:";
}

- (id)_mineForKey:(__unused NSString *)key
{
    return @"_mineForKey:";
}
@end

@interface Counted : NSObject {
  @public
    NSMutableArray *backing;
}
@end

@implementation Counted
- (NSUInteger)countOfItems
{
    event(@"countOf");
    return backing.count;
}

- (id)objectInItemsAtIndex:(NSUInteger)i
{
    event([NSString stringWithFormat:@"objectIn(%lu)", (unsigned long)i]);
    return backing[i];
}

- (NSUInteger)indexInItemsOfObject:(id)o
{
    event(@"indexIn");
    return [backing indexOfObject:o];
}

- (void)insertObject:(id)o inItemsAtIndex:(NSUInteger)i
{
    event([NSString stringWithFormat:@"insertObject(%lu)", (unsigned long)i]);
    [backing insertObject:o atIndex:i];
}

- (void)removeObjectFromItemsAtIndex:(NSUInteger)i
{
    event([NSString stringWithFormat:@"removeObjectFrom(%lu)", (unsigned long)i]);
    [backing removeObjectAtIndex:i];
}
@end

@interface Weakly : NSObject {
  @public
    __weak NSMutableArray *list;
}
@end

@implementation Weakly
@end

@interface Both : NSObject {
  @public
    NSMutableArray *_items;
}
@end

@implementation Both
- (id)items
{
    event(@"items");
    return _items;
}
@end

@interface BothNoDirect : Both
@end

@implementation BothNoDirect
+ (BOOL)accessInstanceVariablesDirectly
{
    return NO;
}
@end

@interface SetOnly : NSObject
@end

@implementation SetOnly
- (void)setItems:(__unused id)v
{
    event(@"setItems:");
}

- (id)valueForUndefinedKey:(__unused NSString *)key
{
    event(@"valueForUndefinedKey:");
    return [NSSet setWithObject:@"u"];
}
@end

@interface NilValue : NSObject
@end

@implementation NilValue
- (id)items
{
    return nil;
}

- (void)setItems:(__unused id)v
{
}
@end

static void cache_invalidation(void)
{
    Late *const late = [Late new];

    late->_stored = @"variable";
    show("nothing-before", ^id {
      return [late valueForKey:@"fresh"];
    });
    class_addMethod([Late class], sel_registerName("fresh"), (IMP)added, "@@:");
    show("nothing-after", ^id {
      return [late valueForKey:@"fresh"];
    });
    show("variable-before", ^id {
      return [late valueForKey:@"stored"];
    });
    class_addMethod([Late class], sel_registerName("stored"), (IMP)added, "@@:");
    show("variable-after", ^id {
      return [late valueForKey:@"stored"];
    });
    show("lower-before", ^id {
      return [late valueForKey:@"lower"];
    });
    class_addMethod([Late class], sel_registerName("lower"), (IMP)added, "@@:");
    show("lower-after", ^id {
      return [late valueForKey:@"lower"];
    });
    show("set-before", ^id {
      [late setValue:@"x" forKey:@"stored"];
      return late->_stored;
    });
    class_addMethod([Late class], sel_registerName("setStored:"), (IMP)added_set, "v@:@");
    show("set-after", ^id {
      [late setValue:@"y" forKey:@"stored"];
      return late->_stored;
    });
    show("exchange-before", ^id {
      return [late valueForKey:@"first"];
    });
    method_exchangeImplementations(class_getInstanceMethod([Late class], @selector(first)),
                                   class_getInstanceMethod([Late class], @selector(second)));
    show("exchange-after", ^id {
      return [late valueForKey:@"first"];
    });
    show("proxy-before", ^id {
      return NSStringFromClass([[late mutableArrayValueForKey:@"rows"] class]);
    });
    class_addMethod([Late class], sel_registerName("countOfRows"), (IMP)added_count, "Q@:");
    class_addMethod([Late class], sel_registerName("objectInRowsAtIndex:"), (IMP)added_object,
                    "@@:Q");
    show("collection-after", ^id {
      return NSStringFromClass([[late valueForKey:@"rows"] class]);
    });
}

static void struct_size(void)
{
    Sized *const sized = [Sized new];

    sized.rect = NSMakeRect(1, 2, 3, 4);
    sized.point = NSMakePoint(5, 6);
    sized.range = NSMakeRange(7, 8);
    show("range-into-rect", ^id {
      [sized setValue:[NSValue valueWithRange:NSMakeRange(9, 10)] forKey:@"rect"];
      return NSStringFromRect(sized.rect);
    });
    show("number-into-point", ^id {
      [sized setValue:@7 forKey:@"point"];
      return NSStringFromPoint(sized.point);
    });
    show("rect-into-range", ^id {
      [sized setValue:[NSValue valueWithRect:NSMakeRect(1, 2, 3, 4)] forKey:@"range"];
      return NSStringFromRange(sized.range);
    });
    show("rect-into-point", ^id {
      [sized setValue:[NSValue valueWithRect:NSMakeRect(1, 2, 3, 4)] forKey:@"point"];
      return NSStringFromPoint(sized.point);
    });
    show("point-after", ^id {
      return NSStringFromRect(sized.rect);
    });
}

// A nil key the compiler cannot see, since the parameter is declared nonnull.
static NSString *no_key(void)
{
    return nil;
}

static void validate_empty_key(void)
{
    Checked *const checked = [Checked new];
    NSString *const none = no_key();

    show("nil-key", ^id {
      id v = @"v";
      return @([checked validateValue:&v forKey:none error:NULL]);
    });
    show("empty-key", ^id {
      id v = @"v";
      return @([checked validateValue:&v forKey:@"" error:NULL]);
    });
}

static void void_getter_called(void)
{
    Checked *const checked = [Checked new];

    show("first", ^id {
      return [checked valueForKey:@"refresh"];
    });
    show("again", ^id {
      return [checked valueForKey:@"refresh"];
    });
}

static void operator_by_category(void)
{
    NSArray *const list = @[ @"a", @"b" ];

    show("mine-path", ^id {
      return [list valueForKeyPath:@"@mine.x"];
    });
    show("mine-alone", ^id {
      return [list valueForKeyPath:@"@mine"];
    });
    show("mine-key", ^id {
      return [list valueForKey:@"@mine"];
    });
}

static void at_name_without_path(void)
{
    NSArray *const list = @[ @"a", @"b" ];

    show("lastObject-key", ^id {
      return [list valueForKey:@"@lastObject"];
    });
    show("lastObject-path", ^id {
      return [list valueForKeyPath:@"@lastObject"];
    });
    show("description-key", ^id {
      return [list valueForKey:@"@description"];
    });
    show("anyObject-set", ^id {
      return [[NSSet setWithObject:@"a"] valueForKey:@"@anyObject"];
    });
    show("firstObject-ordered", ^id {
      return [[NSOrderedSet orderedSetWithObject:@"a"] valueForKey:@"@firstObject"];
    });
}

static void empty_bounds_text(void)
{
    Counted *const counted = [Counted new];

    counted->backing = [NSMutableArray new];
    NSMutableArray *const array = [counted mutableArrayValueForKey:@"items"];
    show("remove-empty", ^id {
      [array removeObjectAtIndex:0];
      return @"done";
    });
    show("insert-empty", ^id {
      [array insertObject:@"x" atIndex:1];
      return @"done";
    });
    show("replace-empty", ^id {
      [array replaceObjectAtIndex:0 withObject:@"x"];
      return @"done";
    });
}

static void ordered_counts(void)
{
    NSIndexSet *const two = [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)];
    Counted *const counted = [Counted new];

    counted->backing = [@[ @"a", @"b", @"c" ] mutableCopy];
    NSMutableOrderedSet *const ordered = [counted mutableOrderedSetValueForKey:@"items"];
    show("class", ^id {
      return NSStringFromClass([ordered class]);
    });
    show("insertMany", ^id {
      [ordered insertObjects:@[ @"m", @"n" ] atIndexes:two];
      return counted->backing;
    });
    show("insertMany-present", ^id {
      [ordered insertObjects:@[ @"m", @"z" ] atIndexes:two];
      return counted->backing;
    });
    show("replaceMany", ^id {
      [ordered replaceObjectsAtIndexes:two withObjects:@[ @"r", @"s" ]];
      return counted->backing;
    });
    show("exchange", ^id {
      [ordered exchangeObjectAtIndex:0 withObjectAtIndex:1];
      return counted->backing;
    });
    show("objectsAtIndexes", ^id {
      return [ordered objectsAtIndexes:two];
    });
    show("removeMany", ^id {
      [ordered removeObjectsAtIndexes:two];
      return counted->backing;
    });
    show("removeAt-beyond", ^id {
      [ordered removeObjectAtIndex:9];
      return @"done";
    });
}

static void ivar_proxy_weak(void)
{
    Weakly *const weakly = [Weakly new];

    @autoreleasepool {
        show("add", ^id {
          [[weakly mutableArrayValueForKey:@"list"] addObject:@"a"];
          return weakly->list;
        });
    }
    show("after-pool", ^id {
      return weakly->list;
    });
}

static void ivar_proxy_with_getter(void)
{
    show("both-class", ^id {
      return NSStringFromClass([[[Both new] mutableArrayValueForKey:@"items"] class]);
    });
    show("both-add", ^id {
      Both *const both = [Both new];
      [[both mutableArrayValueForKey:@"items"] addObject:@"a"];
      return both->_items;
    });
    show("both-no-direct-class", ^id {
      return NSStringFromClass([[[BothNoDirect new] mutableArrayValueForKey:@"items"] class]);
    });
    show("both-no-direct-add", ^id {
      BothNoDirect *const both = [BothNoDirect new];
      [[both mutableArrayValueForKey:@"items"] addObject:@"a"];
      return both->_items;
    });
    show("both-set-class", ^id {
      return NSStringFromClass([[[Both new] mutableSetValueForKey:@"items"] class]);
    });
}

static void slow_set_read(void)
{
    SetOnly *const set_only = [SetOnly new];
    NSMutableSet *const slow = [set_only mutableSetValueForKey:@"items"];

    show("class", ^id {
      return NSStringFromClass([slow class]);
    });
    show("setSet", ^id {
      [slow setSet:[NSSet setWithObject:@"1"]];
      return @"done";
    });
    show("removeAll", ^id {
      [slow removeAllObjects];
      return @"done";
    });
    show("add", ^id {
      [slow addObject:@"x"];
      return @"done";
    });
}

static void slow_nil_value(void)
{
    NilValue *const nil_value = [NilValue new];

    show("array", ^id {
      return @([[nil_value mutableArrayValueForKey:@"items"] count]);
    });
    show("set", ^id {
      return @([[nil_value mutableSetValueForKey:@"items"] count]);
    });
    show("ordered", ^id {
      return @([[nil_value mutableOrderedSetValueForKey:@"items"] count]);
    });
    show("set-add", ^id {
      [[nil_value mutableSetValueForKey:@"items"] addObject:@"x"];
      return @"done";
    });
    show("ordered-add", ^id {
      [[nil_value mutableOrderedSetValueForKey:@"items"] addObject:@"x"];
      return @"done";
    });
}

static void proxy_owner_freed(void)
{
    __weak Both *weak_owner;
    NSMutableArray *kept;

    @autoreleasepool {
        Both *const owner = [Both new];
        weak_owner = owner;
        kept = [owner mutableArrayValueForKey:@"items"];
        show("same-proxy", ^id {
          return @(kept == [owner mutableArrayValueForKey:@"items"]);
        });
        show("same-read-proxy", ^id {
          Counted *const counted = [Counted new];
          return @([counted valueForKey:@"items"] == [counted valueForKey:@"items"]);
        });
    }
    show("alive-with-proxy", ^id {
      return @(weak_owner != nil);
    });
    show("use-after", ^id {
      [kept addObject:@"a"];
      return @(kept.count);
    });
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    question("cache-invalidation", ^{
      cache_invalidation();
    });
    question("struct-size", ^{
      struct_size();
    });
    question("validate-empty-key", ^{
      validate_empty_key();
    });
    question("void-getter-called", ^{
      void_getter_called();
    });
    question("operator-by-category", ^{
      operator_by_category();
    });
    question("at-name-without-path", ^{
      at_name_without_path();
    });
    question("empty-bounds-text", ^{
      empty_bounds_text();
    });
    question("ordered-counts", ^{
      ordered_counts();
    });
    question("ivar-proxy-weak", ^{
      ivar_proxy_weak();
    });
    question("ivar-proxy-with-getter", ^{
      ivar_proxy_with_getter();
    });
    question("slow-set-read", ^{
      slow_set_read();
    });
    question("slow-nil-value", ^{
      slow_nil_value();
    });
    question("proxy-owner-freed", ^{
      proxy_owner_freed();
    });
    return 0;
}
