/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSUndoManager. What is said to be measured is a line of probe foundation/undo (R67) on
 * macOS 26.3; a question that no line settles is marked "open" with its entry in the probe
 * requests of this work.
 *
 * Structure: each of the two stacks is a tree. Its closed top-level groups are an array, oldest
 * first; a group is an array of actions and nested groups in the order they were registered;
 * the groups that are open are a path of their own, outermost first, and a group joins its
 * parent when it is closed. Registering, opening and closing are O(1); undoing is linear in the
 * group undone; removeAllActionsWithTarget: is linear in both stacks, as an action is found by
 * its target only there.
 */

#include "FoundationPrivate.h"

#include <objc/message.h>

NSNotificationName const NSUndoManagerCheckpointNotification =
    @"NSUndoManagerCheckpointNotification";
NSNotificationName const NSUndoManagerWillUndoChangeNotification =
    @"NSUndoManagerWillUndoChangeNotification";
NSNotificationName const NSUndoManagerWillRedoChangeNotification =
    @"NSUndoManagerWillRedoChangeNotification";
NSNotificationName const NSUndoManagerDidUndoChangeNotification =
    @"NSUndoManagerDidUndoChangeNotification";
NSNotificationName const NSUndoManagerDidRedoChangeNotification =
    @"NSUndoManagerDidRedoChangeNotification";
NSNotificationName const NSUndoManagerDidOpenUndoGroupNotification =
    @"NSUndoManagerDidOpenUndoGroupNotification";
NSNotificationName const NSUndoManagerWillCloseUndoGroupNotification =
    @"NSUndoManagerWillCloseUndoGroupNotification";
NSNotificationName const NSUndoManagerDidCloseUndoGroupNotification =
    @"NSUndoManagerDidCloseUndoGroupNotification";
NSString *const NSUndoManagerGroupIsDiscardableKey = @"NSUndoManagerGroupIsDiscardableKey";

enum { ENTRY_GROUP, ENTRY_SELECTOR, ENTRY_INVOCATION, ENTRY_HANDLER };

/* One member of a stack: a group, or an action of one of the three kinds. */
__attribute__((visibility("hidden")))
@interface _NSUndoManagerEntry : NSObject {
  @public
    unsigned char _kind;
    /* Of a group. */
    BOOL _discardable;
    NSMutableArray *_items;
    NSString *_name;
    NSMutableDictionary *_userInfo;
    /* Of an action. The target is not retained (documented, and measured: it is freed while the
       action waits). `_payload` is the argument of a selector, the invocation or the copied
       handler, and is owned. */
    id _target;
    SEL _selector;
    id _payload;
}
@end

@implementation _NSUndoManagerEntry
- (void)dealloc
{
    [_items release];
    [_name release];
    [_userInfo release];
    [_payload release];
    [super dealloc];
}
@end

struct undo_stack {
    NSMutableArray *groups;
    NSMutableArray *open;
    /* The group whose actions are being performed. It has left `groups` and still counts as
       part of the stack (measured: canUndo is YES and undoCount is 0 inside an action). */
    _NSUndoManagerEntry *performing;
};

@interface NSUndoManager ()
- (void)_registerInvocation:(NSInvocation *)invocation target:(id)target;
- (void)_closeEventGroup;
@end

/* The header of NSProxy does not declare it. */
@interface NSProxy (NSUndoManagerProxyDeallocation)
- (void)dealloc;
@end

/* What prepareWithInvocationTarget: gives. It records one message and then has no target
   (measured: a second message to it is not recognized). */
@interface NSUndoManagerProxy : NSProxy {
    NSUndoManager *_manager;
    id _target;
}
- (void)dealloc;
@end

@implementation NSUndoManagerProxy

- (instancetype)_initWithManager:(NSUndoManager *)manager target:(id)target
{
    _manager = [manager retain];
    _target = target;
    return self;
}

- (void)dealloc
{
    [_manager release];
    [super dealloc];
}

- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    return _target != nil ? [_target methodSignatureForSelector:selector] : nil;
}

- (void)forwardInvocation:(NSInvocation *)invocation
{
    id const target = _target;

    _target = nil;
    [_manager _registerInvocation:invocation target:target];
}

@end

/* The header asks for a target; an invocation that waits has none. */
static void ClearTarget(NSInvocation *invocation)
{
    id none = nil;

    [invocation setArgument:&none atIndex:0];
}

static _NSUndoManagerEntry *CreateGroup(void)
{
    _NSUndoManagerEntry *const group = [[_NSUndoManagerEntry alloc] init];

    group->_kind = ENTRY_GROUP;
    group->_items = [[NSMutableArray alloc] init];
    group->_name = @"";
    return group;
}

static _NSUndoManagerEntry *CreateAction(unsigned char kind, id target, id payload)
{
    _NSUndoManagerEntry *const action = [[_NSUndoManagerEntry alloc] init];

    action->_kind = kind;
    action->_target = target;
    action->_payload = payload;
    return action;
}

static NSUInteger CountGroups(NSArray *items)
{
    NSUInteger count = 0;

    for (_NSUndoManagerEntry *each in items)
        if (each->_kind == ENTRY_GROUP)
            count++;
    return count;
}

/* Measured: while a group is open the count is of the groups closed inside it, and not of the
   stack below. Open: whether an action between two nested groups ends the count
   (undo-probes.md, "count"). */
static NSUInteger StackCount(const struct undo_stack *stack)
{
    _NSUndoManagerEntry *const inner =
        stack->performing != nil ? stack->performing : [stack->open lastObject];

    return inner != nil ? CountGroups(inner->_items) : [stack->groups count];
}

static BOOL StackHasAny(const struct undo_stack *stack)
{
    return [stack->groups count] != 0 || [stack->open count] != 0 || stack->performing != nil;
}

/* The group that the name, the user info and the discardability of a stack are read from: the
   outermost open one, which becomes the next top-level group, or else the newest closed one.
   Open: which group answers while several are open (undo-probes.md, "attributes-nested"). */
static _NSUndoManagerEntry *StackTop(const struct undo_stack *stack)
{
    if ([stack->open count] != 0)
        return [stack->open objectAtIndex:0];
    return [stack->groups lastObject];
}

/* Takes the actions of a target out of `items` and out of the groups in it, and the groups
   that this emptied with them. What is taken out goes to `dead` and is released by the caller
   when the walk is over, because releasing an argument can run code that calls the manager.
   Open: whether a nested group that is emptied goes too (undo-probes.md, "remove-nested"). */
static BOOL RemoveTarget(NSMutableArray *items, id target, NSMutableArray *dead)
{
    BOOL changed = NO;
    NSUInteger index = [items count];

    while (index-- > 0) {
        _NSUndoManagerEntry *const each = [items objectAtIndex:index];

        if (each->_kind == ENTRY_GROUP) {
            if (!RemoveTarget(each->_items, target, dead))
                continue;
            changed = YES;
            if ([each->_items count] != 0)
                continue;
        }
        else if (each->_target != target)
            continue;
        [dead addObject:each];
        [items removeObjectAtIndex:index];
        changed = YES;
    }
    return changed;
}

static void StackRemoveTarget(struct undo_stack *stack, id target, NSMutableArray *dead)
{
    RemoveTarget(stack->groups, target, dead);
    /* Measured: a group that is open stays open when it loses its last action. */
    for (_NSUndoManagerEntry *each in stack->open)
        RemoveTarget(each->_items, target, dead);
    if (stack->performing != nil)
        RemoveTarget(stack->performing->_items, target, dead);
}

static void CloseCallout(CFRunLoopObserverRef observer, CFRunLoopActivity activity, void *info)
{
    (void)observer;
    (void)activity;
    [(NSUndoManager *)info _closeEventGroup];
}

static const void *ManagerRetain(const void *info)
{
    return [(id)info retain];
}

static void ManagerRelease(const void *info)
{
    [(id)info release];
}

@implementation NSUndoManager {
    struct undo_stack _undo;
    struct undo_stack _redo;
    NSArray *_modes;
    NSUInteger _levels;
    NSUInteger _disabled;
    BOOL _byEvent;
    BOOL _undoing;
    BOOL _redoing;
    /* The group of this run loop pass was opened, and the close below waits. */
    BOOL _closePending;
    CFRunLoopObserverRef _closeObserver;
}

- (instancetype)init
{
    self = [super init];
    if (self == nil)
        return nil;
    _undo.groups = [[NSMutableArray alloc] init];
    _undo.open = [[NSMutableArray alloc] init];
    _redo.groups = [[NSMutableArray alloc] init];
    _redo.open = [[NSMutableArray alloc] init];
    _modes = [[NSArray alloc] initWithObjects:(NSString *)kCFRunLoopDefaultMode, nil];
    _byEvent = YES;
    return self;
}

- (void)dealloc
{
    /* A waiting close owns the manager, so there is none here unless the count was forced. */
    if (_closeObserver != NULL) {
        CFRunLoopObserverInvalidate(_closeObserver);
        CFRelease(_closeObserver);
    }
    [_undo.groups release];
    [_undo.open release];
    [_undo.performing release];
    [_redo.groups release];
    [_redo.open release];
    [_redo.performing release];
    [_modes release];
    [super dealloc];
}

/* Measured for NSUndoManager itself. Open: the text of a subclass (undo-probes.md,
   "description"). */
- (NSString *)description
{
    return [NSString stringWithFormat:@"%s<%p>", class_getName([self class]), (void *)self];
}

__attribute__((noreturn)) static void RaiseState(NSUndoManager *manager, const char *method,
                                                 const char *problem)
{
    _NSRaise(NSInternalInconsistencyException, @"%s: NSUndoManager %p is in invalid state, %s",
             method, (void *)manager, problem);
}

- (void)_post:(NSNotificationName)name
{
    [[NSNotificationCenter defaultCenter] postNotificationName:name object:self];
}

- (void)_postCheckpoint
{
    [self _post:NSUndoManagerCheckpointNotification];
}

/* Where an action or a group goes now. */
- (struct undo_stack *)_target
{
    return _undoing ? &_redo : &_undo;
}

- (NSInteger)groupingLevel
{
    return (NSInteger)([_undo.open count] + [_redo.open count]);
}

#pragma mark Grouping by event

/* Closes the group of the pass from the run loop of this thread. macOS does it with a perform
   of NSRunLoop in the order NSUndoCloseGroupingRunLoopOrdering (documented, and measured
   between performs of the orders around it), which this Foundation does not have yet. An
   observer that runs once before the timers, in that order, closes at the same place as
   measured: after the observers of order 0 before the timers and ahead of those before the
   sources. As a perform does, it owns the manager until it has run (measured: a manager with
   an open group of the pass is freed after the pass). */
- (void)_scheduleEventClose
{
    CFRunLoopObserverContext context = {0, self, ManagerRetain, ManagerRelease, NULL};
    CFRunLoopRef const runLoop = CFRunLoopGetCurrent();

    _closePending = YES;
    _closeObserver = CFRunLoopObserverCreate(kCFAllocatorDefault, kCFRunLoopBeforeTimers, false,
                                             (CFIndex)NSUndoCloseGroupingRunLoopOrdering,
                                             CloseCallout, &context);
    if (_closeObserver == NULL)
        return;
    /* Open: what a change of runLoopModes does to a close that waits; it stays in the modes it
       was scheduled in, as a perform does (undo-probes.md, "modes-changed"). */
    for (NSString *mode in _modes)
        CFRunLoopAddObserver(runLoop, _closeObserver, (CFStringRef)mode);
}

- (void)_cancelEventClose
{
    CFRunLoopObserverRef const observer = _closeObserver;

    _closePending = NO;
    _closeObserver = NULL;
    if (observer != NULL) {
        CFRunLoopObserverInvalidate(observer);
        CFRelease(observer);
    }
}

- (void)_closeEventGroup
{
    /* The observer's reference may be the last one. */
    [self retain];
    [self _cancelEventClose];
    /* Measured: one group is closed, whichever is innermost; none when groupsByEvent was
       switched off in between or when nothing is open. */
    if (_byEvent && [[self _target]->open count] != 0)
        [self endUndoGrouping];
    [self release];
}

/* Measured: the first registration, begin or name of a pass opens the group; after that group
   was ended by hand in the same pass another registration raises, and after undo closed it
   another registration opens a new one. */
- (BOOL)_opensEventGroup
{
    return _byEvent && !_closePending && !_undoing && !_redoing && [self groupingLevel] == 0;
}

- (void)_openEventGroup
{
    _NSUndoManagerEntry *const group = CreateGroup();

    [_undo.open addObject:group];
    [group release];
    [self _scheduleEventClose];
    /* Measured (event/register-opens-group, where the state asked next is the Checkpoint of
       canRedo): DidOpen alone. */
    [self _post:NSUndoManagerDidOpenUndoGroupNotification];
}

- (BOOL)groupsByEvent
{
    return _byEvent;
}

- (void)setGroupsByEvent:(BOOL)groupsByEvent
{
    _byEvent = groupsByEvent;
}

- (NSArray *)runLoopModes
{
    return [[_modes retain] autorelease];
}

- (void)setRunLoopModes:(NSArray *)runLoopModes
{
    NSArray *const old = _modes;

    _modes = [runLoopModes copy];
    [old release];
}

#pragma mark Groups

- (void)_clearRedo
{
    if ([_redo.groups count] == 0)
        return;
    NSMutableArray *const old = _redo.groups;

    _redo.groups = [[NSMutableArray alloc] init];
    [old release];
}

- (void)_trim
{
    /* One group goes for each group that arrives, so this is as cheap as removing the first
       object of the array is. */
    while (_levels != 0 && [_undo.groups count] > _levels) {
        _NSUndoManagerEntry *const oldest = [[_undo.groups objectAtIndex:0] retain];

        [_undo.groups removeObjectAtIndex:0];
        [oldest release];
    }
}

/* The innermost open group of a stack joins its parent. A group that captured what an undo or a
   redo registered is dropped when that was nothing (measured: no redo after undoing actions
   that register nothing), a group of the program is kept when empty (measured). */
- (void)_closeGroupOn:(struct undo_stack *)stack removingIfEmpty:(BOOL)removing
{
    _NSUndoManagerEntry *const group = [[stack->open lastObject] retain];

    [stack->open removeLastObject];
    if (!removing || [group->_items count] != 0) {
        _NSUndoManagerEntry *const parent = [stack->open lastObject];

        [(parent != nil ? parent->_items : stack->groups) addObject:group];
        if (parent == nil && stack == &_undo) {
            /* Measured: a new top-level group empties the redo stack even with no action in
               it. Open: whether closing a nested group does (undo-probes.md,
               "redo-cleared"). */
            if (!_undoing && !_redoing)
                [self _clearRedo];
            [self _trim];
        }
    }
    [group release];
}

/* Opens the group that captures what the actions of `source` register, with its name, user
   info and discardability (measured: all three move with the group to the other stack). */
- (void)_openCaptureOn:(struct undo_stack *)stack from:(_NSUndoManagerEntry *)source
{
    _NSUndoManagerEntry *const group = CreateGroup();

    group->_name = [source->_name retain];
    group->_userInfo = [source->_userInfo mutableCopy];
    group->_discardable = source->_discardable;
    [stack->open addObject:group];
    [group release];
}

- (void)_closeCaptureOn:(struct undo_stack *)stack
{
    /* Measured: removeAllActions inside an action leaves nothing to close, and the undo ends
       with this exception. */
    if ([stack->open count] == 0)
        RaiseState(self, "_endUndoGroupRemovingIfEmpty:",
                   "endUndoGrouping called with no matching begin\n");
    [self _closeGroupOn:stack removingIfEmpty:YES];
}

- (void)beginUndoGrouping
{
    BOOL const quiet = _undoing || _redoing;
    _NSUndoManagerEntry *group;

    /* Measured: Checkpoint, then DidOpen; with groupsByEvent from level 0 the DidOpen of the
       group of the pass comes first (event/explicit-group-inside: DidOpen:1 Checkpoint:1
       DidOpen:2, and the Checkpoint:2 after it is the one of canRedo, which that case asks).
       The other reading of those lines, that canRedo posts nothing with groupsByEvent and
       each open and close posts a Checkpoint after itself, is asked in R247
       (by-event-unasked, canRedo-by-event). */
    if ([self _opensEventGroup])
        [self _openEventGroup];
    [self _postCheckpoint];
    group = CreateGroup();
    [[self _target]->open addObject:group];
    [group release];
    /* Measured: no DidOpen, WillClose or DidClose for the group an undo or a redo captures in.
       Open: whether a begin that an action sends while undoing posts them (undo-probes.md,
       "begin-while-undoing"). */
    if (!quiet)
        [self _post:NSUndoManagerDidOpenUndoGroupNotification];
}

- (void)endUndoGrouping
{
    BOOL const quiet = _undoing || _redoing;
    struct undo_stack *const stack = [self _target];
    _NSUndoManagerEntry *group;

    if ([stack->open count] == 0)
        RaiseState(self, "_endUndoGroupRemovingIfEmpty:",
                   "endUndoGrouping called with no matching begin\n");
    [self _postCheckpoint];
    if (!quiet)
        [self _post:NSUndoManagerWillCloseUndoGroupNotification];
    /* An observer may have emptied the manager. */
    if ([stack->open count] == 0)
        return;
    group = [[stack->open lastObject] retain];
    [self _closeGroupOn:stack removingIfEmpty:NO];
    if (!quiet) {
        /* Measured: userInfo is nil unless the group is discardable. */
        NSDictionary *const info =
            group->_discardable
                ? [NSDictionary dictionaryWithObject:[NSNumber numberWithBool:YES]
                                              forKey:NSUndoManagerGroupIsDiscardableKey]
                : nil;

        [[NSNotificationCenter defaultCenter]
            postNotificationName:NSUndoManagerDidCloseUndoGroupNotification
                          object:self
                        userInfo:info];
    }
    [group release];
}

#pragma mark Registration

- (void)disableUndoRegistration
{
    _disabled++;
}

- (void)enableUndoRegistration
{
    if (_disabled == 0)
        RaiseState(self, "enableUndoRegistration",
                   "enableUndoRegistration may only be invoked with matching call to "
                   "disableUndoRegistration\n");
    _disabled--;
}

- (BOOL)isUndoRegistrationEnabled
{
    return _disabled == 0;
}

/* The open groups an attribute is set on, after the group of the pass was opened if it is due
   (measured for the name; open for the two others: undo-probes.md, "attributes-by-event"). */
- (NSArray *)_openGroupsFor:(const char *)method problem:(const char *)problem
{
    if ([self _opensEventGroup])
        [self _openEventGroup];
    NSArray *const open = [self _target]->open;

    if ([open count] == 0)
        RaiseState(self, method, problem);
    return open;
}

- (void)_register:(_NSUndoManagerEntry *)action
{
    _NSUndoManagerEntry *group;

    if ([self _opensEventGroup])
        [self _openEventGroup];
    group = [[self _target]->open lastObject];
    if (group == nil)
        RaiseState(self, "_registerUndoObject:", "must begin a group before registering undo\n");
    /* Measured: the redo stack is emptied by the registration, before the group is closed. */
    if (!_undoing && !_redoing)
        [self _clearRedo];
    [group->_items addObject:action];
}

- (void)registerUndoWithTarget:(id)target selector:(SEL)selector object:(id)anObject
{
    /* Measured: nothing is registered and nothing raises while registration is disabled, with
       or without an open group. */
    if (_disabled != 0)
        return;
    /* Open: what becomes of a nil target or a NULL selector; neither raises (measured), and
       here both are kept as actions (undo-probes.md, "nil-target-undone"). */
    _NSUndoManagerEntry *const action =
        [CreateAction(ENTRY_SELECTOR, target, [anObject retain]) autorelease];

    action->_selector = selector;
    [self _register:action];
}

- (void)registerUndoWithTarget:(id)target handler:(void (^)(id))undoHandler
{
    /* The texts are measured, with no space before "cannot". */
    if (target == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[NSUndoManager registerUndoWithTarget:handler:]: targetcannot be nil");
    if (undoHandler == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[NSUndoManager registerUndoWithTarget:handler:]: handlercannot be nil");
    if (_disabled != 0)
        return;
    [self _register:[CreateAction(ENTRY_HANDLER, target, [undoHandler copy]) autorelease]];
}

- (id)prepareWithInvocationTarget:(id)target
{
    /* Measured: the result is an NSUndoManagerProxy and not the manager. */
    return [[[NSUndoManagerProxy alloc] _initWithManager:self target:target] autorelease];
}

- (void)_registerInvocation:(NSInvocation *)invocation target:(id)target
{
    if (_disabled != 0)
        return;
    /* The arguments are retained and the target is not (measured), so the target leaves the
       invocation before the invocation takes its references. */
    ClearTarget(invocation);
    [invocation retainArguments];
    [self _register:[CreateAction(ENTRY_INVOCATION, target, [invocation retain]) autorelease]];
}

#pragma mark Undo and redo

- (void)_perform:(_NSUndoManagerEntry *)action
{
    switch (action->_kind) {
    case ENTRY_SELECTOR:
        /* Measured: a selector without an argument works, one the target lacks raises from the
           target. */
        if (action->_selector != NULL)
            ((void (*)(id, SEL, id))objc_msgSend)(action->_target, action->_selector,
                                                  action->_payload);
        break;
    case ENTRY_INVOCATION: {
        NSInvocation *const invocation = action->_payload;

        [invocation invokeWithTarget:action->_target];
        ClearTarget(invocation);
        break;
    }
    case ENTRY_HANDLER:
        ((void (^)(id))action->_payload)(action->_target);
        break;
    default:
        break;
    }
}

/* Performs what a group holds, newest first, through its nested groups. Each action leaves the
   group before it runs (measured: an action that raises is not tried again and the ones
   before it stay). It stops when the group is no longer the one of the stack, which
   removeAllActions inside an action does. */
- (void)_performItemsOf:(_NSUndoManagerEntry *)group
                 within:(_NSUndoManagerEntry *)top
                     on:(struct undo_stack *)stack
{
    while (stack->performing == top && [group->_items count] != 0) {
        _NSUndoManagerEntry *const each = [[group->_items lastObject] retain];

        [group->_items removeLastObject];
        @try {
            if (each->_kind == ENTRY_GROUP)
                [self _performItemsOf:each within:top on:stack];
            else
                [self _perform:each];
        }
        @finally {
            [each release];
        }
    }
}

- (void)_performGroup:(_NSUndoManagerEntry *)group on:(struct undo_stack *)stack
{
    [self _performItemsOf:group within:group on:stack];
    if (stack->performing == group) {
        stack->performing = nil;
        [group release];
    }
}

- (BOOL)isUndoing
{
    return _undoing;
}

- (BOOL)isRedoing
{
    return _redoing;
}

- (BOOL)canUndo
{
    return StackHasAny(&_undo);
}

- (BOOL)canRedo
{
    /* Measured, and documented: this one posts a Checkpoint, canUndo does not. */
    [self _postCheckpoint];
    return StackHasAny(&_redo);
}

- (NSUInteger)undoCount
{
    return StackCount(&_undo);
}

- (NSUInteger)redoCount
{
    return StackCount(&_redo);
}

- (void)undo
{
    /* Measured: with groupsByEvent the group of the pass is closed first and a later
       registration of the same pass opens a new one; without it an open group raises. Open:
       the same inside an action, where the one open group is the capturing one; it raises
       here (undo-probes.md, "undo-in-undo-by-event"). */
    if (_byEvent && !_undoing && !_redoing && [_undo.open count] == 1) {
        [self endUndoGrouping];
        [self _cancelEventClose];
    }
    if ([self groupingLevel] > 0)
        RaiseState(self, "undo", "undo was called with too many nested undo groups");
    [self _postCheckpoint];
    [self undoNestedGroup];
}

/* The array an undo takes its group from: the members of the innermost open group, or the
   closed groups. Read again after every notification, because an observer may have sent
   removeAllActions, which replaces the arrays. */
- (NSMutableArray *)_undoItems
{
    _NSUndoManagerEntry *const container = [_undo.open lastObject];

    return container != nil ? container->_items : _undo.groups;
}

- (void)undoNestedGroup
{
    _NSUndoManagerEntry *const container = [_undo.open lastObject];
    _NSUndoManagerEntry *last = [[self _undoItems] lastObject];
    NSMutableArray *items;

    /* Measured: inside an open group the newest member has to be a closed group. Open: an open
       group with no member at all, and a call from an action (undo-probes.md,
       "nested-empty-open"); both raise here. */
    if (_undo.performing != nil ||
        (container != nil && (last == nil || last->_kind != ENTRY_GROUP)))
        RaiseState(self, "undoNestedGroup", "call endUndoGrouping before calling this method\n");
    /* An observer or an action may drop the last reference to the manager. */
    [[self retain] autorelease];
    [self _postCheckpoint];
    if ([[self _undoItems] lastObject] == nil)
        return;
    /* Measured: isUndoing is YES from WillUndo to DidUndo, and stays YES when an action
       raises. */
    _undoing = YES;
    [self _post:NSUndoManagerWillUndoChangeNotification];
    items = [self _undoItems];
    last = [items lastObject];
    if (last == nil || last->_kind != ENTRY_GROUP) {
        _undoing = NO;
        return;
    }
    [[last retain] autorelease];
    _undo.performing = [last retain];
    [items removeLastObject];
    [self _postCheckpoint];
    [self _openCaptureOn:&_redo from:last];
    [self _performGroup:last on:&_undo];
    [self _postCheckpoint];
    [self _closeCaptureOn:&_redo];
    [self _post:NSUndoManagerDidUndoChangeNotification];
    _undoing = NO;
}

- (void)redo
{
    _NSUndoManagerEntry *last;

    if (_undoing)
        RaiseState(self, "__redoCommonDoSingle:", "do not invoke this method while undoing\n");
    [self _postCheckpoint];
    if ([_redo.groups lastObject] == nil)
        return;
    [[self retain] autorelease];
    _redoing = YES;
    [self _post:NSUndoManagerWillRedoChangeNotification];
    last = [_redo.groups lastObject];
    if (last == nil) {
        _redoing = NO;
        return;
    }
    [[last retain] autorelease];
    _redo.performing = [last retain];
    [_redo.groups removeLastObject];
    [self _postCheckpoint];
    /* Measured: redo works inside an open group, and its group is then a nested one. */
    [self _openCaptureOn:&_undo from:last];
    [self _performGroup:last on:&_redo];
    /* Measured: two Checkpoints after the actions of a redo, one after those of an undo. */
    [self _postCheckpoint];
    [self _postCheckpoint];
    [self _closeCaptureOn:&_undo];
    [self _post:NSUndoManagerDidRedoChangeNotification];
    _redoing = NO;
}

#pragma mark Limits and removal

- (NSUInteger)levelsOfUndo
{
    return _levels;
}

- (void)setLevelsOfUndo:(NSUInteger)levelsOfUndo
{
    _levels = levelsOfUndo;
    /* Measured: the undo stack is cut at once, the redo stack is not. */
    [self _trim];
}

- (void)removeAllActions
{
    struct undo_stack const undo = _undo, redo = _redo;

    _undo.groups = [[NSMutableArray alloc] init];
    _undo.open = [[NSMutableArray alloc] init];
    _undo.performing = nil;
    _redo.groups = [[NSMutableArray alloc] init];
    _redo.open = [[NSMutableArray alloc] init];
    _redo.performing = nil;
    /* Measured: registration is enabled again, however often it was disabled. Open: whether
       isUndoing is reset when an action calls this (undo-probes.md, "clear-in-undo"); it is
       not here. */
    _disabled = 0;
    /* Released last: an argument that is freed may call the manager. */
    [undo.groups release];
    [undo.open release];
    [undo.performing release];
    [redo.groups release];
    [redo.open release];
    [redo.performing release];
}

- (void)removeAllActionsWithTarget:(id)target
{
    /* Measured: nil removes nothing, and the target is compared by identity. */
    if (target == nil)
        return;
    NSMutableArray *const dead = [[NSMutableArray alloc] init];

    StackRemoveTarget(&_undo, target, dead);
    StackRemoveTarget(&_redo, target, dead);
    [dead release];
}

#pragma mark Attributes of a group

- (void)setActionIsDiscardable:(BOOL)discardable
{
    /* Measured: the mark is the group's, whichever action it follows, and marking a nested
       group marks the groups around it. */
    for (_NSUndoManagerEntry *each in
         [self _openGroupsFor:"setActionIsDiscardable:"
                      problem:"must begin a group before setting undo action discardability\n"])
        each->_discardable = discardable;
}

- (BOOL)undoActionIsDiscardable
{
    _NSUndoManagerEntry *const top = StackTop(&_undo);

    return top != nil && top->_discardable;
}

- (BOOL)redoActionIsDiscardable
{
    _NSUndoManagerEntry *const top = StackTop(&_redo);

    return top != nil && top->_discardable;
}

- (void)setActionName:(NSString *)actionName
{
    /* Measured: nil gives the empty name, and the name of a nested group is the name of the
       groups around it. */
    NSString *const name = actionName != nil ? [actionName copy] : @"";

    @try {
        for (_NSUndoManagerEntry *each in
             [self _openGroupsFor:"_setGroupIdentifier:"
                          problem:"must begin a group before registering undo\n"]) {
            NSString *const old = each->_name;

            each->_name = [name retain];
            [old release];
        }
    }
    @finally {
        [name release];
    }
}

- (NSString *)undoActionName
{
    _NSUndoManagerEntry *const top = StackTop(&_undo);

    return top != nil ? [[top->_name retain] autorelease] : @"";
}

- (NSString *)redoActionName
{
    _NSUndoManagerEntry *const top = StackTop(&_redo);

    return top != nil ? [[top->_name retain] autorelease] : @"";
}

/* The titles are in English: this Foundation has no localized strings yet. */
- (NSString *)undoMenuTitleForUndoActionName:(NSString *)actionName
{
    /* Measured: the name follows as it is, so the empty name leaves a space at the end. */
    return [NSString stringWithFormat:@"Undo %@", actionName];
}

- (NSString *)redoMenuTitleForUndoActionName:(NSString *)actionName
{
    return [NSString stringWithFormat:@"Redo %@", actionName];
}

- (NSString *)undoMenuItemTitle
{
    NSString *const name = [self undoActionName];

    return [name length] != 0 ? [self undoMenuTitleForUndoActionName:name] : @"Undo";
}

- (NSString *)redoMenuItemTitle
{
    NSString *const name = [self redoActionName];

    return [name length] != 0 ? [self redoMenuTitleForUndoActionName:name] : @"Redo";
}

- (void)setActionUserInfoValue:(id)info forKey:(NSUndoManagerUserInfoKey)key
{
    for (_NSUndoManagerEntry *each in
         [self _openGroupsFor:"setActionUserInfoValue:forKey:"
                      problem:"must begin a group before setting undo action user info\n"]) {
        if (info == nil) {
            [each->_userInfo removeObjectForKey:key];
            continue;
        }
        if (each->_userInfo == nil)
            each->_userInfo = [[NSMutableDictionary alloc] init];
        [each->_userInfo setObject:info forKey:key];
    }
}

- (id)undoActionUserInfoValueForKey:(NSUndoManagerUserInfoKey)key
{
    _NSUndoManagerEntry *const top = StackTop(&_undo);

    return top != nil ? [[[top->_userInfo objectForKey:key] retain] autorelease] : nil;
}

- (id)redoActionUserInfoValueForKey:(NSUndoManagerUserInfoKey)key
{
    _NSUndoManagerEntry *const top = StackTop(&_redo);

    return top != nil ? [[[top->_userInfo objectForKey:key] retain] autorelease] : nil;
}

@end
