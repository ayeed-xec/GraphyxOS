// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Layers without Objective-C: what a layer keeps, the tree, geometry, and what is on screen at a
// time. A layer belongs to an object of the program, its owner, which holds it and frees it. The
// caller holds the lock of Core Animation around every call.

#ifndef CA_LAYER_H
#define CA_LAYER_H

#include <stddef.h>
#include <stdint.h>

#include "ca_animation.h"

enum ca_property {
#define PROPERTY(number, id, name, type, initial, traits) CA_P_##id = (number),
#include "properties.def"
#undef PROPERTY
    // Not values, but changed and committed like them.
    CA_P_SUBLAYERS = 120,
    CA_P_MASK = 121,
    CA_P_TIMING = 122,
    CA_P_ANIMATIONS = 123,
    CA_PROPERTY_LIMIT = 128,
};

enum {
    CA_TRAIT_ANIMATES = 1,
    CA_TRAIT_FADES = 2,
    CA_TRAIT_LAYOUT = 4,
    CA_TRAIT_DISPLAY = 8,
    CA_TRAIT_GEOMETRY = 16,
};

struct ca_property_info {
    const char *name; // NULL: no such property
    enum ca_type type;
    unsigned traits;
};

struct ca_property_info ca_property_info(unsigned property);
struct ca_value ca_property_initial(unsigned property);
// "position", or "position.x" with its field. False when no layer has it.
bool ca_property_find(const char *path, unsigned *property, enum ca_field *field);

enum ca_status {
    CA_OK,
    CA_SAME,      // nothing was changed
    CA_INVALID,   // a value of the wrong type, a NaN in the geometry, a layer inside itself
    CA_NO_MEMORY, // nothing was changed
};

struct ca_layer;
struct ca_thread;
struct ca_completion;

// What the core needs from outside. All of it is called with the lock held.
struct ca_host {
    void *context;
    // As realloc, with the size the block had; a size of 0 frees.
    void *(*resize)(void *context, void *block, size_t old_size, size_t size);
    void (*retain)(void *context, const void *object);
    // What nobody keeps any more goes away after the core has returned, or during the next call of
    // layout or display, and not before.
    void (*release)(void *context, const void *object);
    // Keeps a layer's owner until some time after the core has returned. False for one that is
    // going away, of which only the memory is left.
    bool (*keep)(void *context, const void *owner);

    // A thread has changes waiting: its next turn of the run loop, or its end, is to flush them.
    void (*arm)(void *context, struct ca_thread *thread);
    // The owner lays its sublayers out, or draws its contents. Both run the program's code, which
    // may change layers on any thread meanwhile, and may leave the core for good: see ca_abandon.
    void (*layout)(void *context, const void *owner);
    void (*display)(void *context, const void *owner);
    // The changes of some layers, all at once. Nothing may be changed during the call.
    void (*send)(void *context, struct ca_layer *const *layers, size_t count, double now);
    void (*started)(void *context, const void *animation);
    void (*stopped)(void *context, const void *animation, bool finished);
    // The block's transaction is committed and its animations are over. Called once; the block
    // is released after it.
    void (*complete)(void *context, const void *block);
};

struct ca_rare; // a value that few layers have
struct ca_entry {
    char *key; // NULL when it was added without one
    struct ca_animation *animation;
    const void *object; // kept; owns the animation
    struct ca_completion *completion;
    bool started; // has its begin time
    bool ended;
    bool stays; // is not removed when it ends
};

struct ca_changes {
    uint64_t bits[CA_PROPERTY_LIMIT / 64];
};

// The fields are for the files of src/model.
struct ca_layer {
    const struct ca_host *host;
    const void *owner;
    struct ca_layer *parent; // also of a mask
    struct ca_layer **children;
    struct ca_layer *mask;
    struct ca_rect bounds;
    struct ca_point position;
    struct ca_point anchor;
    double z;
    float opacity;
    uint32_t switches;
    struct ca_transform *transform; // NULL: the identity
    struct ca_transform *sublayer_transform;
    struct ca_media *media; // NULL: as its parent
    struct ca_rare *rare;   // by rising property
    struct ca_entry *entries;
    struct ca_thread *thread; // whose transaction has a change of it
    struct ca_changes changes;
    uint32_t child_count, child_room;
    uint32_t place; // in the thread's list
    uint16_t rare_count, rare_room;
    uint16_t entry_count, entry_room;
    bool needs_layout, needs_display;
    bool is_mask;
    bool hosted; // something shows the tree of which this is the root
    bool shown;  // a commit put it into a tree that is hosted
};

void ca_layer_init(struct ca_layer *layer, const struct ca_host *host, const void *owner);
// Lets go of everything, its animations and waiting changes too; the sublayers have no superlayer
// then. The layer must have none.
void ca_layer_destroy(struct ca_layer *layer);

struct ca_value ca_layer_get(const struct ca_layer *layer, unsigned property);
// Nil is CA_NONE, for colors and objects.
enum ca_status ca_layer_set(struct ca_layer *layer, unsigned property,
                            const struct ca_value *value);
struct ca_media ca_layer_media(const struct ca_layer *layer);
enum ca_status ca_layer_set_media(struct ca_layer *layer, const struct ca_media *media);

// Puts the child in at the index, or at the end when that is too large, out of any tree it was
// in. Within the same parent the index counts without the child.
enum ca_status ca_layer_insert(struct ca_layer *parent, struct ca_layer *child, size_t index);
void ca_layer_remove(struct ca_layer *layer);                                    // also a mask
enum ca_status ca_layer_set_mask(struct ca_layer *layer, struct ca_layer *mask); // NULL: none
// Only what is shown has a presentation and is animated without being asked. The next commit that
// has the root's CA_P_SUBLAYERS shows its tree; leaving the tree hides a layer at once.
void ca_layer_set_hosted(struct ca_layer *root, bool hosted);
void ca_layer_show(struct ca_layer *layer); // what is new below it, for ca_transaction.c
bool ca_layer_is_inside(const struct ca_layer *layer, const struct ca_layer *ancestor);
// The sublayers, back to front: by zPosition, equal ones as they are in the array. False without
// memory. `out` has room for child_count.
bool ca_layer_order(const struct ca_layer *layer, struct ca_layer **out);
bool ca_layer_sort(const struct ca_host *host, struct ca_layer **list, size_t count);

struct ca_rect ca_layer_frame(const struct ca_layer *layer);
// Sets the size of the bounds so that the frame has the size asked for, which it can unless the
// layer is turned by something else than quarters or has no area; and the position to the anchor
// point's place in the rectangle. So the frame of a turned layer reads back elsewhere unless the
// anchor point is the middle.
enum ca_status ca_layer_set_frame(struct ca_layer *layer, struct ca_rect frame);

// Between a layer and its superlayer, each in its own plane. False when the point cannot be seen
// there.
bool ca_layer_point_up(const struct ca_layer *layer, struct ca_point p, struct ca_point *out);
bool ca_layer_point_down(const struct ca_layer *layer, struct ca_point p, struct ca_point *out);
// From one layer to another of the same tree. Two trees are taken as standing in one place.
bool ca_layer_convert_point(const struct ca_layer *from, const struct ca_layer *to,
                            struct ca_point p, struct ca_point *out);
// The rectangle around the four corners.
bool ca_layer_convert_rect(const struct ca_layer *from, const struct ca_layer *to,
                           struct ca_rect rect, struct ca_rect *out);
// From may be NULL for the time of the host's clock, and so may to.
double ca_layer_convert_time(const struct ca_layer *from, const struct ca_layer *to, double time);

bool ca_layer_contains(const struct ca_layer *layer, struct ca_point p);
// The topmost layer under a point of the superlayer. Hidden and clear layers are not found, nor
// what a mask or a layer that masks to its bounds cuts off; other sublayers also outside the
// bounds.
struct ca_layer *ca_layer_hit(struct ca_layer *layer, struct ca_point p);

// Where a sublayer goes when its superlayer's bounds change from one size to another. The bits of
// the mask are those of CAAutoresizingMask.
struct ca_rect ca_autoresize(unsigned mask, struct ca_rect frame, struct ca_size from,
                             struct ca_size to);

size_t ca_layer_find_animation(const struct ca_layer *layer, const char *key); // entry_count: none
// Puts the layer's values with its animations at the layer's own time into `out`, an initialised
// layer that nothing was set on.
enum ca_status ca_layer_present(const struct ca_layer *layer, double time, struct ca_layer *out);

#endif
