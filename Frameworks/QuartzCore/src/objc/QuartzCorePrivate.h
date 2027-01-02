/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Between the Objective-C classes and the C core. The sources keep their references by hand. */

#ifndef QUARTZCORE_PRIVATE_H
#define QUARTZCORE_PRIVATE_H

#include <QuartzCore/QuartzCore.h>

#include "../model/ca_transaction.h"

#pragma GCC visibility push(hidden)

/* What a layer object keeps. The core's layer is first. */
struct layer_state {
    struct ca_layer core;
    id delegate; /* weak */
    id layout_manager;
    NSString *name;
    NSDictionary *actions;
    NSDictionary *style;
    NSMutableDictionary *values; /* of keys that are no property of CALayer */
    CALayer *model;              /* of a presentation layer: what it is a copy of */
    CALayer *above;              /* of a presentation layer: the superlayer's, once asked for */
    NSString *changed_key;       /* while its action runs, and the value before the change */
    id changed_from;
    CALayer *copy; /* the presentation layer of this turn, which the turn keeps */
    unsigned long copy_turn;
};

struct layer_state *state_of(CALayer *layer);
CALayer *layer_of(const struct ca_layer *core);

/* Host.m */
extern const struct ca_host quartz_host;
/* Each thread may take it again. The program's layout and display run without it, and what the core
   lets go of under it is released after it, so that neither waits for a thread that wants it. */
void lock_layers(void);
void unlock_layers(void);
/* ca_flush or ca_commit, without the lock. An exception from layout or display passes through. */
enum ca_status commit_layers(struct ca_thread *thread, bool flush);
/* The layer, retained, or nil when its last owner has let it go on another thread. Under the lock,
   which keeps the memory of such a one. */
CALayer *retain_layer(const struct ca_layer *core);
struct ca_thread *this_thread(void);
/* Runs the block on the main thread in a turn of its run loop, without the lock. */
void call_on_main(void (^block)(void));
/* Looks for ended animations soon, and from then on at the time when the next one ends. NULL when
   a layer's time has changed. */
void watch_animations(struct ca_layer *layer);
void forget_animations(struct ca_layer *layer);
/* On the main thread a layer has one presentation layer for a turn, which a commit ends. */
unsigned long this_turn(void);
void keep_for_turn(id object);
void end_turn(void);
void raise_no_memory(void) __attribute__((noreturn));
void raise_status(enum ca_status status, id object, NSString *what);

/* Values.m: between objects and the core's values. Nil is CA_NONE; an object that does not fit
   the type is too. */
struct ca_value value_of(id object, enum ca_type type);
id object_of(const struct ca_value *value, unsigned property);
bool media_has_key(NSString *key);
id media_get(const struct ca_media *media, NSString *key);
bool media_set(struct ca_media *media, NSString *key, id value);
NSString *fill_name(enum ca_fill fill);
enum ca_fill fill_named(NSString *name);
/* An accessor for a @dynamic property of the class, which uses valueForKey: and
   setValue:forKey:. */
BOOL resolve_dynamic(Class cls, SEL selector);

/* CAAnimation.m: what the core runs for an animation. It owns everything it points to. */
@interface CAAnimationRecord : NSObject {
  @public
    struct ca_animation animation;
    CAAnimation *object;
    CAAnimationRecord **children;
    struct ca_value *values;
    double *numbers;
    struct ca_curve *curves;
}
/* `layer` says what the previous value is. Nil for a key path that no layer has. */
+ (CAAnimationRecord *)recordFor:(CAAnimation *)animation layer:(CALayer *)layer;
@end

@interface CAAnimation (Private)
- (struct ca_media *)media;
- (struct ca_media *)change; /* the same, for a change: raises when it is sealed */
- (void)seal;
@end

@interface CASpringAnimation (Private)
- (struct ca_spring)spring;
@end

@interface CALayer (Private)
- (void)takeDefaults;
- (void)setMedia:(const struct ca_media *)media;
- (struct ca_media)media;
- (void)refuseChange;
/* For what shows the tree of this layer: a window server context or a renderer. */
- (void)setHosted:(BOOL)hosted;
- (void)invalidateLayout;
@end

@interface CAMediaTimingFunction (Private)
- (struct ca_curve)curve;
@end

@interface CAValueFunction (Private)
- (enum ca_function)function;
@end

#pragma GCC visibility pop

#endif
