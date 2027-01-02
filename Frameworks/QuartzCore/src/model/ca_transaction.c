// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ca_transaction.h"

#include <math.h>
#include <string.h>

// Layout and display that go on asking for each other end after so many rounds; what is left waits
// for the next commit.
enum { ROUNDS = 100 };

static void *resize(const struct ca_host *host, void *block, size_t old_size, size_t size)
{
    return host->resize(host->context, block, old_size, size);
}

// The array with room for one more, or NULL with the old one untouched.
static void *grown(const struct ca_host *host, void *array, size_t size, uint32_t *room,
                   uint32_t limit)
{
    if (*room >= limit)
        return NULL;
    uint32_t more = *room == 0 ? 4 : *room > limit / 2 ? limit : *room * 2;
    void *next = resize(host, array, *room * size, more * size);
    if (next != NULL)
        *room = more;
    return next;
}

// Completion. Counted are: the transaction while it is open, each animation added in it, and each
// group of a transaction inside it.

struct ca_completion {
    const struct ca_host *host;
    const void *block;
    struct ca_completion *parent;
    size_t count;
};

static void leave(struct ca_completion *group)
{
    while (group != NULL && --group->count == 0) {
        const struct ca_host *host = group->host;
        struct ca_completion *parent = group->parent;
        host->complete(host->context, group->block);
        host->release(host->context, group->block);
        resize(host, group, sizeof(*group), 0);
        group = parent;
    }
}

static struct ca_completion *nearest(const struct ca_thread *thread, uint32_t depth)
{
    while (depth > 0) {
        if (thread->stack[--depth].completion != NULL)
            return thread->stack[depth].completion;
    }
    return NULL;
}

// The stack.

static enum ca_status push(struct ca_thread *thread)
{
    if (thread->depth == thread->room) {
        struct ca_transaction *more = grown(thread->host, thread->stack, sizeof(*more),
                                            &thread->room, UINT32_MAX / sizeof(*more));
        if (more == NULL)
            return CA_NO_MEMORY;
        thread->stack = more;
    }
    thread->stack[thread->depth++] = (struct ca_transaction){.completion = NULL};
    return CA_OK;
}

static struct ca_completion *pop(struct ca_thread *thread)
{
    struct ca_transaction *t = &thread->stack[--thread->depth];
    struct ca_completion *group = t->completion;
    if (t->values != NULL)
        thread->host->release(thread->host->context, t->values);
    return group;
}

static uint32_t explicit_depth(const struct ca_thread *thread)
{
    return thread->depth - (thread->implicit ? 1 : 0);
}

static enum ca_status open_implicit(struct ca_thread *thread)
{
    if (thread->depth > 0)
        return CA_OK;
    enum ca_status status = push(thread);
    if (status == CA_OK) {
        thread->implicit = true;
        thread->host->arm(thread->host->context, thread);
    }
    return status;
}

void ca_thread_destroy(struct ca_thread *thread)
{
    const struct ca_host *host = thread->host;
    while (thread->layer_count > 0)
        ca_forget(thread->layers[thread->layer_count - 1]);
    while (thread->depth > 0)
        leave(pop(thread));
    resize(host, thread->stack, thread->room * sizeof(thread->stack[0]), 0);
    resize(host, thread->layers, thread->layer_room * sizeof(thread->layers[0]), 0);
    *thread = (struct ca_thread){.host = host};
}

// Layout and display.

// Nothing for one that is going away.
static void call_owner(struct ca_layer *layer, void (*call)(void *, const void *))
{
    const struct ca_host *host = layer->host;
    const void *owner = layer->owner;
    if (host->keep(host->context, owner))
        call(host->context, owner);
}

static struct ca_layer *topmost_in_need(struct ca_layer *layer)
{
    struct ca_layer *top = NULL;
    for (; layer != NULL; layer = layer->parent) {
        if (layer->needs_layout)
            top = layer;
    }
    return top;
}

// The layers from the one being laid out up to where that began. A call may take any of them out
// of the tree, so they are kept before one is made.
struct path {
    const struct ca_layer *layer;
    struct path *up;
    bool kept;
};

static void keep_path(struct path *path)
{
    for (; path != NULL && !path->kept; path = path->up)
        path->kept = path->layer->host->keep(path->layer->host->context, path->layer->owner);
}

// Lays out what needs it in the tree below. Whether that was anything.
static bool layout_tree(struct ca_layer *layer, struct path *up)
{
    struct path path = {layer, up, false};
    bool any = layer->needs_layout;
    if (any) {
        layer->needs_layout = false;
        keep_path(&path);
        layer->host->layout(layer->host->context, layer->owner);
    }
    for (uint32_t i = 0; i < layer->child_count; i++)
        any = layout_tree(layer->children[i], &path) || any;
    return any;
}

void ca_layout_if_needed(struct ca_layer *layer)
{
    const struct ca_host *host = layer->host;
    if (!host->keep(host->context, layer->owner))
        return;
    for (int round = 0; round < ROUNDS; round++) {
        struct ca_layer *top = topmost_in_need(layer);
        // A superlayer that is going away is laid out no more; its sublayers are.
        if (top != NULL && !host->keep(host->context, top->owner))
            top->needs_layout = false;
        else if (!layout_tree(top != NULL ? top : layer, NULL))
            break;
    }
}

// Each round does every layer that is in need at its turn. Calls may add layers and take any away,
// so the list is read anew for each.
static void settle(struct ca_thread *thread)
{
    for (int round = 0; round < ROUNDS; round++) {
        bool again = false;
        for (uint32_t i = 0; i < thread->layer_count; i++) {
            struct ca_layer *layer = thread->layers[i];
            if (!layer->needs_layout)
                continue;
            again = true;
            struct ca_layer *top = topmost_in_need(layer);
            top->needs_layout = false;
            call_owner(top, top->host->layout);
            // The one in the list comes again in the next round when it was not the topmost.
        }
        if (again)
            continue;
        for (uint32_t i = 0; i < thread->layer_count; i++) {
            struct ca_layer *layer = thread->layers[i];
            if (!layer->needs_display)
                continue;
            again = true;
            layer->needs_display = false;
            call_owner(layer, layer->host->display);
        }
        if (!again)
            return;
    }
}

// The commit.

static void start_animations(struct ca_layer *layer, double now)
{
    for (size_t i = 0; i < layer->entry_count; i++) {
        struct ca_entry *e = &layer->entries[i];
        if (e->started)
            continue;
        e->started = true;
        if (e->animation->media.begin == 0)
            e->animation->media.begin = ca_layer_convert_time(NULL, layer, now);
        layer->host->started(layer->host->context, e->object);
    }
}

static void send(struct ca_thread *thread, double now, uint32_t outer)
{
    if (thread->committing || thread->layer_count == 0)
        return;
    const struct ca_host *host = thread->host;
    thread->committing = true;
    thread->outer = outer;
    settle(thread);
    for (uint32_t i = 0; i < thread->layer_count; i++)
        start_animations(thread->layers[i], now);
    for (uint32_t i = 0; i < thread->layer_count; i++) {
        uint64_t changed = thread->layers[i]->changes.bits[CA_P_SUBLAYERS / 64];
        if (changed & (UINT64_C(1) << CA_P_SUBLAYERS % 64 | UINT64_C(1) << CA_P_MASK % 64))
            ca_layer_show(thread->layers[i]);
    }
    if (thread->layer_count > 0)
        host->send(host->context, thread->layers, thread->layer_count, now);
    // A layer that still asks for layout or display stays for the next commit.
    uint32_t kept = 0;
    for (uint32_t i = 0; i < thread->layer_count; i++) {
        struct ca_layer *layer = thread->layers[i];
        layer->changes = (struct ca_changes){{0}};
        if (layer->needs_layout || layer->needs_display) {
            layer->place = kept;
            thread->layers[kept++] = layer;
        }
        else {
            layer->thread = NULL;
        }
    }
    thread->layer_count = kept;
    thread->committing = false;
}

enum ca_status ca_begin(struct ca_thread *thread)
{
    enum ca_status status = push(thread);
    if (status == CA_OK && explicit_depth(thread) == 1)
        thread->waiting = thread->layer_count > 0;
    return status;
}

enum ca_status ca_commit(struct ca_thread *thread, double now)
{
    if (explicit_depth(thread) == 0)
        return CA_INVALID;
    // The transaction is still the current one while its layers are laid out and drawn.
    bool outermost = explicit_depth(thread) == 1;
    if (outermost && !thread->waiting)
        send(thread, now, thread->depth - 1);
    struct ca_completion *group = pop(thread);
    if (outermost && thread->flush)
        ca_flush(thread, now);
    else if (outermost && thread->layer_count > 0)
        open_implicit(thread);
    leave(group);
    return CA_OK;
}

void ca_flush(struct ca_thread *thread, double now)
{
    if (explicit_depth(thread) > 0) {
        thread->flush = true;
        return;
    }
    if (thread->committing)
        return;
    thread->flush = false;
    send(thread, now, thread->depth);
    struct ca_completion *group = thread->implicit ? pop(thread) : NULL;
    thread->implicit = false;
    leave(group);
    // What layout could not settle is done in a turn of its own.
    if (thread->layer_count > 0)
        open_implicit(thread);
}

void ca_abandon(struct ca_thread *thread)
{
    if (!thread->committing)
        return;
    thread->committing = false;
    thread->flush = false;
    while (thread->depth > thread->outer)
        leave(pop(thread));
    if (thread->layer_count > 0)
        open_implicit(thread);
}

// Settings.

static struct ca_transaction *current(struct ca_thread *thread)
{
    if (open_implicit(thread) != CA_OK)
        return NULL;
    return &thread->stack[thread->depth - 1];
}

enum ca_status ca_set_duration(struct ca_thread *thread, double duration)
{
    struct ca_transaction *t = current(thread);
    if (t == NULL)
        return CA_NO_MEMORY;
    t->has_duration = true;
    t->duration = duration;
    return CA_OK;
}

enum ca_status ca_set_disabled(struct ca_thread *thread, bool disabled)
{
    struct ca_transaction *t = current(thread);
    if (t == NULL)
        return CA_NO_MEMORY;
    t->has_disabled = true;
    t->disabled = disabled;
    return CA_OK;
}

enum ca_status ca_set_curve(struct ca_thread *thread, const struct ca_curve *curve)
{
    struct ca_transaction *t = current(thread);
    if (t == NULL)
        return CA_NO_MEMORY;
    t->has_curve = curve != NULL;
    if (curve != NULL)
        t->curve = *curve;
    return CA_OK;
}

enum ca_status ca_set_completion(struct ca_thread *thread, const void *block)
{
    const struct ca_host *host = thread->host;
    struct ca_transaction *t = current(thread);
    if (t == NULL)
        return CA_NO_MEMORY;
    struct ca_completion *group = NULL;
    if (block != NULL) {
        group = resize(host, NULL, 0, sizeof(*group));
        if (group == NULL)
            return CA_NO_MEMORY;
        *group = (struct ca_completion){host, block, nearest(thread, thread->depth - 1), 1};
        if (group->parent != NULL)
            group->parent->count++;
        host->retain(host->context, block);
    }
    struct ca_completion *old = t->completion;
    t->completion = group;
    leave(old);
    return CA_OK;
}

double ca_duration(const struct ca_thread *thread)
{
    for (uint32_t i = thread->depth; i > 0; i--) {
        if (thread->stack[i - 1].has_duration)
            return thread->stack[i - 1].duration;
    }
    return 0.25;
}

bool ca_disabled(const struct ca_thread *thread)
{
    for (uint32_t i = thread->depth; i > 0; i--) {
        if (thread->stack[i - 1].has_disabled)
            return thread->stack[i - 1].disabled;
    }
    return false;
}

bool ca_curve_set(const struct ca_thread *thread, struct ca_curve *curve)
{
    for (uint32_t i = thread->depth; i > 0; i--) {
        if (thread->stack[i - 1].has_curve) {
            *curve = thread->stack[i - 1].curve;
            return true;
        }
    }
    return false;
}

const void *ca_completion_block(const struct ca_thread *thread)
{
    const struct ca_completion *group =
        thread->depth > 0 ? thread->stack[thread->depth - 1].completion : NULL;
    return group != NULL ? group->block : NULL;
}

enum ca_status ca_set_values(struct ca_thread *thread, const void *object)
{
    const struct ca_host *host = thread->host;
    struct ca_transaction *t = current(thread);
    if (t == NULL)
        return CA_NO_MEMORY;
    const void *old = t->values;
    if (object != NULL)
        host->retain(host->context, object);
    t->values = object;
    if (old != NULL)
        host->release(host->context, old);
    return CA_OK;
}

const void *ca_values(const struct ca_thread *thread, uint32_t level)
{
    return level < thread->depth ? thread->stack[thread->depth - 1 - level].values : NULL;
}

// Changes.

enum ca_status ca_reserve(struct ca_thread *thread)
{
    enum ca_status status = open_implicit(thread);
    if (status != CA_OK || thread->layer_count < thread->layer_room)
        return status;
    struct ca_layer **more = grown(thread->host, thread->layers, sizeof(struct ca_layer *),
                                   &thread->layer_room, UINT32_MAX / 16);
    if (more == NULL)
        return CA_NO_MEMORY;
    thread->layers = more;
    return CA_OK;
}

static void record(struct ca_thread *thread, struct ca_layer *layer)
{
    if (layer->thread == thread)
        return;
    // Changes of another thread that wait go with this one's: the layer has one set of values.
    if (layer->thread != NULL) {
        struct ca_changes changes = layer->changes;
        bool needs_layout = layer->needs_layout;
        bool needs_display = layer->needs_display;
        ca_forget(layer);
        layer->changes = changes;
        layer->needs_layout = needs_layout;
        layer->needs_display = needs_display;
    }
    layer->thread = thread;
    layer->place = thread->layer_count;
    thread->layers[thread->layer_count++] = layer;
}

void ca_forget(struct ca_layer *layer)
{
    struct ca_thread *thread = layer->thread;
    layer->changes = (struct ca_changes){{0}};
    layer->needs_layout = false;
    layer->needs_display = false;
    layer->thread = NULL;
    if (thread == NULL)
        return;
    struct ca_layer *last = thread->layers[--thread->layer_count];
    if (last != layer) {
        thread->layers[layer->place] = last;
        last->place = layer->place;
    }
}

void ca_mark(struct ca_thread *thread, struct ca_layer *layer, unsigned property)
{
    unsigned traits =
        property == CA_P_SUBLAYERS ? CA_TRAIT_LAYOUT : ca_property_info(property).traits;
    record(thread, layer);
    layer->changes.bits[property / 64] |= (uint64_t)1 << (property % 64);
    if (traits & CA_TRAIT_LAYOUT)
        layer->needs_layout = true;
    if ((traits & CA_TRAIT_DISPLAY) &&
        ((layer->switches >> CA_P_NEEDS_DISPLAY_ON_BOUNDS_CHANGE) & 1))
        layer->needs_display = true;
}

enum ca_status ca_change(struct ca_thread *thread, struct ca_layer *layer, unsigned property,
                         const struct ca_value *value)
{
    struct ca_value old = ca_layer_get(layer, property);
    if (value->type != CA_NONE && ca_value_equal(&old, value))
        return CA_SAME;
    enum ca_status status = ca_reserve(thread);
    if (status == CA_OK)
        status = ca_layer_set(layer, property, value);
    if (status == CA_OK)
        ca_mark(thread, layer, property);
    return status;
}

enum ca_status ca_set_needs_layout(struct ca_thread *thread, struct ca_layer *layer)
{
    enum ca_status status = ca_reserve(thread);
    if (status == CA_OK) {
        record(thread, layer);
        layer->needs_layout = true;
    }
    return status;
}

enum ca_status ca_set_needs_display(struct ca_thread *thread, struct ca_layer *layer)
{
    enum ca_status status = ca_reserve(thread);
    if (status == CA_OK) {
        record(thread, layer);
        layer->needs_display = true;
    }
    return status;
}

// Animations of a layer.

static void free_key(const struct ca_host *host, char *key)
{
    if (key != NULL)
        resize(host, key, strlen(key) + 1, 0);
}

static void end_entry(const struct ca_layer *layer, struct ca_entry *e, bool finished)
{
    if (e->ended)
        return;
    e->ended = true;
    struct ca_completion *group = e->completion;
    e->completion = NULL;
    layer->host->stopped(layer->host->context, e->object, finished);
    leave(group);
}

static void remove_at(struct ca_layer *layer, size_t i, bool finished)
{
    // Out of the list first: what is called may look at it.
    struct ca_entry e = layer->entries[i];
    layer->entry_count--;
    memmove(&layer->entries[i], &layer->entries[i + 1],
            (layer->entry_count - i) * sizeof(layer->entries[0]));
    end_entry(layer, &e, finished);
    free_key(layer->host, e.key);
    layer->host->release(layer->host->context, e.object);
}

enum ca_status ca_add_animation(struct ca_thread *thread, struct ca_layer *layer, const char *key,
                                struct ca_animation *animation, const void *object, bool stays)
{
    const struct ca_host *host = layer->host;
    enum ca_status status = ca_reserve(thread);
    if (status != CA_OK)
        return status;
    if (layer->entry_count == layer->entry_room) {
        uint32_t room = layer->entry_room;
        struct ca_entry *more = grown(host, layer->entries, sizeof(*more), &room, UINT16_MAX);
        if (more == NULL)
            return CA_NO_MEMORY;
        layer->entries = more;
        layer->entry_room = (uint16_t)room;
    }
    char *copy = NULL;
    if (key != NULL) {
        size_t size = strlen(key) + 1;
        copy = resize(host, NULL, 0, size);
        if (copy == NULL)
            return CA_NO_MEMORY;
        memcpy(copy, key, size);
    }
    if (!(animation->media.duration > 0))
        animation->media.duration = ca_duration(thread);
    struct ca_completion *group = nearest(thread, thread->depth);
    if (group != NULL)
        group->count++;
    host->retain(host->context, object);
    size_t old = key != NULL ? ca_layer_find_animation(layer, key) : layer->entry_count;
    layer->entries[layer->entry_count++] = (struct ca_entry){
        .key = copy,
        .animation = animation,
        .object = object,
        .completion = group,
        .stays = stays,
    };
    ca_mark(thread, layer, CA_P_ANIMATIONS);
    if (old + 1 < layer->entry_count)
        remove_at(layer, old, false);
    return CA_OK;
}

enum ca_status ca_remove_animation(struct ca_thread *thread, struct ca_layer *layer,
                                   const char *key)
{
    size_t i = ca_layer_find_animation(layer, key);
    if (i == layer->entry_count)
        return CA_SAME;
    enum ca_status status = ca_reserve(thread);
    if (status == CA_OK) {
        ca_mark(thread, layer, CA_P_ANIMATIONS);
        remove_at(layer, i, false);
    }
    return status;
}

enum ca_status ca_remove_all_animations(struct ca_thread *thread, struct ca_layer *layer)
{
    if (layer->entry_count == 0)
        return CA_SAME;
    enum ca_status status = ca_reserve(thread);
    if (status == CA_OK) {
        ca_mark(thread, layer, CA_P_ANIMATIONS);
        ca_drop_animations(layer);
    }
    return status;
}

void ca_drop_animations(struct ca_layer *layer)
{
    while (layer->entry_count > 0)
        remove_at(layer, 0, false);
}

double ca_end_animations(struct ca_layer *layer, double now)
{
    double next = INFINITY;
    double time = ca_layer_convert_time(NULL, layer, now);
    for (size_t i = 0; i < layer->entry_count;) {
        struct ca_entry *e = &layer->entries[i];
        if (!e->started || e->ended) {
            i++;
            continue;
        }
        const struct ca_media *media = &e->animation->media;
        if (ca_media_moment(media, time).phase != CA_PHASE_AFTER) {
            double end = media->begin + ca_media_length(media);
            if (isfinite(end)) {
                // A layer that stands still, or runs backwards, never gets there.
                end = ca_layer_convert_time(layer, NULL, end);
                if (end > now)
                    next = fmin(next, end);
            }
            i++;
        }
        else if (e->stays) {
            // The call may add or take away animations.
            struct ca_entry copy = *e;
            e->ended = true;
            e->completion = NULL;
            layer->host->retain(layer->host->context, copy.object);
            end_entry(layer, &copy, true);
            layer->host->release(layer->host->context, copy.object);
            i = 0;
        }
        else {
            remove_at(layer, i, true);
            i = 0;
        }
    }
    return next;
}
