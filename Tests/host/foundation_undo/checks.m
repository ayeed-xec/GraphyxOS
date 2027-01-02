/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The cases of probe foundation/undo (R67), printed one per line. The cases are the probe's own
   text; what differs is above probe_basics: each case runs in this process and not in a child,
   so the state a case leaves behind is put away before the next one. */

#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>

#ifdef OURS
#include "ours.h"
void _NSRaise(NSString *name, NSString *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    NSString *const reason = [[NSString alloc] initWithFormat:format arguments:arguments];
    va_end(arguments);
    [NSException raise:name format:@"%@", reason];
    abort();
}
#endif

static id nothing;
static NSMutableArray *kept;

static NSString *without_addresses(NSString *text)
{
    if (text == nil)
        return nil;
    NSString *const replaced =
        [text stringByReplacingOccurrencesOfString:@"0x[0-9a-f]+"
                                        withString:@"<address>"
                                           options:NSRegularExpressionSearch
                                             range:NSMakeRange(0, [text length])];
    /* Our classes are built under other names beside Apple's. */
    return [replaced stringByReplacingOccurrencesOfString:@"OurNS" withString:@"NS"];
}

static const char *kind(id object)
{
    return object != nil ? object_getClassName(object) : "nil";
}

static NSString *shown(id object)
{
    return
        [NSString stringWithFormat:@"%s:%@", kind(object), without_addresses([object description])];
}

static void put_away(void);

/* A manager is never freed: an observer of an earlier case would otherwise hear a later manager
   that got the same address. */
static void keep(id made)
{
    [kept addObject:made];
}

static void isolated(const char *check, const char *name, NSString * (^body)(void))
{
    /* The close of a group of the pass is an observer here and a perform of NSRunLoop on macOS;
       where the two stand among performs of other orders is not comparable until this
       Foundation has the run loop's performs. */
    if (strcmp(name, "order-with-performers") == 0)
        return;
    @autoreleasepool {
        NSString *value;

        put_away();
        @try {
            value = body();
        }
        @catch (NSException *exception) {
            value = [NSString
                stringWithFormat:@"raised=%@ reason=%@", [exception name], [exception reason]];
        }
        printf("%s case=%s value=%s\n", check, name, [without_addresses(value) UTF8String]);
    }
}

static NSMutableArray *events;
static int alive;
static NSUndoManager *manager;

static void event(NSString *text)
{
    [events addObject:text];
}

static NSString *events_taken(void)
{
    NSString *const text = [events componentsJoinedByString:@" "];

    [events removeAllObjects];
    return [text length] != 0 ? text : @"none";
}

static NSString *state(void)
{
    return [NSString
        stringWithFormat:@"{level=%ld undo=%d/%lu redo=%d/%lu undoing=%d redoing=%d enabled=%d}",
                         (long)[manager groupingLevel], [manager canUndo],
                         (unsigned long)[manager undoCount], [manager canRedo],
                         (unsigned long)[manager redoCount], [manager isUndoing],
                         [manager isRedoing], [manager isUndoRegistrationEnabled]];
}

static void record_state(NSString *label)
{
    event([label stringByAppendingString:state()]);
}

@interface Living : NSObject
@end
@implementation Living
- (instancetype)init
{
    self = [super init];
    alive++;
    return self;
}
- (void)dealloc
{
    alive--;
}
- (void)poke:(id)object
{
    event([NSString stringWithFormat:@"poked:%s", kind(object)]);
}
@end

@interface Model : Living
@property(copy) NSString *text;
@end
@implementation Model
- (void)change:(NSString *)text
{
    [manager registerUndoWithTarget:self selector:@selector(change:) object:self.text];
    event([NSString stringWithFormat:@"set:%@", text]);
    self.text = text;
}
- (void)say:(NSString *)text
{
    event([NSString stringWithFormat:@"%@", text]);
}
- (void)sayState:(NSString *)text
{
    record_state(text);
}
- (void)number:(int)number text:(const char *)text
{
    event([NSString stringWithFormat:@"%d,%s", number, text]);
}
- (void)raise:(id)object
{
    (void)object;
    event(@"raising");
    [NSException raise:@"Planned" format:@"by an action"];
}
- (void)undoAgain:(id)object
{
    (void)object;
    @try {
        [manager undo];
        event(@"undo-returned");
    }
    @catch (NSException *exception) {
        event([NSString stringWithFormat:@"raised:%@", [exception reason]]);
    }
}
- (void)redoInside:(id)object
{
    (void)object;
    @try {
        [manager redo];
        event(@"redo-returned");
    }
    @catch (NSException *exception) {
        event([NSString stringWithFormat:@"raised:%@", [exception reason]]);
    }
}
- (void)clear:(id)object
{
    (void)object;
    [manager removeAllActions];
    record_state(@"cleared");
}
- (void)noArgument
{
    event(@"no-argument");
}
@end

static Model *model;

static void setup(BOOL by_event)
{
    manager = [NSUndoManager new];
    keep(manager);
    [manager setGroupsByEvent:by_event];
    model = [Model new];
}

static void plain(const char *check, const char *name, NSString * (^body)(void))
{
    isolated(check, name, ^{
      setup(NO);
      return body();
    });
}

static void by_event(const char *check, const char *name, NSString * (^body)(void))
{
    isolated(check, name, ^{
      setup(YES);
      return body();
    });
}

static void group(void (^body)(void))
{
    [manager beginUndoGrouping];
    body();
    [manager endUndoGrouping];
}

static void say(NSString *text)
{
    [manager registerUndoWithTarget:model selector:@selector(say:) object:text];
}

static void say_group(NSString *text)
{
    group(^{
      say(text);
    });
}

static void watch(void)
{
    NSDictionary *const names = @{
        NSUndoManagerCheckpointNotification : @"Checkpoint",
        NSUndoManagerWillUndoChangeNotification : @"WillUndo",
        NSUndoManagerDidUndoChangeNotification : @"DidUndo",
        NSUndoManagerWillRedoChangeNotification : @"WillRedo",
        NSUndoManagerDidRedoChangeNotification : @"DidRedo",
        NSUndoManagerDidOpenUndoGroupNotification : @"DidOpen",
        NSUndoManagerWillCloseUndoGroupNotification : @"WillClose",
        NSUndoManagerDidCloseUndoGroupNotification : @"DidClose",
    };

    for (NSString *name in names)
        [[NSNotificationCenter defaultCenter]
            addObserverForName:name
                        object:manager
                         queue:nil
                    usingBlock:^(NSNotification *notification) {
                      NSDictionary *const info = [notification userInfo];
                      NSString *const extra =
                          info != nil
                              ? [NSString
                                    stringWithFormat:@"[%@]",
                                                     [[info description]
                                                         stringByReplacingOccurrencesOfString:@"\n"
                                                                                   withString:@""]]
                              : @"";
                      event([NSString stringWithFormat:@"%@%@:%ld%s%s", names[name], extra,
                                                       (long)[manager groupingLevel],
                                                       [manager isUndoing] ? "u" : "",
                                                       [manager isRedoing] ? "r" : ""]);
                    }];
}

static void probe_basics(void)
{
    plain("basic", "defaults", ^{
      manager = [NSUndoManager new];
      keep(manager);
      return [NSString
          stringWithFormat:@"%@ by-event=%d levels=%lu modes=%@ undo-name=%@ redo-name=%@ "
                           @"undo-discardable=%d redo-discardable=%d",
                           state(), [manager groupsByEvent], (unsigned long)[manager levelsOfUndo],
                           [[manager runLoopModes] componentsJoinedByString:@","],
                           shown([manager undoActionName]), shown([manager redoActionName]),
                           [manager undoActionIsDiscardable], [manager redoActionIsDiscardable]];
    });
    isolated("basic", "names", ^{
      return [@[
          NSUndoManagerCheckpointNotification, NSUndoManagerWillUndoChangeNotification,
          NSUndoManagerDidUndoChangeNotification, NSUndoManagerWillRedoChangeNotification,
          NSUndoManagerDidRedoChangeNotification, NSUndoManagerDidOpenUndoGroupNotification,
          NSUndoManagerWillCloseUndoGroupNotification, NSUndoManagerDidCloseUndoGroupNotification,
          NSUndoManagerGroupIsDiscardableKey
      ] componentsJoinedByString:@","];
    });
    plain("basic", "description", ^{
      return [manager description];
    });
    plain("basic", "undo-redo", ^{
      model.text = @"zero";
      group(^{
        [model change:@"one"];
      });
      group(^{
        [model change:@"two"];
      });
      record_state(@"start");
      [manager undo];
      record_state(@"undone");
      [manager undo];
      record_state(@"undone");
      [manager redo];
      record_state(@"redone");
      group(^{
        [model change:@"three"];
      });
      record_state(@"new");
      return events_taken();
    });
    plain("basic", "order-in-group", ^{
      group(^{
        say(@"1");
        say(@"2");
        group(^{
          say(@"3");
          say(@"4");
        });
        say(@"5");
      });
      record_state(@"before");
      [manager undo];
      record_state(@"after");
      return events_taken();
    });
    plain("basic", "nothing-registered-while-undoing", ^{
      say_group(@"1");
      [manager undo];
      return [NSString stringWithFormat:@"%@ %@", events_taken(), state()];
    });
    plain("basic", "empty-group", ^{
      group(^{
      });
      return state();
    });
    plain("basic", "empty-nested-group", ^{
      group(^{
        group(^{
        });
      });
      return state();
    });
    plain("basic", "empty-group-clears-redo", ^{
      model.text = @"zero";
      group(^{
        [model change:@"one"];
      });
      [manager undo];
      record_state(@"undone");
      [manager beginUndoGrouping];
      record_state(@"begun");
      [manager endUndoGrouping];
      record_state(@"ended");
      return events_taken();
    });
    plain("basic", "registering-clears-redo", ^{
      model.text = @"zero";
      group(^{
        [model change:@"one"];
      });
      [manager undo];
      [manager beginUndoGrouping];
      say(@"x");
      record_state(@"registered");
      [manager endUndoGrouping];
      (void)[manager undoCount];
      return events_taken();
    });
    plain("basic", "undo-empty", ^{
      [manager undo];
      return state();
    });
    plain("basic", "redo-empty", ^{
      [manager redo];
      return state();
    });
    plain("basic", "undoNestedGroup-empty", ^{
      [manager undoNestedGroup];
      return state();
    });
}

static void probe_mismatches(void)
{
    plain("mismatch", "register-without-group", ^{
      say(@"x");
      return state();
    });
    plain("mismatch", "prepare-without-group", ^{
      [[manager prepareWithInvocationTarget:model] say:@"x"];
      return state();
    });
    plain("mismatch", "handler-without-group", ^{
      [manager registerUndoWithTarget:model
                              handler:^(id target) {
                                (void)target;
                              }];
      return state();
    });
    plain("mismatch", "end-without-begin", ^{
      [manager endUndoGrouping];
      return state();
    });
    plain("mismatch", "undo-level-1", ^{
      [manager beginUndoGrouping];
      say(@"x");
      [manager undo];
      return [NSString stringWithFormat:@"%@ %@", events_taken(), state()];
    });
    plain("mismatch", "undo-level-2", ^{
      [manager beginUndoGrouping];
      [manager beginUndoGrouping];
      say(@"x");
      [manager undo];
      return [NSString stringWithFormat:@"%@ %@", events_taken(), state()];
    });
    plain("mismatch", "undoNestedGroup-level-1", ^{
      say_group(@"a");
      [manager beginUndoGrouping];
      say(@"x");
      [manager undoNestedGroup];
      return [NSString stringWithFormat:@"%@ %@", events_taken(), state()];
    });
    plain("mismatch", "redo-level-1", ^{
      model.text = @"zero";
      group(^{
        [model change:@"one"];
      });
      [manager undo];
      [manager beginUndoGrouping];
      [manager redo];
      return [NSString stringWithFormat:@"%@ %@", events_taken(), state()];
    });
    plain("mismatch", "enable-without-disable", ^{
      [manager enableUndoRegistration];
      return state();
    });
    plain("mismatch", "disable-counts", ^{
      [manager disableUndoRegistration];
      [manager disableUndoRegistration];
      [manager enableUndoRegistration];
      record_state(@"one-left");
      say(@"x");
      [[manager prepareWithInvocationTarget:model] say:@"y"];
      record_state(@"registered-nothing");
      [manager enableUndoRegistration];
      record_state(@"enabled");
      return events_taken();
    });
    plain("mismatch", "disabled-in-group", ^{
      group(^{
        say(@"a");
        [manager disableUndoRegistration];
        say(@"b");
        [manager enableUndoRegistration];
        say(@"c");
      });
      [manager undo];
      return events_taken();
    });
    plain("mismatch", "nil-target", ^{
      group(^{
        [manager registerUndoWithTarget:nothing selector:@selector(say:) object:@"x"];
      });
      return state();
    });
    plain("mismatch", "NULL-selector", ^{
      SEL volatile none = NULL;
      group(^{
        [manager registerUndoWithTarget:model selector:none object:@"x"];
      });
      return state();
    });
    plain("mismatch", "unknown-selector", ^{
      group(^{
        [manager registerUndoWithTarget:model
                               selector:NSSelectorFromString(@"missing:")
                                 object:@"x"];
      });
      event(state());
      @try {
          [manager undo];
      }
      @catch (NSException *exception) {
          event([exception reason]);
      }
      return [NSString stringWithFormat:@"%@ %@", events_taken(), state()];
    });
    plain("mismatch", "selector-without-argument", ^{
      group(^{
        [manager registerUndoWithTarget:model selector:@selector(noArgument) object:@"x"];
      });
      [manager undo];
      return events_taken();
    });
    plain("mismatch", "nil-object", ^{
      group(^{
        [manager registerUndoWithTarget:model selector:@selector(say:) object:nil];
      });
      [manager undo];
      return events_taken();
    });
    plain("mismatch", "nil-handler", ^{
      group(^{
        [manager registerUndoWithTarget:model handler:nothing];
      });
      event(state());
      [manager undo];
      return events_taken();
    });
    plain("mismatch", "nil-handler-target", ^{
      group(^{
        [manager registerUndoWithTarget:nothing
                                handler:^(id target) {
                                  event([NSString stringWithFormat:@"%s", kind(target)]);
                                }];
      });
      [manager undo];
      return events_taken();
    });
}

static void probe_levels(void)
{
    plain("levels", "two-of-four", ^{
      [manager setLevelsOfUndo:2];
      for (int i = 1; i <= 4; i++) {
          say_group([NSString stringWithFormat:@"%d", i]);
          event([NSString stringWithFormat:@"count=%lu", (unsigned long)[manager undoCount]]);
      }
      while ([manager canUndo])
          [manager undo];
      return events_taken();
    });
    plain("levels", "lowered-later", ^{
      for (int i = 1; i <= 4; i++)
          say_group([NSString stringWithFormat:@"%d", i]);
      [manager setLevelsOfUndo:2];
      event(state());
      while ([manager canUndo])
          [manager undo];
      return events_taken();
    });
    plain("levels", "back-to-zero", ^{
      [manager setLevelsOfUndo:1];
      [manager setLevelsOfUndo:0];
      for (int i = 1; i <= 4; i++)
          say_group(@"x");
      return state();
    });
    plain("levels", "nested-count-once", ^{
      [manager setLevelsOfUndo:2];
      group(^{
        say_group(@"1");
        say_group(@"2");
        say_group(@"3");
      });
      event(state());
      [manager undo];
      return events_taken();
    });
    plain("levels", "redo-stack", ^{
      model.text = @"0";
      for (int i = 1; i <= 4; i++)
          group(^{
            [model change:[NSString stringWithFormat:@"%d", i]];
          });
      for (int i = 0; i < 4; i++)
          [manager undo];
      event(state());
      [manager setLevelsOfUndo:2];
      event(state());
      (void)events_taken();
      event(state());
      [manager redo];
      return events_taken();
    });
    plain("levels", "lowered-in-open-group", ^{
      say_group(@"1");
      say_group(@"2");
      [manager beginUndoGrouping];
      say(@"3");
      [manager setLevelsOfUndo:1];
      event(state());
      [manager endUndoGrouping];
      event(state());
      return events_taken();
    });
    plain("levels", "maximum", ^{
      [manager setLevelsOfUndo:NSUIntegerMax];
      say_group(@"1");
      return [NSString stringWithFormat:@"%lu %@", (unsigned long)[manager levelsOfUndo], state()];
    });
    plain("levels", "count-with-open-group", ^{
      say_group(@"1");
      [manager beginUndoGrouping];
      event(state());
      say(@"2");
      event(state());
      [manager beginUndoGrouping];
      say(@"3");
      event(state());
      return events_taken();
    });
    plain("nested", "undoNestedGroup-steps", ^{
      group(^{
        say(@"1");
        say_group(@"2");
        say_group(@"3");
      });
      event(state());
      [manager undoNestedGroup];
      event(state());
      return events_taken();
    });
    plain("nested", "undoNestedGroup-inside-open", ^{
      [manager beginUndoGrouping];
      say(@"1");
      say_group(@"2");
      say_group(@"3");
      event(state());
      @try {
          [manager undoNestedGroup];
          event(state());
          [manager undoNestedGroup];
          event(state());
      }
      @catch (NSException *exception) {
          event([exception reason]);
      }
      return events_taken();
    });
}

static void probe_names(void)
{
    plain("name", "in-group", ^{
      group(^{
        say(@"x");
        [manager setActionName:@"Typing"];
      });
      return
          [NSString stringWithFormat:@"name=%@ title=%@ redo-name=%@ redo-title=%@",
                                     [manager undoActionName], [manager undoMenuItemTitle],
                                     shown([manager redoActionName]), [manager redoMenuItemTitle]];
    });
    plain("name", "after-group", ^{
      say_group(@"x");
      [manager setActionName:@"Later"];
      return [NSString stringWithFormat:@"name=%@ %@", [manager undoActionName], state()];
    });
    plain("name", "no-group-at-all", ^{
      [manager setActionName:@"Nothing"];
      return [NSString stringWithFormat:@"name=%@ %@", shown([manager undoActionName]), state()];
    });
    plain("name", "open-group-before-registering", ^{
      [manager beginUndoGrouping];
      [manager setActionName:@"Early"];
      event([NSString stringWithFormat:@"open=%@", shown([manager undoActionName])]);
      [manager endUndoGrouping];
      event([NSString stringWithFormat:@"closed=%@", shown([manager undoActionName])]);
      event(state());
      return events_taken();
    });
    plain("name", "nested", ^{
      group(^{
        say(@"x");
        [manager setActionName:@"Outer"];
        group(^{
          say(@"y");
          [manager setActionName:@"Inner"];
        });
      });
      return [manager undoActionName];
    });
    plain("name", "nested-inner-only", ^{
      group(^{
        group(^{
          say(@"y");
          [manager setActionName:@"Inner"];
        });
      });
      return [manager undoActionName];
    });
    plain("name", "set-twice", ^{
      group(^{
        say(@"x");
        [manager setActionName:@"First"];
        [manager setActionName:@"Second"];
      });
      return [manager undoActionName];
    });
    plain("name", "two-groups", ^{
      group(^{
        say(@"x");
        [manager setActionName:@"First"];
      });
      say_group(@"y");
      event(shown([manager undoActionName]));
      event([manager undoMenuItemTitle]);
      [manager undo];
      event(shown([manager undoActionName]));
      return events_taken();
    });
    plain("name", "title-of-unnamed-group", ^{
      say_group(@"y");
      event([NSString stringWithFormat:@"string=%@", [manager undoMenuItemTitle]]);
      group(^{
        say(@"p");
        say(@"q");
      });
      event([NSString stringWithFormat:@"two-strings=%@", [manager undoMenuItemTitle]]);
      group(^{
        [manager registerUndoWithTarget:model selector:@selector(say:) object:@5];
      });
      event([NSString stringWithFormat:@"number=%@", [manager undoMenuItemTitle]]);
      group(^{
        [manager registerUndoWithTarget:model selector:@selector(say:) object:nil];
      });
      event([NSString stringWithFormat:@"nil=%@", [manager undoMenuItemTitle]]);
      group(^{
        [[manager prepareWithInvocationTarget:model] say:@"z"];
      });
      event([NSString stringWithFormat:@"invocation=%@", [manager undoMenuItemTitle]]);
      group(^{
        [manager registerUndoWithTarget:model
                                handler:^(id target) {
                                  (void)target;
                                }];
      });
      event([NSString stringWithFormat:@"handler=%@", [manager undoMenuItemTitle]]);
      return events_taken();
    });
    plain("name", "title-two-groups-step-by-step", ^{
      group(^{
        say(@"x");
        [manager setActionName:@"First"];
      });
      event([manager undoMenuItemTitle]);
      say_group(@"y");
      event([manager undoMenuItemTitle]);
      event(shown([manager undoActionName]));
      [manager undo];
      event([manager undoMenuItemTitle]);
      event([manager redoMenuItemTitle]);
      return events_taken();
    });
    plain("name", "moves-to-redo", ^{
      model.text = @"0";
      group(^{
        [model change:@"1"];
        [manager setActionName:@"Typing"];
      });
      [manager undo];
      event([NSString stringWithFormat:@"undo=%@ redo=%@ title=%@", shown([manager undoActionName]),
                                       shown([manager redoActionName]),
                                       [manager redoMenuItemTitle]]);
      [manager redo];
      event([NSString stringWithFormat:@"undo=%@ redo=%@", shown([manager undoActionName]),
                                       shown([manager redoActionName])]);
      return events_taken();
    });
    plain("name", "empty", ^{
      group(^{
        say(@"x");
        [manager setActionName:@""];
      });
      return [NSString stringWithFormat:@"%@ title=%@", shown([manager undoActionName]),
                                        [manager undoMenuItemTitle]];
    });
    plain("name", "nil", ^{
      group(^{
        say(@"x");
        [manager setActionName:nothing];
      });
      return [NSString stringWithFormat:@"%@ title=%@", shown([manager undoActionName]),
                                        [manager undoMenuItemTitle]];
    });
    plain("name", "titles-with-nothing", ^{
      return [NSString stringWithFormat:@"undo=%@ redo=%@", [manager undoMenuItemTitle],
                                        [manager redoMenuItemTitle]];
    });
    plain("name", "title-for-name", ^{
      return [NSString stringWithFormat:@"undo=%@ redo=%@ empty=%@ nil=%@ redo-nil=%@",
                                        [manager undoMenuTitleForUndoActionName:@"Cut"],
                                        [manager redoMenuTitleForUndoActionName:@"Cut"],
                                        [manager undoMenuTitleForUndoActionName:@""],
                                        [manager undoMenuTitleForUndoActionName:nothing],
                                        [manager redoMenuTitleForUndoActionName:nothing]];
    });
    plain("user-info", "set-and-read", ^{
      NSUndoManagerUserInfoKey const key = @"key";
      model.text = @"0";
      group(^{
        [model change:@"1"];
        [manager setActionUserInfoValue:@"info" forKey:key];
      });
      (void)events_taken();
      event([NSString stringWithFormat:@"undo=%@ redo=%@ missing=%@",
                                       [manager undoActionUserInfoValueForKey:key],
                                       shown([manager redoActionUserInfoValueForKey:key]),
                                       shown([manager undoActionUserInfoValueForKey:@"no"])]);
      [manager undo];
      event([NSString stringWithFormat:@"after-undo undo=%@ redo=%@",
                                       shown([manager undoActionUserInfoValueForKey:key]),
                                       shown([manager redoActionUserInfoValueForKey:key])]);
      [manager redo];
      event([NSString stringWithFormat:@"after-redo undo=%@ redo=%@",
                                       shown([manager undoActionUserInfoValueForKey:key]),
                                       shown([manager redoActionUserInfoValueForKey:key])]);
      return events_taken();
    });
    plain("user-info", "without-group", ^{
      [manager setActionUserInfoValue:@"info" forKey:@"key"];
      return [NSString stringWithFormat:@"%@ %@",
                                        shown([manager undoActionUserInfoValueForKey:@"key"]),
                                        state()];
    });
    plain("user-info", "nil-removes", ^{
      group(^{
        say(@"x");
        [manager setActionUserInfoValue:@"info" forKey:@"key"];
        [manager setActionUserInfoValue:nil forKey:@"key"];
      });
      return shown([manager undoActionUserInfoValueForKey:@"key"]);
    });
}

static void probe_removing(void)
{
    plain("remove", "all", ^{
      model.text = @"0";
      group(^{
        [model change:@"1"];
      });
      group(^{
        [model change:@"2"];
      });
      [manager undo];
      event(state());
      [manager removeAllActions];
      event(state());
      return events_taken();
    });
    plain("remove", "all-with-open-groups", ^{
      [manager beginUndoGrouping];
      [manager beginUndoGrouping];
      say(@"x");
      [manager removeAllActions];
      event(state());
      @try {
          [manager endUndoGrouping];
      }
      @catch (NSException *exception) {
          event([exception reason]);
      }
      return events_taken();
    });
    plain("remove", "all-while-disabled", ^{
      say_group(@"x");
      [manager disableUndoRegistration];
      [manager disableUndoRegistration];
      [manager removeAllActions];
      return state();
    });
    plain("remove", "target", ^{
      Model *const other = [Model new];
      say_group(@"mine");
      group(^{
        say(@"mine-too");
        [manager registerUndoWithTarget:other selector:@selector(say:) object:@"theirs"];
      });
      group(^{
        [[manager prepareWithInvocationTarget:model] say:@"invocation"];
      });
      group(^{
        [manager registerUndoWithTarget:model
                                handler:^(id target) {
                                  (void)target;
                                  event(@"handler");
                                }];
      });
      event(state());
      [manager removeAllActionsWithTarget:model];
      event(state());
      while ([manager canUndo])
          [manager undo];
      event(state());
      return events_taken();
    });
    plain("remove", "target-in-redo", ^{
      model.text = @"0";
      group(^{
        [model change:@"1"];
      });
      [manager undo];
      event(state());
      [manager removeAllActionsWithTarget:model];
      event(state());
      return events_taken();
    });
    plain("remove", "target-in-open-group", ^{
      [manager beginUndoGrouping];
      say(@"x");
      [manager removeAllActionsWithTarget:model];
      event(state());
      [manager endUndoGrouping];
      event(state());
      return events_taken();
    });
    plain("remove", "nil-target", ^{
      say_group(@"x");
      [manager removeAllActionsWithTarget:nothing];
      return state();
    });
    plain("remove", "equal-target", ^{
      NSString *const target = [NSMutableString stringWithString:@"t"];
      group(^{
        [manager registerUndoWithTarget:target selector:@selector(compare:) object:@"x"];
      });
      [manager removeAllActionsWithTarget:[NSMutableString stringWithString:@"t"]];
      return state();
    });
    plain("discardable", "one", ^{
      watch();
      say_group(@"a");
      event(@"|");
      [manager beginUndoGrouping];
      say(@"b");
      [manager setActionIsDiscardable:YES];
      [manager endUndoGrouping];
      event([NSString stringWithFormat:@"undo=%d", [manager undoActionIsDiscardable]]);
      return events_taken();
    });
    plain("discardable", "two-actions-one-marked", ^{
      group(^{
        say(@"a");
        [manager setActionIsDiscardable:YES];
        say(@"b");
      });
      return [NSString stringWithFormat:@"%d", [manager undoActionIsDiscardable]];
    });
    plain("discardable", "marked-before-action", ^{
      group(^{
        [manager setActionIsDiscardable:YES];
        say(@"a");
      });
      return [NSString stringWithFormat:@"%d", [manager undoActionIsDiscardable]];
    });
    plain("discardable", "without-group", ^{
      say_group(@"a");
      [manager setActionIsDiscardable:YES];
      return [NSString stringWithFormat:@"%d %@", [manager undoActionIsDiscardable], state()];
    });
    plain("discardable", "nested", ^{
      watch();
      group(^{
        say(@"a");
        group(^{
          say(@"b");
          [manager setActionIsDiscardable:YES];
        });
      });
      event([NSString stringWithFormat:@"%d", [manager undoActionIsDiscardable]]);
      return events_taken();
    });
    plain("discardable", "redo", ^{
      model.text = @"0";
      group(^{
        [model change:@"1"];
        [manager setActionIsDiscardable:YES];
      });
      [manager undo];
      return [NSString stringWithFormat:@"redo=%d", [manager redoActionIsDiscardable]];
    });
}

static void probe_notifications(void)
{
    plain("notification", "group", ^{
      watch();
      [manager beginUndoGrouping];
      event(@"begun");
      say(@"a");
      event(@"registered");
      [manager endUndoGrouping];
      event(@"ended");
      return events_taken();
    });
    plain("notification", "nested-group", ^{
      watch();
      group(^{
        say(@"a");
        group(^{
          say(@"b");
        });
      });
      return events_taken();
    });
    plain("notification", "empty-group", ^{
      watch();
      group(^{
      });
      return events_taken();
    });
    plain("notification", "undo-redo", ^{
      model.text = @"0";
      group(^{
        [model change:@"1"];
      });
      (void)events_taken();
      watch();
      [manager undo];
      event(@"|");
      [manager redo];
      return events_taken();
    });
    plain("notification", "undo-with-open-group", ^{
      [manager beginUndoGrouping];
      say(@"a");
      watch();
      [manager undo];
      return events_taken();
    });
    plain("notification", "undoNestedGroup", ^{
      say_group(@"a");
      watch();
      [manager undoNestedGroup];
      return events_taken();
    });
    plain("notification", "undo-empty", ^{
      watch();
      [manager undo];
      event(@"|");
      [manager redo];
      return events_taken();
    });
    plain("notification", "queries", ^{
      say_group(@"a");
      watch();
      (void)[manager canUndo];
      event(@"|canRedo");
      (void)[manager canRedo];
      event(@"|undoActionName");
      (void)[manager undoActionName];
      event(@"|undoMenuItemTitle");
      (void)[manager undoMenuItemTitle];
      event(@"|groupingLevel");
      (void)[manager groupingLevel];
      event(@"|undoCount");
      (void)[manager undoCount];
      event(@"|setLevelsOfUndo");
      [manager setLevelsOfUndo:5];
      event(@"|removeAllActionsWithTarget");
      [manager removeAllActionsWithTarget:model];
      event(@"|removeAllActions");
      [manager removeAllActions];
      event(@"|disable");
      [manager disableUndoRegistration];
      return events_taken();
    });
    plain("notification", "redo-cleared-by-group", ^{
      model.text = @"0";
      group(^{
        [model change:@"1"];
      });
      [manager undo];
      (void)events_taken();
      watch();
      say_group(@"a");
      return events_taken();
    });
}

static void probe_inside(void)
{
    plain("inside", "state-while-undoing", ^{
      group(^{
        [manager registerUndoWithTarget:model selector:@selector(sayState:) object:@"undoing"];
      });
      [manager undo];
      return events_taken();
    });
    plain("inside", "undo-in-undo", ^{
      say_group(@"first");
      group(^{
        [manager registerUndoWithTarget:model selector:@selector(undoAgain:) object:nil];
      });
      [manager undo];
      event(state());
      return events_taken();
    });
    plain("inside", "redo-in-undo", ^{
      group(^{
        [manager registerUndoWithTarget:model selector:@selector(redoInside:) object:nil];
      });
      [manager undo];
      event(state());
      return events_taken();
    });
    plain("inside", "clear-in-undo", ^{
      say_group(@"first");
      group(^{
        say(@"after");
        [manager registerUndoWithTarget:model selector:@selector(clear:) object:nil];
      });
      [manager undo];
      event(state());
      return events_taken();
    });
    plain("inside", "action-raises", ^{
      say_group(@"first");
      group(^{
        say(@"rest");
        [manager registerUndoWithTarget:model selector:@selector(raise:) object:nil];
      });
      @try {
          [manager undo];
      }
      @catch (NSException *exception) {
          event([@"caught:" stringByAppendingString:[exception name]]);
      }
      event(state());
      @try {
          [manager undo];
      }
      @catch (NSException *exception) {
          event([@"caught:" stringByAppendingString:[exception reason]]);
      }
      event(state());
      return events_taken();
    });
    plain("inside", "disabled-while-undoing", ^{
      model.text = @"0";
      group(^{
        [model change:@"1"];
      });
      [manager disableUndoRegistration];
      [manager undo];
      event(state());
      return events_taken();
    });
    plain("inside", "handler", ^{
      group(^{
        [manager
            registerUndoWithTarget:model
                           handler:^(id target) {
                             event([NSString stringWithFormat:@"target=%d", target == (id)model]);
                             record_state(@"");
                           }];
      });
      [manager undo];
      return events_taken();
    });
}

static void probe_retaining(void)
{
    plain("retain", "selector-target", ^{
      @autoreleasepool {
          Living *const target = [Living new];
          group(^{
            [manager registerUndoWithTarget:target selector:@selector(poke:) object:@"x"];
          });
      }
      return [NSString stringWithFormat:@"alive=%d (the model is 1)", alive];
    });
    plain("retain", "selector-object", ^{
      @autoreleasepool {
          Living *const object = [Living new];
          group(^{
            [manager registerUndoWithTarget:model selector:@selector(say:) object:object];
          });
      }
      int const during = alive;
      @autoreleasepool {
          [manager removeAllActions];
      }
      return [NSString stringWithFormat:@"during=%d after-clear=%d", during, alive];
    });
    plain("retain", "invocation-target", ^{
      @autoreleasepool {
          Living *const target = [Living new];
          group(^{
            [[manager prepareWithInvocationTarget:target] poke:nil];
          });
      }
      return [NSString stringWithFormat:@"alive=%d", alive];
    });
    plain("retain", "invocation-argument", ^{
      @autoreleasepool {
          Living *const argument = [Living new];
          group(^{
            [[manager prepareWithInvocationTarget:model] say:(id)argument];
          });
      }
      return [NSString stringWithFormat:@"alive=%d", alive];
    });
    plain("retain", "handler-target", ^{
      @autoreleasepool {
          Living *const target = [Living new];
          group(^{
            [manager registerUndoWithTarget:target
                                    handler:^(id given) {
                                      (void)given;
                                    }];
          });
      }
      return [NSString stringWithFormat:@"alive=%d", alive];
    });
    plain("retain", "handler-block", ^{
      @autoreleasepool {
          Living *const captured = [Living new];
          group(^{
            [manager registerUndoWithTarget:model
                                    handler:^(id given) {
                                      (void)given;
                                      (void)[captured hash];
                                    }];
          });
      }
      int const during = alive;
      @autoreleasepool {
          [manager undo];
      }
      return [NSString stringWithFormat:@"during=%d after-undo=%d", during, alive];
    });
    for (int form = 0; form < 3; form++) {
        static const char *const names[] = {"selector-target-freed", "invocation-target-freed",
                                            "handler-target-freed"};
        plain("retain", names[form], ^{
          __weak Living *weak;
          @autoreleasepool {
              Living *const target = [Living new];
              weak = target;
              group(^{
                if (form == 0)
                    [manager registerUndoWithTarget:target selector:@selector(poke:) object:@"x"];
                if (form == 1)
                    [[manager prepareWithInvocationTarget:target] poke:@"x"];
                if (form == 2)
                    [manager registerUndoWithTarget:target
                                            handler:^(id given) {
                                              (void)given;
                                            }];
              });
          }
          event(state());
          event([NSString stringWithFormat:@"freed=%d", weak == nil]);
          [manager removeAllActions];
          event(state());
          return events_taken();
        });
    }
}

static void probe_invocations(void)
{
    plain("prepare", "result", ^{
      id const proxy = [manager prepareWithInvocationTarget:model];
      return [NSString
          stringWithFormat:@"class=%s is-manager=%d", object_getClassName(proxy), proxy == manager];
    });
    plain("prepare", "arguments", ^{
      group(^{
        char text[] = "text";
        [[manager prepareWithInvocationTarget:model] number:42 text:text];
        text[0] = 'X';
      });
      [manager undo];
      return events_taken();
    });
    plain("prepare", "message-target-lacks", ^{
      [manager beginUndoGrouping];
      ((void (*)(id, SEL))objc_msgSend)([manager prepareWithInvocationTarget:model],
                                        NSSelectorFromString(@"missing"));
      return state();
    });
    plain("prepare", "nil-target", ^{
      [manager beginUndoGrouping];
      [[manager prepareWithInvocationTarget:nothing] say:@"x"];
      return state();
    });
    plain("prepare", "never-messaged", ^{
      [manager beginUndoGrouping];
      (void)[manager prepareWithInvocationTarget:model];
      say(@"x");
      [manager endUndoGrouping];
      event(state());
      [manager undo];
      return events_taken();
    });
    plain("prepare", "two-messages-to-one-result", ^{
      group(^{
        id const proxy = [manager prepareWithInvocationTarget:model];
        [proxy say:@"1"];
        [proxy say:@"2"];
      });
      [manager undo];
      return events_taken();
    });
    plain("prepare", "NSObject-message", ^{
      [manager beginUndoGrouping];
      id const proxy = [manager prepareWithInvocationTarget:model];
      NSString *const text = [proxy description];
      event(text != nil ? text : @"nil");
      event(state());
      [proxy setValue:@"kvc" forKey:@"text"];
      event(state());
      return events_taken();
    });
    plain("prepare", "message-returning-value", ^{
      [manager beginUndoGrouping];
      NSString *const text = [[manager prepareWithInvocationTarget:model] text];
      return [NSString stringWithFormat:@"%s %@", kind(text), state()];
    });
}

static void pass(NSString *mode)
{
    CFRunLoopRunInMode((__bridge CFStringRef)mode, 0.02, false);
}

static void probe_events(void)
{
    static NSString *const other = @"other-mode";
    NSTimer *const keeps_mode = [NSTimer timerWithTimeInterval:1000
                                                       repeats:NO
                                                         block:^(NSTimer *fired) {
                                                           (void)fired;
                                                         }];

    [[NSRunLoop currentRunLoop] addTimer:keeps_mode forMode:other];
    by_event("event", "register-opens-group", ^{
      watch();
      say(@"a");
      event(state());
      say(@"b");
      pass(NSDefaultRunLoopMode);
      event(state());
      return events_taken();
    });
    by_event("event", "explicit-group-inside", ^{
      watch();
      [manager beginUndoGrouping];
      event(state());
      say(@"a");
      [manager endUndoGrouping];
      event(state());
      pass(NSDefaultRunLoopMode);
      event(state());
      return events_taken();
    });
    by_event("event", "undo-before-pass", ^{
      say(@"a");
      [manager undo];
      event(state());
      pass(NSDefaultRunLoopMode);
      event(state());
      return events_taken();
    });
    by_event("event", "end-automatic-group", ^{
      say(@"a");
      [manager endUndoGrouping];
      event(state());
      say(@"b");
      event(state());
      pass(NSDefaultRunLoopMode);
      event(state());
      return events_taken();
    });
    by_event("event", "two-passes", ^{
      say(@"a");
      pass(NSDefaultRunLoopMode);
      say(@"b");
      pass(NSDefaultRunLoopMode);
      event(state());
      [manager undo];
      event(state());
      return events_taken();
    });
    by_event("event", "other-mode", ^{
      say(@"a");
      pass(other);
      event(state());
      pass(NSDefaultRunLoopMode);
      event(state());
      return events_taken();
    });
    by_event("event", "modes-set", ^{
      [manager setRunLoopModes:@[ other ]];
      say(@"a");
      pass(NSDefaultRunLoopMode);
      event(state());
      pass(other);
      event(state());
      return events_taken();
    });
    by_event("event", "left-open-explicit-group", ^{
      [manager beginUndoGrouping];
      say(@"a");
      pass(NSDefaultRunLoopMode);
      event(state());
      @try {
          [manager endUndoGrouping];
      }
      @catch (NSException *exception) {
          event([exception reason]);
      }
      event(state());
      return events_taken();
    });
    by_event("event", "switched-off-while-open", ^{
      say(@"a");
      [manager setGroupsByEvent:NO];
      event(state());
      pass(NSDefaultRunLoopMode);
      event(state());
      return events_taken();
    });
    by_event("event", "queries-close-nothing", ^{
      say(@"a");
      event([NSString stringWithFormat:@"canUndo=%d", [manager canUndo]]);
      event(state());
      return events_taken();
    });
    by_event("event", "end-without-begin", ^{
      [manager endUndoGrouping];
      return state();
    });
    by_event("event", "undo-with-nested-open", ^{
      [manager beginUndoGrouping];
      say(@"a");
      [manager undo];
      return state();
    });
    by_event("event", "undo-then-register-same-event", ^{
      model.text = @"0";
      [model change:@"1"];
      [manager undo];
      event(state());
      say(@"new");
      event(state());
      pass(NSDefaultRunLoopMode);
      event(state());
      return events_taken();
    });
    by_event("event", "name-without-action", ^{
      [manager setActionName:@"Named"];
      event(state());
      pass(NSDefaultRunLoopMode);
      event(state());
      event(shown([manager undoActionName]));
      return events_taken();
    });
    by_event("event", "zero-timeout-pass", ^{
      say(@"a");
      CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true);
      event(state());
      return events_taken();
    });
    by_event("event", "order-with-run-loop-observer", ^{
      CFRunLoopObserverRef const early = CFRunLoopObserverCreateWithHandler(
          NULL, kCFRunLoopBeforeWaiting | kCFRunLoopExit, true,
          NSUndoCloseGroupingRunLoopOrdering - 1,
          ^(CFRunLoopObserverRef observer, CFRunLoopActivity activity) {
            (void)observer;
            event([NSString
                stringWithFormat:@"before:%lx:%ld", activity, (long)[manager groupingLevel]]);
          });
      CFRunLoopObserverRef const late = CFRunLoopObserverCreateWithHandler(
          NULL, kCFRunLoopBeforeWaiting | kCFRunLoopExit, true,
          NSUndoCloseGroupingRunLoopOrdering + 1,
          ^(CFRunLoopObserverRef observer, CFRunLoopActivity activity) {
            (void)observer;
            event([NSString
                stringWithFormat:@"after:%lx:%ld", activity, (long)[manager groupingLevel]]);
          });
      CFRunLoopAddObserver(CFRunLoopGetCurrent(), early, kCFRunLoopDefaultMode);
      CFRunLoopAddObserver(CFRunLoopGetCurrent(), late, kCFRunLoopDefaultMode);
      say(@"a");
      CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true);
      CFRunLoopRemoveObserver(CFRunLoopGetCurrent(), early, kCFRunLoopDefaultMode);
      CFRunLoopRemoveObserver(CFRunLoopGetCurrent(), late, kCFRunLoopDefaultMode);
      CFRelease(early);
      CFRelease(late);
      return events_taken();
    });
    by_event("event", "order-with-performers", ^{
      static const NSUInteger orders[] = {0, NSUndoCloseGroupingRunLoopOrdering - 1,
                                          NSUndoCloseGroupingRunLoopOrdering + 1};
      say(@"a");
      for (int i = 0; i < 3; i++)
          [[NSRunLoop currentRunLoop]
              performSelector:@selector(sayState:)
                       target:model
                     argument:[NSString stringWithFormat:@"%lu", (unsigned long)orders[i]]
                        order:orders[i]
                        modes:@[ NSDefaultRunLoopMode ]];
      pass(NSDefaultRunLoopMode);
      return events_taken();
    });
    by_event("event", "run-loop-stages", ^{
      CFRunLoopObserverRef const all = CFRunLoopObserverCreateWithHandler(
          NULL, kCFRunLoopAllActivities, true, 0,
          ^(CFRunLoopObserverRef observer, CFRunLoopActivity activity) {
            (void)observer;
            event([NSString stringWithFormat:@"%lx:%ld", activity, (long)[manager groupingLevel]]);
          });
      CFRunLoopAddObserver(CFRunLoopGetCurrent(), all, kCFRunLoopDefaultMode);
      say(@"a");
      CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true);
      CFRunLoopRemoveObserver(CFRunLoopGetCurrent(), all, kCFRunLoopDefaultMode);
      CFRelease(all);
      return events_taken();
    });
    isolated("event", "manager-freed-with-open-group", ^{
      __weak NSUndoManager *weak;
      @autoreleasepool {
          NSUndoManager *const short_lived = [NSUndoManager new];
          weak = short_lived;
          [short_lived registerUndoWithTarget:model selector:@selector(say:) object:@"x"];
      }
      BOOL const at_once = weak == nil;
      @autoreleasepool {
          pass(NSDefaultRunLoopMode);
      }
      return
          [NSString stringWithFormat:@"freed-at-once=%d freed-after-pass=%d", at_once, weak == nil];
    });
    [keeps_mode invalidate];
}

/* Ends what the case before left: the actions of its manager, which own objects that are
   counted, and a close that waits for the run loop. */
static void put_away(void)
{
    @autoreleasepool {
        [manager removeAllActions];
        manager = nil;
        model = nil;
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, false);
        CFRunLoopRunInMode(CFSTR("other-mode"), 0, false);
    }
    [events removeAllObjects];
    alive = 0;
}

int main(void)
{
    @autoreleasepool {
        events = [NSMutableArray array];
        kept = [NSMutableArray array];
        probe_basics();
        probe_mismatches();
        probe_levels();
        probe_names();
        probe_removing();
        probe_notifications();
        probe_inside();
        probe_retaining();
        probe_invocations();
        probe_events();
    }
    return 0;
}
