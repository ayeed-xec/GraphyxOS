/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* NSUndoManager. The expected texts are the lines of probe foundation/undo (R67, measured on
   macOS 26.3) unless a check says otherwise. A state is
   {level, canUndo/undoCount, canRedo/redoCount, isUndoing, isRedoing, enabled}. */

#include "foundation.h"

#include <objc/message.h>
#include <pthread.h>

static NSMutableArray *events;
static NSMutableArray *watchers;
static NSUndoManager *manager;
static int alive;

static void event(NSString *text)
{
    [events addObject:text];
}

static const char *taken(void)
{
    NSString *const text = [events count] != 0 ? [events componentsJoinedByString:@" "] : @"none";

    [events removeAllObjects];
    return [text UTF8String];
}

static NSString *state_text(void)
{
    return [NSString
        stringWithFormat:@"{level=%ld undo=%d/%lu redo=%d/%lu undoing=%d redoing=%d enabled=%d}",
                         (long)[manager groupingLevel], [manager canUndo],
                         (unsigned long)[manager undoCount], [manager canRedo],
                         (unsigned long)[manager redoCount], [manager isUndoing],
                         [manager isRedoing], [manager isUndoRegistrationEnabled]];
}

static const char *state(void)
{
    return [state_text() UTF8String];
}

static void note_state(void)
{
    event(state_text());
}

static BOOL is(const char *got, const char *want)
{
    if (strcmp(got, want) == 0)
        return YES;
    printf("  got:  %s\n  want: %s\n", got, want);
    return NO;
}

#define QUIET "{level=0 undo=0/0 redo=0/0 undoing=0 redoing=0 enabled=1}"
#define ONE "{level=0 undo=1/1 redo=0/0 undoing=0 redoing=0 enabled=1}"
#define OPEN "{level=1 undo=1/0 redo=0/0 undoing=0 redoing=0 enabled=1}"
#define UNDOING "{level=1 undo=1/0 redo=1/0 undoing=1 redoing=0 enabled=1}"
#define STATE "NSInternalInconsistencyException|"
#define NO_GROUP                                                                                   \
    STATE "_registerUndoObject:: NSUndoManager <address> is in invalid state, must begin a group " \
          "before registering undo\n"
#define NO_BEGIN                                                                                   \
    STATE "_endUndoGroupRemovingIfEmpty:: NSUndoManager <address> is in invalid state, "           \
          "endUndoGrouping called with no matching begin\n"
#define TOO_MANY                                                                                   \
    STATE "undo: NSUndoManager <address> is in invalid state, undo was called with too many "      \
          "nested undo groups"

/* The name and the reason of what the block raises, with "<address>" for each address. */
static const char *raised(void (^body)(void))
{
    NSMutableString *const text = [NSMutableString string];

    @try {
        body();
        return "none";
    }
    @catch (NSException *exception) {
        const char *reason = [[exception reason] UTF8String];

        [text appendFormat:@"%@|", [exception name]];
        while (reason != NULL && *reason != '\0') {
            if (reason[0] == '0' && reason[1] == 'x') {
                reason += 2;
                while ((*reason >= '0' && *reason <= '9') || (*reason >= 'a' && *reason <= 'f'))
                    reason++;
                [text appendString:@"<address>"];
            }
            else
                [text appendFormat:@"%c", *reason++];
        }
    }
    return [text UTF8String];
}

@interface UndoLiving : NSObject
- (void)poke:(id)object;
@end

@implementation UndoLiving
- (instancetype)init
{
    self = [super init];
    alive++;
    return self;
}
- (void)dealloc
{
    alive--;
    [super dealloc];
}
- (void)poke:(id)object
{
    event([NSString stringWithFormat:@"poked:%@", object]);
}
@end

@interface UndoModel : UndoLiving {
  @public
    NSString *_text;
}
@end

@implementation UndoModel
- (void)dealloc
{
    [_text release];
    [super dealloc];
}
- (NSString *)text
{
    return _text;
}
- (void)setText:(NSString *)text
{
    [text retain];
    [_text release];
    _text = text;
}
- (void)change:(NSString *)text
{
    [manager registerUndoWithTarget:self selector:@selector(change:) object:_text];
    event([NSString stringWithFormat:@"set:%@", text]);
    [self setText:text];
}
- (void)say:(NSString *)text
{
    event([NSString stringWithFormat:@"%@", text]);
}
- (void)sayState:(NSString *)text
{
    event([text stringByAppendingString:state_text()]);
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
    event([NSString stringWithUTF8String:raised(^{
                      [manager undo];
                    })]);
}
- (void)redoInside:(id)object
{
    (void)object;
    event([NSString stringWithUTF8String:raised(^{
                      [manager redo];
                    })]);
}
- (void)clear:(id)object
{
    (void)object;
    [manager removeAllActions];
    event(@"cleared");
}
- (void)noArgument
{
    event(@"no-argument");
}
@end

static UndoModel *model;

static void pass(CFStringRef mode)
{
    CFRunLoopRunInMode(mode, 0, false);
}

static void unwatch(void)
{
    for (id each in watchers)
        [[NSNotificationCenter defaultCenter] removeObserver:each];
    [watchers removeAllObjects];
}

/* A new manager and a new model. A close that an earlier case left waiting runs first, so that
   its manager is gone. */
static void setup(BOOL by_event)
{
    unwatch();
    [manager release];
    manager = nil;
    [model release];
    model = nil;
    pass(kCFRunLoopDefaultMode);
    [events removeAllObjects];
    manager = [[NSUndoManager alloc] init];
    [manager setGroupsByEvent:by_event];
    model = [[UndoModel alloc] init];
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

static void change_group(NSString *text)
{
    group(^{
      [model change:text];
    });
}

/* Each notification as "Name:level", with u or r while undoing or redoing and [D] when the
   user info says the group is discardable. */
static void watch(void)
{
    NSString *const names[] = {
        NSUndoManagerCheckpointNotification,         NSUndoManagerWillUndoChangeNotification,
        NSUndoManagerDidUndoChangeNotification,      NSUndoManagerWillRedoChangeNotification,
        NSUndoManagerDidRedoChangeNotification,      NSUndoManagerDidOpenUndoGroupNotification,
        NSUndoManagerWillCloseUndoGroupNotification, NSUndoManagerDidCloseUndoGroupNotification};
    NSString *const labels[] = {@"Checkpoint", @"WillUndo", @"DidUndo",   @"WillRedo",
                                @"DidRedo",    @"DidOpen",  @"WillClose", @"DidClose"};

    for (int i = 0; i < 8; i++) {
        NSString *const label = labels[i];

        [watchers addObject:[[NSNotificationCenter defaultCenter]
                                addObserverForName:names[i]
                                            object:manager
                                             queue:nil
                                        usingBlock:^(NSNotification *notification) {
                                          NSDictionary *const info = [notification userInfo];
                                          id const mark = [info
                                              objectForKey:NSUndoManagerGroupIsDiscardableKey];

                                          event([NSString
                                              stringWithFormat:@"%@%s:%ld%s%s", label,
                                                               info == nil        ? ""
                                                               : [mark boolValue] ? "[D]"
                                                                                  : "[?]",
                                                               (long)[manager groupingLevel],
                                                               [manager isUndoing] ? "u" : "",
                                                               [manager isRedoing] ? "r" : ""]);
                                        }]];
    }
}

static void basics(void)
{
    setup(NO);
    [manager release];
    manager = [[NSUndoManager alloc] init];
    CHECK(is(state(), QUIET));
    CHECK([manager groupsByEvent]);
    CHECK([manager levelsOfUndo] == 0);
    CHECK([[manager runLoopModes] isEqual:[NSArray arrayWithObject:(id)kCFRunLoopDefaultMode]]);
    CHECK([[manager undoActionName] isEqual:@""] && [[manager redoActionName] isEqual:@""]);
    CHECK(![manager undoActionIsDiscardable] && ![manager redoActionIsDiscardable]);
    CHECK([manager isKindOfClass:[NSObject class]]);
    CHECK([NSUndoManagerCheckpointNotification isEqual:@"NSUndoManagerCheckpointNotification"]);
    CHECK([NSUndoManagerWillUndoChangeNotification
        isEqual:@"NSUndoManagerWillUndoChangeNotification"]);
    CHECK(
        [NSUndoManagerDidUndoChangeNotification isEqual:@"NSUndoManagerDidUndoChangeNotification"]);
    CHECK([NSUndoManagerWillRedoChangeNotification
        isEqual:@"NSUndoManagerWillRedoChangeNotification"]);
    CHECK(
        [NSUndoManagerDidRedoChangeNotification isEqual:@"NSUndoManagerDidRedoChangeNotification"]);
    CHECK([NSUndoManagerDidOpenUndoGroupNotification
        isEqual:@"NSUndoManagerDidOpenUndoGroupNotification"]);
    CHECK([NSUndoManagerWillCloseUndoGroupNotification
        isEqual:@"NSUndoManagerWillCloseUndoGroupNotification"]);
    CHECK([NSUndoManagerDidCloseUndoGroupNotification
        isEqual:@"NSUndoManagerDidCloseUndoGroupNotification"]);
    CHECK([NSUndoManagerGroupIsDiscardableKey isEqual:@"NSUndoManagerGroupIsDiscardableKey"]);
    CHECK(NSUndoCloseGroupingRunLoopOrdering == 350000);
    NSString *const described = [NSString stringWithFormat:@"NSUndoManager<%p>", (void *)manager];
    CHECK([[manager description] isEqual:described]);

    setup(NO);
    [model setText:@"zero"];
    change_group(@"one");
    change_group(@"two");
    note_state();
    [manager undo];
    note_state();
    [manager undo];
    note_state();
    [manager redo];
    note_state();
    change_group(@"three");
    note_state();
    CHECK(is(taken(),
             "set:one set:two {level=0 undo=1/2 redo=0/0 undoing=0 redoing=0 enabled=1} set:one "
             "{level=0 undo=1/1 redo=1/1 undoing=0 redoing=0 enabled=1} set:zero "
             "{level=0 undo=0/0 redo=1/2 undoing=0 redoing=0 enabled=1} set:one "
             "{level=0 undo=1/1 redo=1/1 undoing=0 redoing=0 enabled=1} set:three "
             "{level=0 undo=1/2 redo=0/0 undoing=0 redoing=0 enabled=1}"));

    /* Newest first, through a nested group; actions that register nothing leave no redo. */
    setup(NO);
    group(^{
      say(@"1");
      say(@"2");
      group(^{
        say(@"3");
        say(@"4");
      });
      say(@"5");
    });
    CHECK(is(state(), ONE));
    [manager undo];
    CHECK(is(taken(), "5 4 3 2 1"));
    CHECK(is(state(), QUIET));

    /* An empty group of the program is a group. */
    setup(NO);
    group(^{
    });
    CHECK(is(state(), ONE));
    setup(NO);
    group(^{
      group(^{
      });
    });
    CHECK(is(state(), ONE));

    /* The redo stack goes when a group is closed, and already when an action is registered. */
    setup(NO);
    [model setText:@"zero"];
    change_group(@"one");
    [manager undo];
    CHECK(is(state(), "{level=0 undo=0/0 redo=1/1 undoing=0 redoing=0 enabled=1}"));
    [manager beginUndoGrouping];
    CHECK(is(state(), "{level=1 undo=1/0 redo=1/1 undoing=0 redoing=0 enabled=1}"));
    [manager endUndoGrouping];
    CHECK(is(state(), ONE));
    setup(NO);
    [model setText:@"zero"];
    change_group(@"one");
    [manager undo];
    [manager beginUndoGrouping];
    say(@"x");
    CHECK(is(state(), OPEN));

    setup(NO);
    [manager undo];
    [manager redo];
    [manager undoNestedGroup];
    CHECK(is(state(), QUIET));
}

static void mismatches(void)
{
    setup(NO);
    CHECK(is(raised(^{
               say(@"x");
             }),
             NO_GROUP));
    CHECK(is(raised(^{
               [[manager prepareWithInvocationTarget:model] say:@"x"];
             }),
             NO_GROUP));
    CHECK(is(raised(^{
               [manager registerUndoWithTarget:model
                                       handler:^(id target) {
                                         (void)target;
                                       }];
             }),
             NO_GROUP));
    CHECK(is(raised(^{
               [manager endUndoGrouping];
             }),
             NO_BEGIN));
    CHECK(is(state(), QUIET));

    [manager beginUndoGrouping];
    say(@"x");
    CHECK(is(raised(^{
               [manager undo];
             }),
             TOO_MANY));
    [manager beginUndoGrouping];
    CHECK(is(raised(^{
               [manager undo];
             }),
             TOO_MANY));
    CHECK(is(taken(), "none"));

    setup(NO);
    say_group(@"a");
    [manager beginUndoGrouping];
    say(@"x");
    CHECK(is(raised(^{
               [manager undoNestedGroup];
             }),
             STATE "undoNestedGroup: NSUndoManager <address> is in invalid state, call "
                   "endUndoGrouping before calling this method\n"));

    /* redo inside an open group makes its group a nested one. */
    setup(NO);
    [model setText:@"zero"];
    change_group(@"one");
    [manager undo];
    [manager beginUndoGrouping];
    [manager redo];
    CHECK(is(taken(), "set:one set:zero set:one"));
    CHECK(is(state(), "{level=1 undo=1/1 redo=0/0 undoing=0 redoing=0 enabled=1}"));

    setup(NO);
    CHECK(is(raised(^{
               [manager enableUndoRegistration];
             }),
             STATE "enableUndoRegistration: NSUndoManager <address> is in invalid state, "
                   "enableUndoRegistration may only be invoked with matching call to "
                   "disableUndoRegistration\n"));
    [manager disableUndoRegistration];
    [manager disableUndoRegistration];
    [manager enableUndoRegistration];
    CHECK(![manager isUndoRegistrationEnabled]);
    /* Disabled: nothing is registered, and no group is asked for. */
    say(@"x");
    [[manager prepareWithInvocationTarget:model] say:@"y"];
    CHECK(is(state(), "{level=0 undo=0/0 redo=0/0 undoing=0 redoing=0 enabled=0}"));
    [manager enableUndoRegistration];
    CHECK(is(state(), QUIET));

    setup(NO);
    group(^{
      say(@"a");
      [manager disableUndoRegistration];
      say(@"b");
      [manager enableUndoRegistration];
      say(@"c");
    });
    [manager undo];
    CHECK(is(taken(), "c a"));

    setup(NO);
    CHECK(is(raised(^{
               group(^{
                 id nothing = nil;
                 SEL volatile none = NULL;
                 [manager registerUndoWithTarget:nothing selector:@selector(say:) object:@"x"];
                 [manager registerUndoWithTarget:model selector:none object:@"x"];
               });
             }),
             "none"));
    CHECK(is(state(), ONE));
    /* Not measured: undoing the two actions above. Here neither does anything. */
    CHECK(is(raised(^{
               [manager undo];
             }),
             "none"));

    setup(NO);
    group(^{
      [manager registerUndoWithTarget:model selector:sel_registerName("missing:") object:@"x"];
    });
    const char *const reason = raised(^{
      [manager undo];
    });
    CHECK(is(reason, "NSInvalidArgumentException|-[UndoModel missing:]: unrecognized selector "
                     "sent to instance <address>"));
    /* The manager stays in the undo it could not finish. */
    CHECK(is(state(), UNDOING));

    setup(NO);
    group(^{
      [manager registerUndoWithTarget:model selector:@selector(noArgument) object:@"x"];
      [manager registerUndoWithTarget:model selector:@selector(say:) object:nil];
    });
    [manager undo];
    CHECK(is(taken(), "(null) no-argument"));

    setup(NO);
    CHECK(is(raised(^{
               id nothing = nil;
               group(^{
                 [manager registerUndoWithTarget:model handler:nothing];
               });
             }),
             "NSInvalidArgumentException|*** -[NSUndoManager registerUndoWithTarget:handler:]: "
             "handlercannot be nil"));
    setup(NO);
    CHECK(is(raised(^{
               id nothing = nil;
               group(^{
                 [manager registerUndoWithTarget:nothing
                                         handler:^(id target) {
                                           (void)target;
                                         }];
               });
             }),
             "NSInvalidArgumentException|*** -[NSUndoManager registerUndoWithTarget:handler:]: "
             "targetcannot be nil"));
}

static void levels(void)
{
    setup(NO);
    [manager setLevelsOfUndo:2];
    for (int i = 1; i <= 4; i++) {
        say_group([NSString stringWithFormat:@"%d", i]);
        event([NSString stringWithFormat:@"count=%lu", (unsigned long)[manager undoCount]]);
    }
    while ([manager canUndo])
        [manager undo];
    CHECK(is(taken(), "count=1 count=2 count=2 count=2 4 3"));

    setup(NO);
    for (int i = 1; i <= 4; i++)
        say_group([NSString stringWithFormat:@"%d", i]);
    [manager setLevelsOfUndo:2];
    CHECK(is(state(), "{level=0 undo=1/2 redo=0/0 undoing=0 redoing=0 enabled=1}"));
    while ([manager canUndo])
        [manager undo];
    CHECK(is(taken(), "4 3"));

    setup(NO);
    [manager setLevelsOfUndo:1];
    [manager setLevelsOfUndo:0];
    for (int i = 1; i <= 4; i++)
        say_group(@"x");
    CHECK(is(state(), "{level=0 undo=1/4 redo=0/0 undoing=0 redoing=0 enabled=1}"));

    /* Nested groups are one level. */
    setup(NO);
    [manager setLevelsOfUndo:2];
    group(^{
      say_group(@"1");
      say_group(@"2");
      say_group(@"3");
    });
    CHECK(is(state(), ONE));
    [manager undo];
    CHECK(is(taken(), "3 2 1"));

    /* The redo stack is not cut. */
    setup(NO);
    [model setText:@"0"];
    for (int i = 1; i <= 4; i++)
        change_group([NSString stringWithFormat:@"%d", i]);
    for (int i = 0; i < 4; i++)
        [manager undo];
    [manager setLevelsOfUndo:2];
    CHECK(is(state(), "{level=0 undo=0/0 redo=1/4 undoing=0 redoing=0 enabled=1}"));
    (void)taken();
    [manager redo];
    CHECK(is(taken(), "set:1"));

    setup(NO);
    say_group(@"1");
    say_group(@"2");
    [manager beginUndoGrouping];
    say(@"3");
    [manager setLevelsOfUndo:1];
    CHECK(is(state(), OPEN));
    [manager endUndoGrouping];
    CHECK(is(state(), ONE));

    setup(NO);
    [manager setLevelsOfUndo:NSUIntegerMax];
    say_group(@"1");
    CHECK([manager levelsOfUndo] == NSUIntegerMax);
    CHECK(is(state(), ONE));

    /* While a group is open the count is of the groups closed inside it. */
    setup(NO);
    say_group(@"1");
    [manager beginUndoGrouping];
    CHECK(is(state(), OPEN));
    say(@"2");
    CHECK(is(state(), OPEN));
    [manager beginUndoGrouping];
    say(@"3");
    CHECK(is(state(), "{level=2 undo=1/0 redo=0/0 undoing=0 redoing=0 enabled=1}"));

    setup(NO);
    group(^{
      say(@"1");
      say_group(@"2");
      say_group(@"3");
    });
    [manager undoNestedGroup];
    CHECK(is(taken(), "3 2 1"));
    CHECK(is(state(), QUIET));

    setup(NO);
    [manager beginUndoGrouping];
    say(@"1");
    say_group(@"2");
    say_group(@"3");
    CHECK(is(state(), "{level=1 undo=1/2 redo=0/0 undoing=0 redoing=0 enabled=1}"));
    [manager undoNestedGroup];
    CHECK(is(taken(), "3"));
    CHECK(is(state(), "{level=1 undo=1/1 redo=0/0 undoing=0 redoing=0 enabled=1}"));
    [manager undoNestedGroup];
    CHECK(is(taken(), "2"));
    CHECK(is(state(), OPEN));
}

static void names(void)
{
    setup(NO);
    group(^{
      say(@"x");
      [manager setActionName:@"Typing"];
    });
    CHECK([[manager undoActionName] isEqual:@"Typing"]);
    CHECK([[manager undoMenuItemTitle] isEqual:@"Undo Typing"]);
    CHECK([[manager redoActionName] isEqual:@""]);
    CHECK([[manager redoMenuItemTitle] isEqual:@"Redo"]);
    CHECK(is(raised(^{
               [manager setActionName:@"Later"];
             }),
             STATE "_setGroupIdentifier:: NSUndoManager <address> is in invalid state, must begin "
                   "a group before registering undo\n"));

    setup(NO);
    [manager beginUndoGrouping];
    [manager setActionName:@"Early"];
    CHECK([[manager undoActionName] isEqual:@"Early"]);
    [manager endUndoGrouping];
    CHECK([[manager undoActionName] isEqual:@"Early"]);
    CHECK(is(state(), ONE));

    setup(NO);
    group(^{
      say(@"x");
      [manager setActionName:@"Outer"];
      group(^{
        say(@"y");
        [manager setActionName:@"Inner"];
      });
    });
    CHECK([[manager undoActionName] isEqual:@"Inner"]);
    setup(NO);
    group(^{
      group(^{
        say(@"y");
        [manager setActionName:@"Inner"];
      });
    });
    CHECK([[manager undoActionName] isEqual:@"Inner"]);
    setup(NO);
    group(^{
      say(@"x");
      [manager setActionName:@"First"];
      [manager setActionName:@"Second"];
    });
    CHECK([[manager undoActionName] isEqual:@"Second"]);

    setup(NO);
    group(^{
      say(@"x");
      [manager setActionName:@"First"];
    });
    CHECK([[manager undoMenuItemTitle] isEqual:@"Undo First"]);
    say_group(@"y");
    CHECK([[manager undoActionName] isEqual:@""]);
    CHECK([[manager undoMenuItemTitle] isEqual:@"Undo"]);
    [manager undo];
    CHECK([[manager undoActionName] isEqual:@"First"]);
    CHECK([[manager undoMenuItemTitle] isEqual:@"Undo First"]);
    CHECK([[manager redoMenuItemTitle] isEqual:@"Redo"]);

    /* The name goes to the redo stack with the group, and back. */
    setup(NO);
    [model setText:@"0"];
    group(^{
      [model change:@"1"];
      [manager setActionName:@"Typing"];
    });
    [manager undo];
    CHECK([[manager undoActionName] isEqual:@""]);
    CHECK([[manager redoActionName] isEqual:@"Typing"]);
    CHECK([[manager redoMenuItemTitle] isEqual:@"Redo Typing"]);
    [manager redo];
    CHECK([[manager undoActionName] isEqual:@"Typing"]);
    CHECK([[manager redoActionName] isEqual:@""]);

    setup(NO);
    group(^{
      id nothing = nil;
      say(@"x");
      [manager setActionName:@"Named"];
      [manager setActionName:nothing];
    });
    CHECK([[manager undoActionName] isEqual:@""]);
    CHECK([[manager undoMenuItemTitle] isEqual:@"Undo"]);
    CHECK([[manager undoMenuTitleForUndoActionName:@"Cut"] isEqual:@"Undo Cut"]);
    CHECK([[manager redoMenuTitleForUndoActionName:@"Cut"] isEqual:@"Redo Cut"]);
    CHECK([[manager undoMenuTitleForUndoActionName:@""] isEqual:@"Undo "]);
    id nothing = nil;
    CHECK([[manager undoMenuTitleForUndoActionName:nothing] isEqual:@"Undo (null)"]);
    CHECK([[manager redoMenuTitleForUndoActionName:nothing] isEqual:@"Redo (null)"]);

    setup(NO);
    [model setText:@"0"];
    group(^{
      [model change:@"1"];
      [manager setActionUserInfoValue:@"info" forKey:@"key"];
    });
    CHECK([[manager undoActionUserInfoValueForKey:@"key"] isEqual:@"info"]);
    CHECK([manager redoActionUserInfoValueForKey:@"key"] == nil);
    CHECK([manager undoActionUserInfoValueForKey:@"no"] == nil);
    [manager undo];
    CHECK([manager undoActionUserInfoValueForKey:@"key"] == nil);
    CHECK([[manager redoActionUserInfoValueForKey:@"key"] isEqual:@"info"]);
    [manager redo];
    CHECK([[manager undoActionUserInfoValueForKey:@"key"] isEqual:@"info"]);
    CHECK([manager redoActionUserInfoValueForKey:@"key"] == nil);
    CHECK(is(raised(^{
               [manager setActionUserInfoValue:@"info" forKey:@"key"];
             }),
             STATE "setActionUserInfoValue:forKey:: NSUndoManager <address> is in invalid state, "
                   "must begin a group before setting undo action user info\n"));
    setup(NO);
    group(^{
      say(@"x");
      [manager setActionUserInfoValue:@"info" forKey:@"key"];
      [manager setActionUserInfoValue:nil forKey:@"key"];
    });
    CHECK([manager undoActionUserInfoValueForKey:@"key"] == nil);
}

static void removing(void)
{
    setup(NO);
    [model setText:@"0"];
    change_group(@"1");
    change_group(@"2");
    [manager undo];
    CHECK(is(state(), "{level=0 undo=1/1 redo=1/1 undoing=0 redoing=0 enabled=1}"));
    [manager removeAllActions];
    CHECK(is(state(), QUIET));

    setup(NO);
    [manager beginUndoGrouping];
    [manager beginUndoGrouping];
    say(@"x");
    [manager removeAllActions];
    CHECK(is(state(), QUIET));
    CHECK(is(raised(^{
               [manager endUndoGrouping];
             }),
             NO_BEGIN));

    /* It enables registration again, however often it was disabled. */
    setup(NO);
    say_group(@"x");
    [manager disableUndoRegistration];
    [manager disableUndoRegistration];
    [manager removeAllActions];
    CHECK(is(state(), QUIET));

    /* By target, for each kind of action; a group that loses all its actions goes. */
    setup(NO);
    UndoModel *const other = [[UndoModel alloc] init];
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
    CHECK(is(state(), "{level=0 undo=1/4 redo=0/0 undoing=0 redoing=0 enabled=1}"));
    [manager removeAllActionsWithTarget:model];
    CHECK(is(state(), ONE));
    while ([manager canUndo])
        [manager undo];
    CHECK(is(taken(), "theirs"));
    CHECK(is(state(), QUIET));
    [manager removeAllActions];
    [other release];

    setup(NO);
    [model setText:@"0"];
    change_group(@"1");
    [manager undo];
    [manager removeAllActionsWithTarget:model];
    CHECK(is(state(), QUIET));

    /* An open group stays open, and is a group when it is closed. */
    setup(NO);
    [manager beginUndoGrouping];
    say(@"x");
    [manager removeAllActionsWithTarget:model];
    CHECK(is(state(), OPEN));
    [manager endUndoGrouping];
    CHECK(is(state(), ONE));
    [manager undo];
    CHECK(is(taken(), "none"));

    setup(NO);
    say_group(@"x");
    id nothing = nil;
    [manager removeAllActionsWithTarget:nothing];
    CHECK(is(state(), ONE));
    /* By identity: an equal string is another target. */
    setup(NO);
    NSString *const target = [NSMutableString stringWithString:@"t"];
    group(^{
      [manager registerUndoWithTarget:target selector:@selector(length) object:nil];
    });
    [manager removeAllActionsWithTarget:[NSMutableString stringWithString:@"t"]];
    CHECK(is(state(), ONE));
    [manager removeAllActionsWithTarget:target];
    CHECK(is(state(), QUIET));
}

static void discardable(void)
{
    setup(NO);
    watch();
    say_group(@"a");
    event(@"|");
    [manager beginUndoGrouping];
    say(@"b");
    [manager setActionIsDiscardable:YES];
    [manager endUndoGrouping];
    CHECK(is(taken(), "Checkpoint:0 DidOpen:1 Checkpoint:1 WillClose:1 DidClose:0 | Checkpoint:0 "
                      "DidOpen:1 Checkpoint:1 WillClose:1 DidClose[D]:0"));
    CHECK([manager undoActionIsDiscardable]);

    /* The mark is the group's: an action after it, or none before it, changes nothing. */
    setup(NO);
    group(^{
      say(@"a");
      [manager setActionIsDiscardable:YES];
      say(@"b");
    });
    CHECK([manager undoActionIsDiscardable]);
    setup(NO);
    group(^{
      [manager setActionIsDiscardable:YES];
      say(@"a");
    });
    CHECK([manager undoActionIsDiscardable]);
    CHECK(is(raised(^{
               [manager setActionIsDiscardable:YES];
             }),
             STATE "setActionIsDiscardable:: NSUndoManager <address> is in invalid state, must "
                   "begin a group before setting undo action discardability\n"));

    setup(NO);
    watch();
    group(^{
      say(@"a");
      group(^{
        say(@"b");
        [manager setActionIsDiscardable:YES];
      });
    });
    CHECK(is(taken(), "Checkpoint:0 DidOpen:1 Checkpoint:1 DidOpen:2 Checkpoint:2 WillClose:2 "
                      "DidClose[D]:1 Checkpoint:1 WillClose:1 DidClose[D]:0"));
    CHECK([manager undoActionIsDiscardable]);

    setup(NO);
    [model setText:@"0"];
    group(^{
      [model change:@"1"];
      [manager setActionIsDiscardable:YES];
    });
    [manager undo];
    CHECK([manager redoActionIsDiscardable] && ![manager undoActionIsDiscardable]);
}

static void notifications(void)
{
    setup(NO);
    watch();
    [manager beginUndoGrouping];
    event(@"begun");
    say(@"a");
    event(@"registered");
    [manager endUndoGrouping];
    event(@"ended");
    CHECK(is(taken(), "Checkpoint:0 DidOpen:1 begun registered Checkpoint:1 WillClose:1 DidClose:0 "
                      "ended"));

    setup(NO);
    watch();
    group(^{
      say(@"a");
      group(^{
        say(@"b");
      });
    });
    CHECK(is(taken(), "Checkpoint:0 DidOpen:1 Checkpoint:1 DidOpen:2 Checkpoint:2 WillClose:2 "
                      "DidClose:1 Checkpoint:1 WillClose:1 DidClose:0"));

    setup(NO);
    watch();
    group(^{
    });
    CHECK(is(taken(), "Checkpoint:0 DidOpen:1 Checkpoint:1 WillClose:1 DidClose:0"));

    setup(NO);
    [model setText:@"0"];
    change_group(@"1");
    (void)taken();
    watch();
    [manager undo];
    event(@"|");
    [manager redo];
    CHECK(
        is(taken(),
           "Checkpoint:0 Checkpoint:0 WillUndo:0u Checkpoint:0u set:0 Checkpoint:1u DidUndo:0u | "
           "Checkpoint:0 WillRedo:0r Checkpoint:0r set:1 Checkpoint:1r Checkpoint:1r DidRedo:0r"));

    setup(NO);
    say_group(@"a");
    watch();
    [manager undoNestedGroup];
    CHECK(is(taken(), "Checkpoint:0 WillUndo:0u Checkpoint:0u a Checkpoint:1u DidUndo:0u"));

    setup(NO);
    watch();
    [manager undo];
    event(@"|");
    [manager redo];
    CHECK(is(taken(), "Checkpoint:0 Checkpoint:0 | Checkpoint:0"));

    /* Of the queries only canRedo posts. */
    setup(NO);
    say_group(@"a");
    watch();
    (void)[manager canUndo];
    event(@"|canRedo");
    (void)[manager canRedo];
    event(@"|rest");
    (void)[manager undoActionName];
    (void)[manager undoMenuItemTitle];
    (void)[manager groupingLevel];
    (void)[manager undoCount];
    [manager setLevelsOfUndo:5];
    [manager removeAllActionsWithTarget:model];
    [manager removeAllActions];
    [manager disableUndoRegistration];
    CHECK(is(taken(), "|canRedo Checkpoint:0 |rest"));

    setup(NO);
    [model setText:@"0"];
    change_group(@"1");
    [manager undo];
    (void)taken();
    watch();
    say_group(@"a");
    CHECK(is(taken(), "Checkpoint:0 DidOpen:1 Checkpoint:1 WillClose:1 DidClose:0"));
}

static void inside(void)
{
    setup(NO);
    group(^{
      [manager registerUndoWithTarget:model selector:@selector(sayState:) object:@"undoing"];
    });
    [manager undo];
    CHECK(is(taken(), "undoing" UNDOING));

    setup(NO);
    say_group(@"first");
    group(^{
      [manager registerUndoWithTarget:model selector:@selector(undoAgain:) object:nil];
    });
    [manager undo];
    CHECK(is(taken(), TOO_MANY));
    CHECK(is(state(), ONE));

    setup(NO);
    group(^{
      [manager registerUndoWithTarget:model selector:@selector(redoInside:) object:nil];
    });
    [manager undo];
    CHECK(is(taken(), STATE "__redoCommonDoSingle:: NSUndoManager <address> is in invalid state, "
                            "do not invoke this method while undoing\n"));
    CHECK(is(state(), QUIET));

    /* removeAllActions inside an action: the undo has no group left to close. Not measured:
       that the action before it is not performed. */
    setup(NO);
    say_group(@"first");
    group(^{
      say(@"after");
      [manager registerUndoWithTarget:model selector:@selector(clear:) object:nil];
    });
    CHECK(is(raised(^{
               [manager undo];
             }),
             NO_BEGIN));
    CHECK(is(taken(), "cleared"));
    CHECK([manager groupingLevel] == 0 && ![manager canUndo]);

    /* An action that raises leaves the manager undoing, with the actions before it. */
    setup(NO);
    say_group(@"first");
    group(^{
      say(@"rest");
      [manager registerUndoWithTarget:model selector:@selector(raise:) object:nil];
    });
    CHECK(is(raised(^{
               [manager undo];
             }),
             "Planned|by an action"));
    CHECK(is(taken(), "raising"));
    CHECK(is(state(), UNDOING));
    CHECK(is(raised(^{
               [manager undo];
             }),
             TOO_MANY));
    CHECK(is(state(), UNDOING));

    setup(NO);
    [model setText:@"0"];
    change_group(@"1");
    [manager disableUndoRegistration];
    [manager undo];
    CHECK(is(taken(), "set:1 set:0"));
    CHECK(is(state(), "{level=0 undo=0/0 redo=0/0 undoing=0 redoing=0 enabled=0}"));

    setup(NO);
    group(^{
      [manager registerUndoWithTarget:model
                              handler:^(id target) {
                                event(target == (id)model ? @"target=1" : @"target=0");
                                note_state();
                              }];
    });
    [manager undo];
    CHECK(is(taken(), "target=1 " UNDOING));
}

/* An observer empties the manager while an undo is about to take its group: the arrays that
   held the group are gone, and the undo must find that out. What macOS then posts is not
   measured (request R247); here the undo ends with nothing performed. */
static void emptied_by_observer(void)
{
    static NSNotificationName const when[2] = {@"NSUndoManagerCheckpointNotification",
                                               @"NSUndoManagerWillUndoChangeNotification"};

    for (int nested = 0; nested < 2; nested++) {
        for (int at = 0; at < 2; at++) {
            id token;

            setup(NO);
            for (int i = 0; i < 40; i++)
                say_group(@"kept");
            if (nested) {
                [manager beginUndoGrouping];
                say_group(@"inner");
            }
            token =
                [[NSNotificationCenter defaultCenter] addObserverForName:when[at]
                                                                  object:manager
                                                                   queue:nil
                                                              usingBlock:^(NSNotification *note) {
                                                                [manager removeAllActions];
                                                              }];
            if (nested)
                [manager undoNestedGroup];
            else
                [manager undo];
            [[NSNotificationCenter defaultCenter] removeObserver:token];
            CHECK([manager canUndo] == NO);
            CHECK([manager canRedo] == NO);
            CHECK([manager isUndoing] == NO);
            CHECK([manager groupingLevel] == 0);
            CHECK(is(taken(), "none"));
            /* The manager works on. */
            say_group(@"after");
            [manager undo];
            CHECK(is(taken(), "after"));
        }
    }
}

static void retaining(void)
{
    NSAutoreleasePool *pool;

    setup(NO);
    int const base = alive;

    /* The target is not retained, by any of the three ways to register. */
    for (int form = 0; form < 3; form++) {
        pool = [[NSAutoreleasePool alloc] init];
        UndoLiving *const target = [[UndoLiving alloc] init];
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
        [target release];
        [pool drain];
        CHECK(alive == base);
        CHECK(is(state(), ONE));
        [manager removeAllActions];
        CHECK(is(state(), QUIET));
    }

    /* The argument of a selector is retained until the action goes. */
    pool = [[NSAutoreleasePool alloc] init];
    UndoLiving *object = [[UndoLiving alloc] init];
    group(^{
      [manager registerUndoWithTarget:model selector:@selector(say:) object:object];
    });
    [object release];
    [pool drain];
    CHECK(alive == base + 1);
    [manager removeAllActions];
    CHECK(alive == base);

    /* So are the arguments of an invocation. */
    pool = [[NSAutoreleasePool alloc] init];
    object = [[UndoLiving alloc] init];
    group(^{
      [[manager prepareWithInvocationTarget:model] say:(id)object];
    });
    [object release];
    [pool drain];
    CHECK(alive == base + 1);
    pool = [[NSAutoreleasePool alloc] init];
    [manager removeAllActions];
    [pool drain];
    CHECK(alive == base);

    /* The handler is copied, and freed with what it captured once it has run. */
    pool = [[NSAutoreleasePool alloc] init];
    object = [[UndoLiving alloc] init];
    group(^{
      [manager registerUndoWithTarget:model
                              handler:^(id given) {
                                (void)given;
                                (void)[object hash];
                              }];
    });
    [object release];
    [pool drain];
    CHECK(alive == base + 1);
    pool = [[NSAutoreleasePool alloc] init];
    [manager undo];
    [pool drain];
    CHECK(alive == base);

    /* A manager without a waiting close is freed with its last reference, and frees what its
       actions own. */
    pool = [[NSAutoreleasePool alloc] init];
    object = [[UndoLiving alloc] init];
    group(^{
      [manager registerUndoWithTarget:model selector:@selector(say:) object:object];
    });
    [object release];
    [manager release];
    manager = nil;
    [pool drain];
    CHECK(alive == base);
}

static void invocations(void)
{
    setup(NO);
    id proxy = [manager prepareWithInvocationTarget:model];
    CHECK(strcmp(object_getClassName(proxy), "NSUndoManagerProxy") == 0);
    CHECK(proxy != (id)manager);
    CHECK(class_getSuperclass(object_getClass(proxy)) == objc_getClass("NSProxy"));

    /* A C string is copied with the message. */
    group(^{
      char text[] = "text";
      [[manager prepareWithInvocationTarget:model] number:42 text:text];
      text[0] = 'X';
    });
    [manager undo];
    CHECK(is(taken(), "42,text"));

    [manager beginUndoGrouping];
    CHECK(is(raised(^{
               ((void (*)(id, SEL))objc_msgSend)([manager prepareWithInvocationTarget:model],
                                                 sel_registerName("missing"));
             }),
             "NSInvalidArgumentException|*** -[NSProxy doesNotRecognizeSelector:missing] called!"));
    CHECK(is(raised(^{
               id nothing = nil;
               [[manager prepareWithInvocationTarget:nothing] say:@"x"];
             }),
             "NSInvalidArgumentException|*** -[NSProxy doesNotRecognizeSelector:say:] called!"));
    /* The result records one message. */
    CHECK(is(raised(^{
               id const once = [manager prepareWithInvocationTarget:model];
               [once say:@"1"];
               [once say:@"2"];
             }),
             "NSInvalidArgumentException|*** -[NSProxy doesNotRecognizeSelector:say:] called!"));
    [manager endUndoGrouping];
    [manager undo];
    CHECK(is(taken(), "1"));

    /* A result that is never sent a message registers nothing. */
    setup(NO);
    [manager beginUndoGrouping];
    (void)[manager prepareWithInvocationTarget:model];
    say(@"x");
    [manager endUndoGrouping];
    [manager undo];
    CHECK(is(taken(), "x"));

    setup(NO);
    [manager beginUndoGrouping];
    proxy = [manager prepareWithInvocationTarget:model];
    NSString *const described =
        [NSString stringWithFormat:@"<NSUndoManagerProxy: %p>", (void *)proxy];
    CHECK([[proxy description] isEqual:described]);
    /* A message with a result gives nil and is recorded. Not measured: that it is recorded. */
    CHECK([[manager prepareWithInvocationTarget:model] text] == nil);
    [manager endUndoGrouping];
    CHECK(is(state(), ONE));
    CHECK(is(raised(^{
               [manager undo];
             }),
             "none"));
}

static void all_stages(CFRunLoopObserverRef observer, CFRunLoopActivity activity, void *info)
{
    (void)observer;
    (void)info;
    event([NSString
        stringWithFormat:@"%lx:%ld", (unsigned long)activity, (long)[manager groupingLevel]]);
}

static void timer_fired(CFRunLoopTimerRef timer, void *info)
{
    (void)timer;
    (void)info;
}

/* Groups that the run loop closes. Both modes have a timer that never fires, so that a pass in
   them runs at all. */
static void by_event(void)
{
    CFStringRef const other = CFSTR("undo-other-mode");
    CFRunLoopTimerRef const keeps = CFRunLoopTimerCreate(
        kCFAllocatorDefault, CFAbsoluteTimeGetCurrent() + 1e6, 0, 0, 0, timer_fired, NULL);

    CFRunLoopAddTimer(CFRunLoopGetCurrent(), keeps, other);
    CFRunLoopAddTimer(CFRunLoopGetCurrent(), keeps, kCFRunLoopDefaultMode);

    setup(YES);
    watch();
    say(@"a");
    note_state();
    say(@"b");
    pass(kCFRunLoopDefaultMode);
    note_state();
    /* The Checkpoint in front of each state is the one that canRedo posts when note_state asks
       (measured: canRedo posts a Checkpoint); the watchers are on. */
    CHECK(is(taken(), "DidOpen:1 Checkpoint:1 Checkpoint:1 " OPEN
                      " Checkpoint:1 WillClose:1 DidClose:0 Checkpoint:0 Checkpoint:0 " ONE));
    [manager undo];
    CHECK(strncmp(taken(), "Checkpoint:0 Checkpoint:0 WillUndo:0u Checkpoint:0u b a ", 56) == 0);

    setup(YES);
    watch();
    [manager beginUndoGrouping];
    note_state();
    say(@"a");
    [manager endUndoGrouping];
    note_state();
    pass(kCFRunLoopDefaultMode);
    note_state();
    CHECK(is(taken(),
             "DidOpen:1 Checkpoint:1 DidOpen:2 Checkpoint:2 Checkpoint:2 "
             "{level=2 undo=1/0 redo=0/0 undoing=0 redoing=0 enabled=1} Checkpoint:2 WillClose:2 "
             "DidClose:1 Checkpoint:1 Checkpoint:1 "
             "{level=1 undo=1/1 redo=0/0 undoing=0 redoing=0 enabled=1} "
             "Checkpoint:1 WillClose:1 DidClose:0 Checkpoint:0 Checkpoint:0 " ONE));

    /* undo closes the group of the pass itself, and the pass then closes nothing. */
    setup(YES);
    say(@"a");
    [manager undo];
    CHECK(is(taken(), "a"));
    CHECK(is(state(), QUIET));
    pass(kCFRunLoopDefaultMode);
    CHECK(is(state(), QUIET));

    /* The group of the pass, ended by hand, is not opened a second time in the pass. */
    setup(YES);
    say(@"a");
    [manager endUndoGrouping];
    CHECK(is(state(), ONE));
    CHECK(is(raised(^{
               say(@"b");
             }),
             NO_GROUP));
    pass(kCFRunLoopDefaultMode);
    say(@"c");
    CHECK(is(state(), OPEN));

    setup(YES);
    say(@"a");
    pass(kCFRunLoopDefaultMode);
    say(@"b");
    pass(kCFRunLoopDefaultMode);
    CHECK(is(state(), "{level=0 undo=1/2 redo=0/0 undoing=0 redoing=0 enabled=1}"));
    [manager undo];
    CHECK(is(taken(), "b"));
    CHECK(is(state(), ONE));

    /* Only a pass in one of runLoopModes closes. */
    setup(YES);
    say(@"a");
    pass(other);
    CHECK(is(state(), OPEN));
    pass(kCFRunLoopDefaultMode);
    CHECK(is(state(), ONE));
    setup(YES);
    [manager setRunLoopModes:[NSArray arrayWithObject:(id)other]];
    CHECK([[manager runLoopModes] isEqual:[NSArray arrayWithObject:(id)other]]);
    say(@"a");
    pass(kCFRunLoopDefaultMode);
    CHECK(is(state(), OPEN));
    pass(other);
    CHECK(is(state(), ONE));

    /* The pass closes one group: the innermost, whoever opened it. */
    setup(YES);
    [manager beginUndoGrouping];
    say(@"a");
    pass(kCFRunLoopDefaultMode);
    CHECK(is(state(), "{level=1 undo=1/1 redo=0/0 undoing=0 redoing=0 enabled=1}"));
    [manager endUndoGrouping];
    CHECK(is(state(), ONE));

    setup(YES);
    say(@"a");
    [manager setGroupsByEvent:NO];
    pass(kCFRunLoopDefaultMode);
    CHECK(is(state(), OPEN));
    [manager endUndoGrouping];

    setup(YES);
    say(@"a");
    CHECK([manager canUndo]);
    CHECK(is(state(), OPEN));
    pass(kCFRunLoopDefaultMode);

    setup(YES);
    CHECK(is(raised(^{
               [manager endUndoGrouping];
             }),
             NO_BEGIN));
    [manager beginUndoGrouping];
    say(@"a");
    CHECK(is(raised(^{
               [manager undo];
             }),
             TOO_MANY));

    /* After undo closed the group of the pass, the same pass opens another. */
    setup(YES);
    [model setText:@"0"];
    [model change:@"1"];
    [manager undo];
    CHECK(is(state(), "{level=0 undo=0/0 redo=1/1 undoing=0 redoing=0 enabled=1}"));
    say(@"new");
    CHECK(is(state(), OPEN));
    pass(kCFRunLoopDefaultMode);
    CHECK(is(state(), ONE));

    /* A name alone opens the group of the pass. */
    setup(YES);
    [manager setActionName:@"Named"];
    CHECK(is(state(), OPEN));
    pass(kCFRunLoopDefaultMode);
    CHECK(is(state(), ONE));
    CHECK([[manager undoActionName] isEqual:@"Named"]);

    /* Where in the pass: after the observers of order 0 before the timers, ahead of those
       before the sources. */
    setup(YES);
    CFRunLoopObserverContext context = {0, NULL, NULL, NULL, NULL};
    CFRunLoopObserverRef const all = CFRunLoopObserverCreate(
        kCFAllocatorDefault, kCFRunLoopAllActivities, true, 0, all_stages, &context);
    CFRunLoopAddObserver(CFRunLoopGetCurrent(), all, kCFRunLoopDefaultMode);
    say(@"a");
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true);
    CFRunLoopRemoveObserver(CFRunLoopGetCurrent(), all, kCFRunLoopDefaultMode);
    CFRelease(all);
    CHECK(is(taken(), "1:1 2:1 4:0 80:0"));

    /* The waiting close owns the manager until the pass. */
    setup(NO);
    int const base = alive;
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    NSUndoManager *const short_lived = [[NSUndoManager alloc] init];
    UndoLiving *const owned = [[UndoLiving alloc] init];
    [short_lived registerUndoWithTarget:model selector:@selector(say:) object:owned];
    [owned release];
    [short_lived release];
    [pool drain];
    CHECK(alive == base + 1);
    pool = [[NSAutoreleasePool alloc] init];
    pass(kCFRunLoopDefaultMode);
    [pool drain];
    CHECK(alive == base);

    CFRunLoopTimerInvalidate(keeps);
    CFRelease(keeps);
}

static void *on_thread(void *argument)
{
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
    NSUndoManager *const shared = argument;
    NSMutableString *const target = [NSMutableString string];

    [shared beginUndoGrouping];
    [shared registerUndoWithTarget:target selector:@selector(appendString:) object:@"undone"];
    [shared endUndoGrouping];
    [shared undo];
    [shared setGroupsByEvent:YES];
    [shared registerUndoWithTarget:target selector:@selector(appendString:) object:@"+again"];
    /* undo closes the group and takes the close back from this thread's run loop. */
    [shared undo];
    [shared setGroupsByEvent:NO];
    BOOL const right = [target isEqual:@"undone+again"];
    [pool drain];
    return right ? argument : NULL;
}

/* A manager made on one thread and then used on one other. */
static void other_thread(void)
{
    NSUndoManager *const shared = [[NSUndoManager alloc] init];
    pthread_t thread;
    void *result = NULL;

    [shared setGroupsByEvent:NO];
    CHECK(pthread_create(&thread, NULL, on_thread, shared) == 0);
    CHECK(pthread_join(thread, &result) == 0);
    CHECK(result == shared);
    CHECK([shared groupingLevel] == 0 && ![shared canUndo] && ![shared canRedo]);
    [shared release];
}

struct tally undo_checks(void)
{
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

    events = [[NSMutableArray alloc] init];
    watchers = [[NSMutableArray alloc] init];
    basics();
    mismatches();
    levels();
    names();
    removing();
    discardable();
    notifications();
    inside();
    emptied_by_observer();
    retaining();
    invocations();
    by_event();
    other_thread();
    unwatch();
    [manager release];
    manager = nil;
    [model release];
    model = nil;
    [pool drain];
    return (struct tally){checks, failures};
}
