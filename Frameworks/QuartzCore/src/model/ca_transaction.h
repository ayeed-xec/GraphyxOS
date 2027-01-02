// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Transactions: which layers a thread has changed, when that is committed, the settings that go
// with it, the animations added in it, and its completion block. Time is an argument: the host's
// clock in seconds.

#ifndef CA_TRANSACTION_H
#define CA_TRANSACTION_H

#include "ca_layer.h"

struct ca_transaction {
    bool has_duration, has_disabled, has_curve;
    bool disabled;
    double duration;
    struct ca_curve curve;
    struct ca_completion *completion;
    const void *values; // the host's object for keys of the program's own, kept
};

// One for each thread that changes layers. Zero it and set the host.
struct ca_thread {
    const struct ca_host *host;
    struct ca_transaction *stack; // the implicit one, when open, is the first
    struct ca_layer **layers;     // those changed, or in need of layout or display
    uint32_t depth, room;
    uint32_t layer_count, layer_room;
    bool implicit;
    bool waiting; // changes were there when the outermost explicit one began
    bool flush;   // asked for inside an explicit one
    bool committing;
    uint32_t outer; // during a commit: how many transactions are left when it ends
};

// Ends every transaction, without a commit.
void ca_thread_destroy(struct ca_thread *thread);

enum ca_status ca_begin(struct ca_thread *thread);
// Ends the innermost explicit transaction; CA_INVALID when there is none. The outermost sends
// what was changed, unless changes were waiting when it began: those and its own go together
// with the implicit one.
enum ca_status ca_commit(struct ca_thread *thread, double now);
// Sends all changes and ends the implicit transaction. Inside an explicit one that is put off to
// the end of the outermost.
void ca_flush(struct ca_thread *thread, double now);
// After a layout or display that did not return to ca_commit or ca_flush: ends the transaction
// and those begun inside it. What was not sent goes with the next commit.
void ca_abandon(struct ca_thread *thread);

// The settings of the innermost transaction; without one the implicit one begins.
enum ca_status ca_set_duration(struct ca_thread *thread, double duration);
enum ca_status ca_set_disabled(struct ca_thread *thread, bool disabled);
enum ca_status ca_set_curve(struct ca_thread *thread, const struct ca_curve *curve); // NULL: none
// Takes the place of an earlier block, which then waits only for the animations it already has.
enum ca_status ca_set_completion(struct ca_thread *thread, const void *block); // NULL: none
// The nearest transaction that has the setting says it.
double ca_duration(const struct ca_thread *thread); // 0.25 unless set
bool ca_disabled(const struct ca_thread *thread);
bool ca_curve_set(const struct ca_thread *thread, struct ca_curve *curve);
const void *ca_completion_block(const struct ca_thread *thread);
enum ca_status ca_set_values(struct ca_thread *thread, const void *object);
// Of the innermost transaction at level 0, then of those around it; NULL for one without.
const void *ca_values(const struct ca_thread *thread, uint32_t level);

// Room to record one more layer: ask before a change, so that what was changed can be recorded.
enum ca_status ca_reserve(struct ca_thread *thread);
// Records a change that was made, and asks for the layout or display that follows from it.
void ca_mark(struct ca_thread *thread, struct ca_layer *layer, unsigned property);
// Sets a value and records it.
enum ca_status ca_change(struct ca_thread *thread, struct ca_layer *layer, unsigned property,
                         const struct ca_value *value);
enum ca_status ca_set_needs_layout(struct ca_thread *thread, struct ca_layer *layer);
enum ca_status ca_set_needs_display(struct ca_thread *thread, struct ca_layer *layer);
// Lays out the layer's tree from the topmost layer around it that needs it.
void ca_layout_if_needed(struct ca_layer *layer);
// Drops what waits for the layer.
void ca_forget(struct ca_layer *layer);

// Adds the animation, which `object` owns and which may be changed here: a duration of 0 or less
// becomes the transaction's, and a begin of 0 the layer's time at the commit. It takes the place
// of one with the same key. The key is copied and may be NULL.
enum ca_status ca_add_animation(struct ca_thread *thread, struct ca_layer *layer, const char *key,
                                struct ca_animation *animation, const void *object, bool stays);
enum ca_status ca_remove_animation(struct ca_thread *thread, struct ca_layer *layer,
                                   const char *key); // CA_SAME: there is none
enum ca_status ca_remove_all_animations(struct ca_thread *thread, struct ca_layer *layer);
// The same without recording it, for a layer that goes away.
void ca_drop_animations(struct ca_layer *layer);
// Ends the animations that are over at `now`. Gives the time at which the next one ends, or
// infinity.
double ca_end_animations(struct ca_layer *layer, double now);

#endif
