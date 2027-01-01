// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R247: what the undo probe left open about NSUndoManager: counts and attributes of
// nested groups, removal by target in nested groups, what begin, undo and redo post
// with and without groups by event, and undo, redo and removal sent from inside an
// action.

#import <Foundation/Foundation.h>

#include "../../probe.h"

static NSUndoManager *m;
static NSMutableArray *ev;

@interface Sub : NSUndoManager
@end

@implementation Sub
@end

@interface T : NSObject
@property(copy) NSString *text;
@end

static T *t;

static NSString *st(void)
{
    return [NSString stringWithFormat:@"{level=%ld undo=%d/%lu redo=%d/%lu u=%d r=%d en=%d}",
                                      (long)m.groupingLevel, (int)m.canUndo,
                                      (unsigned long)m.undoCount, (int)m.canRedo,
                                      (unsigned long)m.redoCount, (int)m.isUndoing,
                                      (int)m.isRedoing, (int)m.isUndoRegistrationEnabled];
}

static void e(NSString *s)
{
    [ev addObject:s ?: @"(nil)"];
}

@implementation T
- (void)say:(NSString *)s
{
    e(s ?: @"(nil)");
}

- (void)change:(NSString *)s
{
    [m registerUndoWithTarget:self selector:@selector(change:) object:self.text];
    e([@"set:" stringByAppendingString:s]);
    self.text = s;
}

- (void)clear:(__unused id)o
{
    [m removeAllActions];
    e([@"cleared" stringByAppendingString:st()]);
}

- (void)tryBlock:(void (^)(void))b
{
    @try {
        b();
        e([@"returned" stringByAppendingString:st()]);
    }
    @catch (NSException *x) {
        e([@"raised:" stringByAppendingString:x.reason]);
    }
}
@end

static void say(NSString *s)
{
    [m registerUndoWithTarget:t selector:@selector(say:) object:s];
}

static void grp(void (^b)(void))
{
    [m beginUndoGrouping];
    b();
    [m endUndoGrouping];
}

static void inside(void (^b)(void))
{
    [m registerUndoWithTarget:t selector:@selector(tryBlock:) object:[b copy]];
}

static void watch(void)
{
    for (NSString *n in @[
             NSUndoManagerCheckpointNotification, NSUndoManagerWillUndoChangeNotification,
             NSUndoManagerDidUndoChangeNotification, NSUndoManagerWillRedoChangeNotification,
             NSUndoManagerDidRedoChangeNotification, NSUndoManagerDidOpenUndoGroupNotification,
             NSUndoManagerWillCloseUndoGroupNotification, NSUndoManagerDidCloseUndoGroupNotification
         ])
        (void)[[NSNotificationCenter defaultCenter]
            addObserverForName:n
                        object:m
                         queue:nil
                    usingBlock:^(__unused NSNotification *note) {
                      NSString *s = [[n stringByReplacingOccurrencesOfString:@"NSUndoManager"
                                                                  withString:@""]
                          stringByReplacingOccurrencesOfString:@"Notification"
                                                    withString:@""];
                      e([NSString stringWithFormat:@"%@:%ld%s%s", s, (long)m.groupingLevel,
                                                   m.isUndoing ? "u" : "", m.isRedoing ? "r" : ""]);
                    }];
}

static void pass(NSString *mode)
{
    CFRunLoopRunInMode((__bridge CFStringRef)mode, 0.02, false);
}

// Each case runs in its own process, so a crash or a hang in one is a result and the
// others still print. The parent never touches a run loop; the child sets up its own.
static void run(const char *name, BOOL byEvent, void (^body)(void))
{
    int status = 0;

    fflush(stdout);
    alarm(30);
    pid_t const process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        alarm(10);
        @autoreleasepool {
            ev = [NSMutableArray array];
            NSTimer *const keeps = [NSTimer timerWithTimeInterval:1000
                                                          repeats:NO
                                                            block:^(__unused NSTimer *x){
                                                            }];
            [[NSRunLoop currentRunLoop] addTimer:keeps forMode:@"other-mode"];
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, false);
            m = [NSUndoManager new];
            m.groupsByEvent = byEvent;
            t = [T new];
            @try {
                body();
            }
            @catch (NSException *x) {
                e([NSString stringWithFormat:@"RAISED %@: %@", x.name, x.reason]);
            }
            NSString *all = [ev componentsJoinedByString:@" "];
            all = [all stringByReplacingOccurrencesOfString:@"0x[0-9a-f]+"
                                                 withString:@"<address>"
                                                    options:NSRegularExpressionSearch
                                                      range:NSMakeRange(0, all.length)];
            probe_note(name, "events=<%s>", all.UTF8String);
        }
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) != 0)
        probe_note(name, "signal=%d", signal_of(status));
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    run("count", NO, ^{
      [m beginUndoGrouping];
      grp(^{
        say(@"1");
      });
      say(@"2");
      grp(^{
        say(@"3");
      });
      e(st());
    });
    run("attributes-nested", NO, ^{
      [m beginUndoGrouping];
      [m setActionName:@"Outer"];
      [m setActionUserInfoValue:@"o" forKey:@"k"];
      [m beginUndoGrouping];
      e([NSString stringWithFormat:@"inner-open name=%@ info=%@", m.undoActionName,
                                   [m undoActionUserInfoValueForKey:@"k"]]);
      [m setActionName:@""];
      [m setActionIsDiscardable:YES];
      e([NSString stringWithFormat:@"inner-cleared name=%@ disc=%d", m.undoActionName,
                                   (int)m.undoActionIsDiscardable]);
      [m endUndoGrouping];
      e([NSString stringWithFormat:@"inner-closed name=%@ disc=%d", m.undoActionName,
                                   (int)m.undoActionIsDiscardable]);
      [m setActionIsDiscardable:NO];
      [m endUndoGrouping];
      e([NSString stringWithFormat:@"closed name=%@ disc=%d info=%@", m.undoActionName,
                                   (int)m.undoActionIsDiscardable,
                                   [m undoActionUserInfoValueForKey:@"k"]]);
    });
    run("attributes-closed-below-open", NO, ^{
      grp(^{
        say(@"a");
        [m setActionName:@"Below"];
      });
      [m beginUndoGrouping];
      e([NSString stringWithFormat:@"name=%@", m.undoActionName]);
    });
    run("remove-nested", NO, ^{
      T *const other = [T new];
      grp(^{
        grp(^{
          say(@"mine");
        });
        grp(^{
        });
        [m registerUndoWithTarget:other selector:@selector(say:) object:@"theirs"];
      });
      grp(^{
        grp(^{
          say(@"mine");
        });
      });
      grp(^{
      });
      e(st());
      [m removeAllActionsWithTarget:t];
      e(st());
      [m beginUndoGrouping];
      [m undoNestedGroup];
      e(st());
    });
    run("description", NO, ^{
      e([[Sub new] description]);
      e([[Sub new] undoMenuItemTitle]);
    });
    run("modes-changed", YES, ^{
      say(@"a");
      m.runLoopModes = @[ @"other-mode" ];
      pass(NSDefaultRunLoopMode);
      e(st());
      pass(@"other-mode");
      e(st());
    });
    run("redo-cleared", NO, ^{
      t.text = @"0";
      grp(^{
        [t change:@"1"];
      });
      [m undo];
      [m beginUndoGrouping];
      [m beginUndoGrouping];
      [m endUndoGrouping];
      e(st());
      [m endUndoGrouping];
      e(st());
    });
    /* Nothing asks the manager in between, so every Checkpoint is one of an open or a close. */
    run("by-event-unasked", YES, ^{
      watch();
      say(@"a");
      e(@"|");
      [m beginUndoGrouping];
      e(@"|");
      [m endUndoGrouping];
      e(@"|");
      pass(NSDefaultRunLoopMode);
      e(@"|");
    });
    run("canRedo-by-event", YES, ^{
      watch();
      (void)[m canRedo];
      e(@"|");
      say(@"a");
      e(@"|");
      (void)[m canRedo];
      e(@"|");
      pass(NSDefaultRunLoopMode);
      e(@"|");
      (void)[m canRedo];
    });
    run("begin-by-event", YES, ^{
      say(@"a");
      watch();
      [m beginUndoGrouping];
      e(@"|");
      [m endUndoGrouping];
      e(@"|");
      [m endUndoGrouping];
      e(@"|");
      [m beginUndoGrouping];
      e(st());
    });
    run("begin-while-undoing", NO, ^{
      grp(^{
        inside(^{
          [m beginUndoGrouping];
          say(@"r");
          [m endUndoGrouping];
        });
      });
      watch();
      [m undo];
      e(st());
    });
    run("undo-redo-by-event", YES, ^{
      t.text = @"0";
      [t change:@"1"];
      watch();
      [m undo];
      e(@"|");
      e(st());
      [m redo];
      e(@"|");
      e(st());
      pass(NSDefaultRunLoopMode);
      e(st());
    });
    run("attributes-by-event", YES, ^{
      [m setActionIsDiscardable:YES];
      e(st());
      pass(NSDefaultRunLoopMode);
      [m setActionUserInfoValue:@"v" forKey:@"k"];
      e(st());
    });
    run("nil-target-undone", NO, ^{
      id none = nil;
      SEL volatile null = NULL;
      grp(^{
        [m registerUndoWithTarget:none selector:@selector(say:) object:@"x"];
      });
      [m undo];
      e(st());
      grp(^{
        [m registerUndoWithTarget:t selector:null object:@"x"];
      });
      [m undo];
      e(st());
    });
    run("undo-in-undo-by-event", YES, ^{
      say(@"first");
      pass(NSDefaultRunLoopMode);
      inside(^{
        [m undo];
      });
      pass(NSDefaultRunLoopMode);
      [m undo];
      e(st());
    });
    run("nested-empty-open", NO, ^{
      grp(^{
        say(@"below");
      });
      [m beginUndoGrouping];
      @try {
          [m undoNestedGroup];
          e(st());
      }
      @catch (NSException *x) {
          e(x.reason);
      }
      grp(^{
        say(@"in");
      });
      [m undoNestedGroup];
      @try {
          [m undoNestedGroup];
          e(st());
      }
      @catch (NSException *x) {
          e(x.reason);
      }
    });
    run("undoNestedGroup-in-undo", NO, ^{
      grp(^{
        say(@"first");
      });
      grp(^{
        inside(^{
          [m undoNestedGroup];
        });
      });
      [m undo];
      e(st());
    });
    run("clear-in-undo", NO, ^{
      grp(^{
        say(@"before");
        [m registerUndoWithTarget:t selector:@selector(clear:) object:nil];
      });
      @try {
          [m undo];
      }
      @catch (NSException *x) {
          e(x.reason);
      }
      e(st());
    });
    run("redo-in-redo", NO, ^{
      t.text = @"0";
      grp(^{
        [t change:@"1"];
      });
      [m undo];
      grp(^{
        inside(^{
          inside(^{
            [m redo];
          });
        });
      });
      [m undo];
      e(@"|");
      e(st());
      [m redo];
      e(st());
    });
    run("switched-on-late", NO, ^{
      [m beginUndoGrouping];
      say(@"a");
      m.groupsByEvent = YES;
      [m undo];
      e(st());
    });
    run("switched-off-late", YES, ^{
      say(@"a");
      m.groupsByEvent = NO;
      [m undo];
      e(st());
    });
    run("redo-by-event-open", YES, ^{
      t.text = @"0";
      [t change:@"1"];
      [m undo];
      pass(NSDefaultRunLoopMode);
      [m setActionName:@"N"];
      e(st());
      [m redo];
      e(st());
    });
    run("disabled-by-event", YES, ^{
      [m disableUndoRegistration];
      say(@"a");
      e(st());
      [m enableUndoRegistration];
    });
    run("levels-redo", NO, ^{
      t.text = @"0";
      for (int i = 1; i <= 4; i++)
          grp(^{
            [t change:@(i).stringValue];
          });
      m.levelsOfUndo = 2;
      e(st());
      m.levelsOfUndo = 4;
      for (int i = 5; i <= 6; i++)
          grp(^{
            [t change:@(i).stringValue];
          });
      m.levelsOfUndo = 2;
      [m undo];
      [m undo];
      e(st());
      m.levelsOfUndo = 1;
      e(st());
      [m redo];
      [m redo];
      e(st());
    });
    run("recorded-with-result", NO, ^{
      grp(^{
        (void)[[m prepareWithInvocationTarget:t] description];
        (void)[[m prepareWithInvocationTarget:t] text];
      });
      e(st());
      [m removeAllActionsWithTarget:t];
      e(st());
    });
    run("handler-both-nil", NO, ^{
      id none = nil;
      grp(^{
        [m registerUndoWithTarget:none handler:none];
      });
    });
    run("handler-nil-while-disabled", NO, ^{
      id none = nil;
      [m disableUndoRegistration];
      [m registerUndoWithTarget:t handler:none];
      e(st());
    });
    run("raise-or-checkpoint-first", NO, ^{
      grp(^{
        say(@"a");
      });
      [m beginUndoGrouping];
      say(@"x");
      watch();
      @try {
          [m undoNestedGroup];
      }
      @catch (NSException *x) {
          e(@"raised");
      }
      @try {
          [m undo];
      }
      @catch (NSException *x) {
          e(@"raised");
      }
      e(@"|");
      [m endUndoGrouping];
      [m undo];
      [ev removeAllObjects];
      grp(^{
        inside(^{
          [m redo];
        });
      });
      [m undo];
    });
    return 0;
}
