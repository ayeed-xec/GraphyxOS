// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How it holds together:
//
//   - a commit changes the scene in place and notes what each window it touches was before
//     (struct undo), so that it costs what it changes and not what all programs have. A window it
//     destroys is only marked; once nothing can fail any more it is taken out;
//   - the windows lie close together in no order. The table of numbers, the list of each client's
//     windows and `shown` say where one is, and window_remove keeps all three right;
//   - after a restart `order` also has the places of windows that are not back on screen yet.
//     `shown` has not, so that all but the changes of the order see only what is there.

#include "ws_scene.h"

#include <float.h>
#include <stdlib.h>
#include <string.h>

#include "../shared/ws_table.h"
#include "ws_book.h"
#include "ws_cover.h"

#define WS_WINDOW_NUMBER_MAX 0xffffffu
#define WS_DAMAGE_LIMIT 64u

// A test counts the work done in these loops; a plain build does nothing here.
#ifndef WS_WORK
#define WS_WORK(n) ((void)(n))
#endif

struct scene_window {
    struct ws_window window;
    bool reported;
    bool seen;     // while visibility is looked for
    bool noted;    // in the undo of the commit that is being done
    bool going;    // that commit destroys it
    bool returned; // restored and not ordered since: it may have a place in `order`
    struct scene_client *owner;
    size_t next; // of its owner's windows, by place in `windows`; NONE for the last
    size_t previous;
    size_t shown_at; // where `shown` has it, while it is on screen
};

#define NONE SIZE_MAX

// Who has windows. It is forgotten with the last one.
struct scene_client {
    ws_client_id id; // the table's key
    size_t window_count;
    size_t first;     // of its windows, by place in `windows`
    ws_window_id top; // the last restored window that it ordered in
};

struct release_report {
    ws_client_id client;
    uint32_t surface;
};

struct candidate {
    ws_client_id client;
    uint32_t surface;
};

// One entry of the id-to-index table: id 0 is empty, all ones a removed entry.
struct scene_slot {
    ws_window_id id;
    size_t index;
};

#define SLOT_EMPTY ((ws_window_id)0)
#define SLOT_TOMB ((ws_window_id)0xffffffffu)

struct ws_scene {
    uint32_t epoch;
    uint32_t next_count; // low part of the next number this epoch gives out
    struct scene_window *windows;
    size_t window_count;
    size_t window_capacity;
    struct ws_table clients;
    struct scene_slot *slots; // open addressing from window id to index in `windows`
    size_t slot_capacity;     // a power of two, or 0 before the first window
    size_t slot_used;         // slots not empty, removed entries included
    ws_window_id *order;      // remembered places, front to back
    size_t order_count;
    size_t order_capacity;
    struct ws_book *book; // keeps `order` for the next server; may be NULL
    size_t *shown;        // indices in `windows` of those on screen, in `order`, then by level
    size_t shown_count;
    size_t shown_capacity;
    size_t contents_count; // windows with a surface
    bool visible_stale;    // something changed since `visible` was found
    // What the last ws_scene_update_visibility found changed. There is always room for all windows,
    // so that a report needs no memory.
    ws_window_id *changed;
    size_t changed_capacity;
    size_t changed_count;
    size_t changed_next;
    struct ws_rect displays[WS_DISPLAYS_MAX];
    size_t display_count;
    struct ws_region damage;
    bool damage_all; // all of every display is dirty; needs no region memory
    struct release_report *released;
    size_t release_count;
    size_t release_capacity;
};

static size_t id_hash(ws_window_id id)
{
    uint32_t x = id;
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    return (size_t)x;
}

static size_t find_index(const struct ws_scene *scene, ws_window_id id)
{
    if (id == SLOT_EMPTY || id == SLOT_TOMB || scene->slot_capacity == 0)
        return SIZE_MAX;
    size_t mask = scene->slot_capacity - 1;
    size_t pos = id_hash(id) & mask;
    for (size_t n = 0; n < scene->slot_capacity; n++) {
        WS_WORK(1);
        ws_window_id slot = scene->slots[pos].id;
        if (slot == id)
            return scene->slots[pos].index;
        if (slot == SLOT_EMPTY)
            return SIZE_MAX;
        pos = (pos + 1) & mask;
    }
    return SIZE_MAX;
}

static void slots_fill(struct scene_slot *slots, size_t capacity,
                       const struct scene_window *windows, size_t count)
{
    memset(slots, 0, capacity * sizeof(*slots));
    size_t mask = capacity - 1;
    for (size_t i = 0; i < count; i++) {
        ws_window_id id = windows[i].window.id;
        size_t pos = id_hash(id) & mask;
        while (slots[pos].id != SLOT_EMPTY)
            pos = (pos + 1) & mask;
        slots[pos].id = id;
        slots[pos].index = i;
    }
}

// Room for `need` windows, one more than there are. A new table has the size for the windows that
// there are and not for those that were, and room for as many changes as it took to make it.
static bool slots_reserve(struct ws_scene *scene, size_t need)
{
    if ((scene->slot_used + 1) * 2 <= scene->slot_capacity)
        return true;
    size_t capacity = 8;
    while (capacity / 4 < need) {
        if (capacity > SIZE_MAX / 2 / sizeof(*scene->slots))
            return false;
        capacity *= 2;
    }
    struct scene_slot *slots = malloc(capacity * sizeof(*slots));
    if (slots == NULL)
        return false;
    slots_fill(slots, capacity, scene->windows, scene->window_count);
    free(scene->slots);
    scene->slots = slots;
    scene->slot_capacity = capacity;
    scene->slot_used = scene->window_count;
    return true;
}

static void slot_put(struct ws_scene *scene, ws_window_id id, size_t index)
{
    size_t mask = scene->slot_capacity - 1;
    size_t pos = id_hash(id) & mask;
    size_t tomb = SIZE_MAX;
    for (;;) {
        WS_WORK(1);
        ws_window_id slot = scene->slots[pos].id;
        if (slot == id) {
            scene->slots[pos].index = index;
            return;
        }
        if (slot == SLOT_TOMB && tomb == SIZE_MAX)
            tomb = pos;
        if (slot == SLOT_EMPTY)
            break;
        pos = (pos + 1) & mask;
    }
    if (tomb != SIZE_MAX) {
        scene->slots[tomb].id = id;
        scene->slots[tomb].index = index;
        return;
    }
    scene->slots[pos].id = id;
    scene->slots[pos].index = index;
    scene->slot_used++;
}

static void slot_remove(struct ws_scene *scene, ws_window_id id)
{
    if (scene->slot_capacity == 0)
        return;
    size_t mask = scene->slot_capacity - 1;
    size_t pos = id_hash(id) & mask;
    for (size_t n = 0; n < scene->slot_capacity; n++) {
        WS_WORK(1);
        ws_window_id slot = scene->slots[pos].id;
        if (slot == SLOT_EMPTY)
            return;
        if (slot == id) {
            scene->slots[pos].id = SLOT_TOMB;
            scene->slots[pos].index = 0;
            return;
        }
        pos = (pos + 1) & mask;
    }
}

static bool reserve_changed(struct ws_scene *scene, size_t need)
{
    if (need <= scene->changed_capacity)
        return true;
    size_t capacity = scene->changed_capacity ? scene->changed_capacity : 8;
    while (capacity < need) {
        if (capacity > SIZE_MAX / 2 / sizeof(*scene->changed))
            return false;
        capacity *= 2;
    }
    ws_window_id *changed = realloc(scene->changed, capacity * sizeof(*scene->changed));
    if (changed == NULL)
        return false;
    scene->changed = changed;
    scene->changed_capacity = capacity;
    return true;
}

static bool reserve_windows(struct ws_scene *scene, size_t need)
{
    if (need <= scene->window_capacity)
        return true;
    size_t capacity = scene->window_capacity ? scene->window_capacity : 8;
    while (capacity < need) {
        if (capacity > SIZE_MAX / 2 / sizeof(*scene->windows))
            return false;
        capacity *= 2;
    }
    struct scene_window *windows = realloc(scene->windows, capacity * sizeof(*scene->windows));
    if (windows == NULL)
        return false;
    scene->windows = windows;
    scene->window_capacity = capacity;
    return true;
}

static bool reserve_order(struct ws_scene *scene, size_t need)
{
    if (need <= scene->order_capacity)
        return true;
    size_t capacity = scene->order_capacity ? scene->order_capacity : 8;
    while (capacity < need) {
        if (capacity > SIZE_MAX / 2 / sizeof(*scene->order))
            return false;
        capacity *= 2;
    }
    ws_window_id *order = realloc(scene->order, capacity * sizeof(*scene->order));
    if (order == NULL)
        return false;
    scene->order = order;
    scene->order_capacity = capacity;
    return true;
}

static bool reserve_shown(struct ws_scene *scene, size_t need)
{
    if (need <= scene->shown_capacity)
        return true;
    size_t capacity = scene->shown_capacity ? scene->shown_capacity : 8;
    while (capacity < need) {
        if (capacity > SIZE_MAX / 2 / sizeof(*scene->shown))
            return false;
        capacity *= 2;
    }
    size_t *shown = realloc(scene->shown, capacity * sizeof(*scene->shown));
    if (shown == NULL)
        return false;
    scene->shown = shown;
    scene->shown_capacity = capacity;
    return true;
}

static bool reserve_releases(struct ws_scene *scene, size_t need)
{
    if (need <= scene->release_capacity)
        return true;
    size_t capacity = scene->release_capacity ? scene->release_capacity : 8;
    while (capacity < need) {
        if (capacity > SIZE_MAX / 2 / sizeof(*scene->released))
            return false;
        capacity *= 2;
    }
    struct release_report *released = realloc(scene->released, capacity * sizeof(*scene->released));
    if (released == NULL)
        return false;
    scene->released = released;
    scene->release_capacity = capacity;
    return true;
}

static struct scene_client *scene_client(const struct ws_scene *scene, ws_client_id id)
{
    return ws_table_find(&scene->clients, id);
}

static size_t client_window_count(const struct ws_scene *scene, ws_client_id id)
{
    const struct scene_client *client = scene_client(scene, id);
    return client == NULL ? 0 : client->window_count;
}

static void client_forget(struct ws_scene *scene, struct scene_client *client)
{
    if (client->window_count > 0)
        return;
    ws_table_remove(&scene->clients, client);
    free(client);
}

// Adds a new window with this number. On failure nothing has changed.
static bool window_add(struct ws_scene *scene, ws_client_id id, ws_window_id number)
{
    const size_t at = scene->window_count;
    if (!reserve_windows(scene, at + 1) || !reserve_changed(scene, at + 1) ||
        !slots_reserve(scene, at + 1))
        return false;
    struct scene_client *client = scene_client(scene, id);
    if (client == NULL) {
        if (!ws_table_reserve(&scene->clients, 1))
            return false;
        client = malloc(sizeof *client);
        if (client == NULL)
            return false;
        *client = (struct scene_client){.id = id, .first = NONE};
        ws_table_add(&scene->clients, client);
    }
    scene->windows[at] = (struct scene_window){
        .window = {.id = number, .client = id, .alpha = 1.0f},
        .owner = client,
        .next = client->first,
        .previous = NONE,
    };
    if (client->first != NONE)
        scene->windows[client->first].previous = at;
    client->first = at;
    client->window_count++;
    slot_put(scene, number, at);
    scene->window_count++;
    return true;
}

// Takes a window out that `order` and `shown` no longer have. The last one takes its place.
static void window_remove(struct ws_scene *scene, size_t at)
{
    const struct scene_window gone = scene->windows[at];
    if (gone.next != NONE)
        scene->windows[gone.next].previous = gone.previous;
    if (gone.previous != NONE)
        scene->windows[gone.previous].next = gone.next;
    else
        gone.owner->first = gone.next;
    gone.owner->window_count--;
    client_forget(scene, gone.owner);
    slot_remove(scene, gone.window.id);
    const size_t last = --scene->window_count;
    if (at == last)
        return;
    const struct scene_window *moved = &scene->windows[at];
    scene->windows[at] = scene->windows[last];
    if (moved->next != NONE)
        scene->windows[moved->next].previous = at;
    if (moved->previous != NONE)
        scene->windows[moved->previous].next = at;
    else
        moved->owner->first = at;
    if (moved->window.on_screen)
        scene->shown[moved->shown_at] = at;
    slot_put(scene, moved->window.id, at);
}

// What a commit changed, to take it back. Of the order nothing is needed: it changes at the end.
struct undo {
    struct note { // a window before the first op on it
        size_t at;
        struct scene_window was;
    } *notes;
    size_t count;
    ws_window_id top; // of the client
    struct ws_region damage;
    struct release_report *released;
    size_t release_count;
    size_t contents_count;
};

static void undo_free(struct undo *undo)
{
    free(undo->notes);
    free(undo->released);
    ws_region_free(&undo->damage);
}

static bool undo_make(struct undo *undo, const struct ws_scene *scene, size_t ops)
{
    *undo = (struct undo){.release_count = scene->release_count,
                          .contents_count = scene->contents_count};
    undo->notes = malloc(ops * sizeof *undo->notes);
    if (undo->notes == NULL || ws_region_copy(&undo->damage, &scene->damage) != WS_OK)
        goto fail;
    if (scene->release_count > 0) {
        undo->released = malloc(scene->release_count * sizeof *undo->released);
        if (undo->released == NULL)
            goto fail;
        memcpy(undo->released, scene->released, scene->release_count * sizeof *undo->released);
    }
    return true;
fail:
    undo_free(undo);
    return false;
}

static void undo_note(struct undo *undo, struct ws_scene *scene, size_t at)
{
    if (scene->windows[at].noted)
        return;
    if (undo->count == 0)
        undo->top = scene->windows[at].owner->top;
    undo->notes[undo->count++] = (struct note){at, scene->windows[at]};
    scene->windows[at].noted = true;
}

static void undo_do(struct undo *undo, struct ws_scene *scene)
{
    if (undo->count > 0)
        undo->notes[0].was.owner->top = undo->top;
    for (size_t i = 0; i < undo->count; i++)
        scene->windows[undo->notes[i].at] = undo->notes[i].was;
    const struct ws_region damage = scene->damage;
    scene->damage = undo->damage;
    undo->damage = damage;
    if (undo->release_count > 0)
        memcpy(scene->released, undo->released, undo->release_count * sizeof *undo->released);
    scene->release_count = undo->release_count;
    scene->contents_count = undo->contents_count;
    undo_free(undo);
}

// The order while a commit changes it, made for the first op that does: a ring through all places,
// also those of windows that are not back. To look for a place in `order` for every op would let a
// client pay for the windows of all the others.
struct ring {
    struct ring_link { // at places in `windows`, at `end`, and after it for windows that are not
        size_t above;
        size_t below;
        size_t rank; // never falls from front to back; equal ones were put over the lowest of them
        ws_window_id id; // 0 where there is no place
    } *links;
    size_t end; // the one after the last window: above it is the back, below it the front
};

static bool ring_make(struct ring *ring, struct ws_scene *scene)
{
    if (ring->links != NULL)
        return true;
    if (!reserve_order(scene, scene->window_count + scene->order_count)) // for ring_store
        return false;
    ring->end = scene->window_count;
    const size_t size = (ring->end + 1 + scene->order_count) * sizeof *ring->links;
    ring->links = malloc(size);
    if (ring->links == NULL)
        return false;
    memset(ring->links, 0, size);
    size_t above = ring->end, free_at = ring->end + 1;
    for (size_t i = 0; i < scene->order_count; i++) {
        size_t at = find_index(scene, scene->order[i]);
        if (at == SIZE_MAX)
            at = free_at++;
        ring->links[above].below = at;
        ring->links[at] = (struct ring_link){.above = above, .rank = i, .id = scene->order[i]};
        above = at;
    }
    ring->links[above].below = ring->end;
    ring->links[ring->end].above = above;
    ring->links[ring->end].rank = scene->order_count;
    return true;
}

static void ring_remove(const struct ring *ring, size_t at)
{
    WS_WORK(1);
    struct ring_link link = ring->links[at];
    ring->links[link.above].below = link.below;
    ring->links[link.below].above = link.above;
    ring->links[at].id = 0;
}

static void ring_insert_above(const struct ring *ring, size_t at, ws_window_id id, size_t below)
{
    WS_WORK(1);
    size_t above = ring->links[below].above;
    ring->links[at] = (struct ring_link){above, below, ring->links[below].rank, id};
    ring->links[above].below = at;
    ring->links[below].above = at;
}

// A client orders a window in front of all for the first time since it was restored. That is how it
// gives back the order of its own, from back to front, and does not mean to come before others: the
// window goes where it was, but not behind what the client has in place already.
static void ring_return(const struct ring *ring, struct ws_scene *scene, size_t at)
{
    struct scene_client *owner = scene->windows[at].owner;
    const ws_window_id id = scene->windows[at].window.id;
    const size_t top = find_index(scene, owner->top);
    const bool follows = top != SIZE_MAX && scene->windows[top].owner == owner &&
                         scene->windows[top].window.on_screen;
    owner->top = id;
    if (ring->links[at].id == 0) { // it has no place
        ring_insert_above(ring, at, id, ring->links[ring->end].below);
        return;
    }
    if (!follows || ring->links[at].rank < ring->links[top].rank)
        return;
    ring_remove(ring, at);
    ring_insert_above(ring, at, id, top);
}

// Places for windows that never came back must not grow without end: those at the back go first.
static size_t ring_limit(const struct ring *ring, const struct ws_scene *scene, size_t count)
{
    size_t at = ring->links[ring->end].above;
    while (count > WS_BOOK_PLACES && at != ring->end) {
        const size_t above = ring->links[at].above;
        if (at > ring->end || !scene->windows[at].window.on_screen) {
            ring_remove(ring, at);
            count--;
        }
        at = above;
    }
    return count;
}

static void ring_store(const struct ring *ring, struct ws_scene *scene)
{
    scene->order_count = 0;
    for (size_t at = ring->links[ring->end].below; at != ring->end; at = ring->links[at].below)
        scene->order[scene->order_count++] = ring->links[at].id;
    if (scene->book != NULL)
        ws_book_write(scene->book, scene->order, scene->order_count);
}

static void level_merge(const struct ws_scene *scene, size_t *a, size_t *tmp, size_t lo, size_t hi)
{
    if (hi - lo < 2)
        return;
    size_t mid = lo + (hi - lo) / 2;
    level_merge(scene, a, tmp, lo, mid);
    level_merge(scene, a, tmp, mid, hi);
    size_t i = lo, j = mid, k = lo;
    while (i < mid && j < hi) {
        WS_WORK(1);
        bool left = scene->windows[a[i]].window.level >= scene->windows[a[j]].window.level;
        tmp[k++] = left ? a[i++] : a[j++];
    }
    while (i < mid)
        tmp[k++] = a[i++];
    while (j < hi)
        tmp[k++] = a[j++];
    memcpy(a + lo, tmp + lo, (hi - lo) * sizeof(*a));
}

// Makes the order that the ring says, if there is one, and `shown` with it. On failure nothing has
// changed.
static bool order_store(struct ws_scene *scene, const struct ring *ring)
{
    size_t count = scene->order_count;
    if (ring->links != NULL) {
        count = 0;
        for (size_t at = ring->links[ring->end].below; at != ring->end; at = ring->links[at].below)
            count++;
        count = ring_limit(ring, scene, count);
    }
    if (!reserve_shown(scene, count))
        return false;
    size_t *work = NULL;
    if (count > 0) {
        work = malloc(count * sizeof(*work));
        if (work == NULL)
            return false;
    }
    if (ring->links != NULL)
        ring_store(ring, scene);
    count = 0;
    for (size_t i = 0; i < scene->order_count; i++) {
        const size_t at = find_index(scene, scene->order[i]);
        if (at != SIZE_MAX && scene->windows[at].window.on_screen)
            scene->shown[count++] = at;
    }
    scene->shown_count = count;
    level_merge(scene, scene->shown, work, 0, count);
    for (size_t i = 0; i < count; i++)
        scene->windows[scene->shown[i]].shown_at = i;
    free(work);
    return true;
}

static enum ws_status damage_add_clipped(struct ws_scene *scene, struct ws_rect rect)
{
    if (scene->damage_all || ws_rect_empty(rect))
        return WS_OK;
    for (size_t i = 0; i < scene->display_count; i++) {
        struct ws_rect common = ws_rect_intersect(rect, scene->displays[i]);
        if (ws_rect_empty(common))
            continue;
        enum ws_status status = ws_region_add(&scene->damage, common);
        if (status != WS_OK)
            return status;
        if (scene->damage.count > WS_DAMAGE_LIMIT)
            ws_region_simplify(&scene->damage, WS_DAMAGE_LIMIT);
    }
    return WS_OK;
}

// The shadow margin can leave the valid range; intersecting with a display first keeps
// every rectangle given to the region valid.
static enum ws_status damage_add_whole(struct ws_scene *scene, struct ws_rect bounds, bool shadow)
{
    if (scene->damage_all || ws_rect_empty(bounds))
        return WS_OK;
    if (!shadow)
        return damage_add_clipped(scene, bounds);
    int64_t left = (int64_t)bounds.x - WS_SHADOW_MARGIN;
    int64_t top = (int64_t)bounds.y - WS_SHADOW_MARGIN;
    int64_t right = (int64_t)bounds.x + bounds.width + WS_SHADOW_MARGIN;
    int64_t bottom = (int64_t)bounds.y + bounds.height + WS_SHADOW_MARGIN;
    for (size_t i = 0; i < scene->display_count; i++) {
        struct ws_rect display = scene->displays[i];
        int64_t dl = display.x;
        int64_t dt = display.y;
        int64_t dr = (int64_t)display.x + display.width;
        int64_t db = (int64_t)display.y + display.height;
        int64_t l = left > dl ? left : dl;
        int64_t t = top > dt ? top : dt;
        int64_t r = right < dr ? right : dr;
        int64_t b = bottom < db ? bottom : db;
        if (r <= l || b <= t)
            continue;
        struct ws_rect piece = {(int32_t)l, (int32_t)t, (int32_t)(r - l), (int32_t)(b - t)};
        enum ws_status status = ws_region_add(&scene->damage, piece);
        if (status != WS_OK)
            return status;
        if (scene->damage.count > WS_DAMAGE_LIMIT)
            ws_region_simplify(&scene->damage, WS_DAMAGE_LIMIT);
    }
    return WS_OK;
}

// Finds what is seen of the windows on one display; `layers` are those of `shown`.
static bool display_visibility(struct ws_scene *scene, struct ws_rect display,
                               const struct ws_cover_layer *layers)
{
    struct ws_cover cover;
    if (ws_cover_start(&cover, &display, 1, layers, scene->shown_count, UINT32_MAX) != WS_OK)
        return false;
    while (ws_cover_next(&cover)) {
        for (size_t i = 0; i < cover.span_count; i++) {
            if (cover.spans[i].layer != WS_COVER_NOTHING)
                scene->windows[scene->shown[cover.spans[i].layer]].seen = true;
        }
    }
    ws_cover_end(&cover);
    return true;
}

// How many windows of the client that commits show each of its surfaces, made for the first op of a
// commit that needs it: to look at every window for every op would let a client pay for what the
// others have. Sorted, and no hash table, because a client chooses its numbers.
struct uses {
    struct surface_use {
        uint32_t surface;
        uint32_t windows;
    } *at;
    size_t count;
};

static struct surface_use *use_find(const struct uses *uses, uint32_t surface)
{
    size_t low = 0;
    size_t high = uses->count;
    while (low < high) { // the first that is not below it
        WS_WORK(1);
        size_t middle = low + (high - low) / 2;
        if (uses->at[middle].surface < surface)
            low = middle + 1;
        else
            high = middle;
    }
    return &uses->at[low];
}

static void uses_sink(const struct uses *uses, size_t at, size_t count)
{
    struct surface_use item = uses->at[at];
    for (;;) {
        WS_WORK(1);
        size_t child = 2 * at + 1;
        if (child >= count)
            break;
        if (child + 1 < count && uses->at[child].surface < uses->at[child + 1].surface)
            child++;
        if (uses->at[child].surface <= item.surface)
            break;
        uses->at[at] = uses->at[child];
        at = child;
    }
    uses->at[at] = item;
}

// Has every surface that the client's windows show or an op names.
static bool uses_make(struct uses *uses, const struct ws_scene *scene, ws_client_id client,
                      const struct ws_op *ops, size_t count)
{
    if (uses->at != NULL)
        return true;
    size_t most = client_window_count(scene, client) + count;
    uses->at = malloc(most * sizeof *uses->at);
    if (uses->at == NULL)
        return false;
    size_t n = 0;
    for (size_t i = scene_client(scene, client)->first; i != NONE; i = scene->windows[i].next) {
        const struct ws_window *window = &scene->windows[i].window;
        if (window->surface != 0)
            uses->at[n++] = (struct surface_use){window->surface, 1};
    }
    for (size_t i = 0; i < count; i++) {
        if (ops[i].kind == WS_OP_SET_SURFACE && ops[i].u.contents.surface != 0)
            uses->at[n++] = (struct surface_use){ops[i].u.contents.surface, 0};
    }
    for (size_t i = n / 2; i-- > 0;)
        uses_sink(uses, i, n);
    for (size_t i = n; i-- > 1;) {
        struct surface_use largest = uses->at[0];
        uses->at[0] = uses->at[i];
        uses->at[i] = largest;
        uses_sink(uses, 0, i);
    }
    for (size_t i = 0; i < n; i++) { // each surface once
        if (uses->count > 0 && uses->at[uses->count - 1].surface == uses->at[i].surface)
            uses->at[uses->count - 1].windows += uses->at[i].windows;
        else
            uses->at[uses->count++] = uses->at[i];
    }
    return true;
}

// Each set surface keeps room for the report its end may later require.
static bool release_ensure_for_state(struct ws_scene *scene, size_t candidates)
{
    size_t base = scene->release_count;
    if (candidates > SIZE_MAX - base)
        return false;
    base += candidates;
    return reserve_releases(scene, base + scene->contents_count);
}

static void release_withdraw(struct ws_scene *scene, ws_client_id client, uint32_t surface)
{
    size_t kept = 0;
    for (size_t i = 0; i < scene->release_count; i++) {
        if (scene->released[i].client == client && scene->released[i].surface == surface)
            continue;
        if (kept != i)
            scene->released[kept] = scene->released[i];
        kept++;
    }
    scene->release_count = kept;
}

static void candidate_withdraw(struct candidate *candidates, size_t *count, ws_client_id client,
                               uint32_t surface)
{
    size_t kept = 0;
    for (size_t i = 0; i < *count; i++) {
        if (candidates[i].client == client && candidates[i].surface == surface)
            continue;
        if (kept != i)
            candidates[kept] = candidates[i];
        kept++;
    }
    *count = kept;
}

static void candidate_add(struct candidate *candidates, size_t *count, ws_client_id client,
                          uint32_t surface)
{
    for (size_t i = 0; i < *count; i++) {
        if (candidates[i].client == client && candidates[i].surface == surface)
            return;
    }
    candidates[*count].client = client;
    candidates[*count].surface = surface;
    (*count)++;
}

// There is room, from release_ensure_for_state.
static void finalize_releases(struct ws_scene *scene, const struct uses *uses,
                              const struct candidate *candidates, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        ws_client_id client = candidates[i].client;
        uint32_t surface = candidates[i].surface;
        if (use_find(uses, surface)->windows > 0)
            continue;
        bool already = false;
        for (size_t r = 0; r < scene->release_count && !already; r++)
            already = scene->released[r].client == client && scene->released[r].surface == surface;
        if (!already)
            scene->released[scene->release_count++] = (struct release_report){client, surface};
    }
}

static bool op_kind_valid(uint16_t kind)
{
    switch (kind) {
    case WS_OP_SET_BOUNDS:
    case WS_OP_SET_LEVEL:
    case WS_OP_ORDER:
    case WS_OP_SET_ALPHA:
    case WS_OP_SET_FLAGS:
    case WS_OP_SET_SURFACE:
    case WS_OP_DESTROY:
        return true;
    default:
        return false;
    }
}

static bool surface_op_valid(const struct ws_op *op)
{
    uint32_t surface = op->u.contents.surface;
    uint32_t width = op->u.contents.width;
    uint32_t height = op->u.contents.height;
    struct ws_rect damage = op->u.contents.damage;
    if (surface == 0) {
        return width == 0 && height == 0 && damage.x == 0 && damage.y == 0 && damage.width == 0 &&
               damage.height == 0;
    }
    if (width == 0 || height == 0)
        return false;
    if (damage.width < 0 || damage.height < 0)
        return false;
    if (damage.width == 0 || damage.height == 0)
        return true;
    if (damage.x < 0 || damage.y < 0)
        return false;
    int64_t right = (int64_t)damage.x + damage.width;
    int64_t bottom = (int64_t)damage.y + damage.height;
    return right <= (int64_t)width && bottom <= (int64_t)height;
}

enum ws_status ws_scene_set_displays(struct ws_scene *scene, const struct ws_rect *displays,
                                     size_t count)
{
    if (count > WS_DISPLAYS_MAX)
        return WS_ERR_LIMIT;
    if (count > 0 && displays == NULL)
        return WS_ERR_INVALID;
    for (size_t i = 0; i < count; i++) {
        if (!ws_rect_valid(displays[i]) || ws_rect_empty(displays[i]))
            return WS_ERR_INVALID;
    }
    struct ws_region fresh = {0};
    for (size_t i = 0; i < count; i++) {
        if (ws_region_add(&fresh, displays[i]) != WS_OK) {
            ws_region_free(&fresh);
            return WS_ERR_NO_MEMORY;
        }
    }
    if (count > 0)
        memcpy(scene->displays, displays, count * sizeof(*displays));
    scene->display_count = count;
    ws_region_free(&scene->damage);
    scene->damage = fresh;
    scene->damage_all = false;
    scene->visible_stale = true;
    return WS_OK;
}

struct ws_scene *ws_scene_create(uint32_t epoch)
{
    if (epoch < 1 || epoch > WS_EPOCH_MAX)
        return NULL;
    struct ws_scene *scene = malloc(sizeof(*scene));
    if (scene == NULL)
        return NULL;
    memset(scene, 0, sizeof(*scene));
    scene->epoch = epoch;
    scene->next_count = 1;
    return scene;
}

static int by_number(const void *a, const void *b)
{
    const ws_window_id x = *(const ws_window_id *)a;
    const ws_window_id y = *(const ws_window_id *)b;
    return (x > y) - (x < y);
}

// Whether the last server can have written it.
static bool places_valid(const struct ws_scene *scene, const ws_window_id *sorted, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        const uint32_t epoch = sorted[i] >> WS_EPOCH_SHIFT;
        if (epoch == 0 || epoch >= scene->epoch || (sorted[i] & WS_WINDOW_NUMBER_MAX) == 0 ||
            (i > 0 && sorted[i] == sorted[i - 1]))
            return false;
    }
    return true;
}

enum ws_status ws_scene_keep_order(struct ws_scene *scene, struct ws_book *book)
{
    const ws_window_id *places;
    if (scene == NULL || book == NULL || scene->window_count > 0 || scene->book != NULL)
        return WS_ERR_INVALID;
    const size_t count = ws_book_read(book, &places);
    if (count > 0) {
        if (!reserve_order(scene, count))
            return WS_ERR_NO_MEMORY;
        memcpy(scene->order, places, count * sizeof *places);
        qsort(scene->order, count, sizeof *scene->order, by_number);
        if (places_valid(scene, scene->order, count)) {
            memcpy(scene->order, places, count * sizeof *places);
            scene->order_count = count;
        }
    }
    scene->book = book;
    return WS_OK;
}

void ws_scene_destroy(struct ws_scene *scene)
{
    if (scene == NULL)
        return;
    for (size_t i = 0; i < scene->clients.count; i++)
        free(scene->clients.items[i]);
    free(scene->clients.items);
    free(scene->windows);
    free(scene->slots);
    free(scene->order);
    free(scene->shown);
    free(scene->changed);
    ws_region_free(&scene->damage);
    free(scene->released);
    free(scene);
}

enum ws_status ws_scene_window_create(struct ws_scene *scene, ws_client_id client,
                                      ws_window_id *out)
{
    if (scene == NULL)
        return WS_ERR_INVALID;
    if (client_window_count(scene, client) >= WS_SCENE_MAX_WINDOWS_PER_CLIENT)
        return WS_ERR_LIMIT;
    if (scene->next_count > WS_WINDOW_NUMBER_MAX)
        return WS_ERR_LIMIT;
    ws_window_id id = ((uint32_t)scene->epoch << WS_EPOCH_SHIFT) | scene->next_count;
    if (!window_add(scene, client, id))
        return WS_ERR_NO_MEMORY;
    scene->next_count++;
    if (out != NULL)
        *out = id;
    return WS_OK;
}

uint32_t ws_scene_numbers_left(const struct ws_scene *scene)
{
    return WS_WINDOW_NUMBER_MAX + 1 - scene->next_count;
}

enum ws_status ws_scene_window_restore(struct ws_scene *scene, ws_client_id client, ws_window_id id)
{
    if (scene == NULL)
        return WS_ERR_INVALID;
    uint32_t number_epoch = id >> WS_EPOCH_SHIFT;
    uint32_t count = id & WS_WINDOW_NUMBER_MAX;
    if (count == 0 || number_epoch == 0 || number_epoch > scene->epoch)
        return WS_ERR_INVALID;
    if (number_epoch == scene->epoch && count > scene->next_count - 1)
        return WS_ERR_INVALID;
    if (find_index(scene, id) != SIZE_MAX)
        return WS_ERR_NOT_OWNER;
    if (client_window_count(scene, client) >= WS_SCENE_MAX_WINDOWS_PER_CLIENT)
        return WS_ERR_LIMIT;
    if (!window_add(scene, client, id))
        return WS_ERR_NO_MEMORY;
    scene->windows[scene->window_count - 1].returned = true;
    return WS_OK;
}

static enum ws_status apply_surface(struct ws_scene *scene, struct scene_window *entry,
                                    ws_client_id client, const struct ws_op *op,
                                    const struct uses *uses, struct candidate *candidates,
                                    size_t *candidate_count)
{
    if (!surface_op_valid(op))
        return WS_ERR_INVALID;
    struct ws_window *window = &entry->window;
    uint32_t new_surface = op->u.contents.surface;
    uint32_t new_width = op->u.contents.width;
    uint32_t new_height = op->u.contents.height;
    struct ws_rect damage = op->u.contents.damage;
    uint32_t old_surface = window->surface;
    uint32_t old_width = window->surface_width;
    uint32_t old_height = window->surface_height;
    bool old_has = old_surface != 0;
    bool new_has = new_surface != 0;
    if (!old_has && !new_has)
        return WS_OK;
    bool size_changed = old_width != new_width || old_height != new_height;
    enum ws_status status;
    if (!old_has || !new_has || size_changed) {
        if (!window->on_screen)
            status = WS_OK;
        else {
            bool shadow = old_has != new_has && (window->flags & WS_WINDOW_SHADOW) != 0;
            status = damage_add_whole(scene, window->bounds, shadow);
        }
        if (status != WS_OK)
            return status;
    }
    else if (window->on_screen && damage.width > 0 && damage.height > 0 &&
             !ws_rect_empty(window->bounds)) {
        int64_t bounds_w = window->bounds.width;
        int64_t bounds_h = window->bounds.height;
        int64_t surface_w = new_width;
        int64_t surface_h = new_height;
        int64_t dx1 = (int64_t)damage.x + damage.width;
        int64_t dy1 = (int64_t)damage.y + damage.height;
        int64_t x0 = (int64_t)damage.x * bounds_w / surface_w;
        int64_t x1 = (dx1 * bounds_w + surface_w - 1) / surface_w;
        int64_t y0 = (int64_t)damage.y * bounds_h / surface_h;
        int64_t y1 = (dy1 * bounds_h + surface_h - 1) / surface_h;
        struct ws_rect mapped = {
            window->bounds.x + (int32_t)x0,
            window->bounds.y + (int32_t)y0,
            (int32_t)(x1 - x0),
            (int32_t)(y1 - y0),
        };
        status = damage_add_clipped(scene, mapped);
        if (status != WS_OK)
            return status;
    }
    if (new_has)
        use_find(uses, new_surface)->windows++;
    if (old_has)
        use_find(uses, old_surface)->windows--;
    scene->contents_count += new_has;
    scene->contents_count -= old_has;
    window->surface = new_surface;
    window->surface_width = new_width;
    window->surface_height = new_height;
    if (old_surface != 0 && old_surface != new_surface) {
        if (use_find(uses, old_surface)->windows == 0)
            candidate_add(candidates, candidate_count, client, old_surface);
    }
    if (new_surface != 0) {
        release_withdraw(scene, client, new_surface);
        candidate_withdraw(candidates, candidate_count, client, new_surface);
    }
    if (!release_ensure_for_state(scene, *candidate_count))
        return WS_ERR_NO_MEMORY;
    return WS_OK;
}

static enum ws_status apply_order(struct ws_scene *scene, struct scene_window *entry,
                                  ws_client_id client, const struct ws_op *op, struct ring *ring)
{
    const size_t at = (size_t)(entry - scene->windows);
    ws_window_id id = entry->window.id;
    uint32_t place = op->u.order.place;
    ws_window_id relative = op->u.order.relative;
    if (place != WS_PLACE_OUT && place != WS_PLACE_ABOVE && place != WS_PLACE_BELOW)
        return WS_ERR_INVALID;
    if (place == WS_PLACE_OUT && relative != 0)
        return WS_ERR_INVALID;
    if (relative == id)
        return WS_ERR_INVALID;
    if (!ring_make(ring, scene))
        return WS_ERR_NO_MEMORY;
    const bool returned = entry->returned;
    entry->returned = false;
    size_t beside = SIZE_MAX;
    if (relative != 0) {
        size_t index = beside = find_index(scene, relative);
        if (index != SIZE_MAX && scene->windows[index].going)
            index = SIZE_MAX;
        if (index != SIZE_MAX) {
            if (scene->windows[index].window.client == client) {
                if (!scene->windows[index].window.on_screen)
                    return WS_ERR_INVALID;
            }
            else if (!scene->windows[index].window.on_screen) {
                relative = 0;
            }
        }
        else {
            relative = 0;
        }
    }
    if (place == WS_PLACE_OUT) {
        if (ring->links[at].id != 0)
            ring_remove(ring, at);
        if (!entry->window.on_screen)
            return WS_OK;
        entry->window.on_screen = false;
        bool shadow = (entry->window.flags & WS_WINDOW_SHADOW) != 0;
        return damage_add_whole(scene, entry->window.bounds, shadow);
    }
    bool was_on = entry->window.on_screen;
    size_t old_below = SIZE_MAX, below = SIZE_MAX;
    if (returned && place == WS_PLACE_ABOVE && relative == 0) {
        ring_return(ring, scene, at);
    }
    else {
        if (ring->links[at].id != 0) {
            old_below = ring->links[at].below;
            ring_remove(ring, at);
        }
        below = place == WS_PLACE_ABOVE ? ring->links[ring->end].below : ring->end;
        if (relative != 0)
            below = place == WS_PLACE_ABOVE ? beside : ring->links[beside].below;
        ring_insert_above(ring, at, id, below);
    }
    entry->window.on_screen = true;
    entry->window.was_on_screen = true;
    if (!was_on || below != old_below) {
        bool shadow = (entry->window.flags & WS_WINDOW_SHADOW) != 0;
        return damage_add_whole(scene, entry->window.bounds, shadow);
    }
    return WS_OK;
}

enum ws_status ws_scene_apply(struct ws_scene *scene, ws_client_id client, const struct ws_op *ops,
                              size_t count, size_t *failed)
{
    if (count == 0)
        return WS_OK;
    if (scene == NULL || ops == NULL) {
        if (failed != NULL)
            *failed = 0;
        return WS_ERR_INVALID;
    }
    struct undo undo;
    if (!undo_make(&undo, scene, count)) {
        if (failed != NULL)
            *failed = 0;
        return WS_ERR_NO_MEMORY;
    }
    struct candidate *candidates = malloc(count * sizeof(*candidates));
    struct uses uses = {NULL, 0};
    struct ring ring = {NULL, 0};
    bool order_changed = false;
    if (candidates == NULL) {
        undo_free(&undo);
        if (failed != NULL)
            *failed = 0;
        return WS_ERR_NO_MEMORY;
    }
    size_t candidate_count = 0;
    enum ws_status status = WS_OK;
    size_t fail_index = 0;
    for (size_t i = 0; i < count; i++) {
        const struct ws_op *op = &ops[i];
        if (!op_kind_valid(op->kind)) {
            status = WS_ERR_INVALID;
            fail_index = i;
            goto done;
        }
        size_t wi = find_index(scene, op->window);
        if (wi == SIZE_MAX || scene->windows[wi].going) {
            status = WS_ERR_NOT_FOUND;
            fail_index = i;
            goto done;
        }
        struct scene_window *entry = &scene->windows[wi];
        if (entry->window.client != client) {
            status = WS_ERR_NOT_OWNER;
            fail_index = i;
            goto done;
        }
        undo_note(&undo, scene, wi);
        switch (op->kind) {
        case WS_OP_SET_BOUNDS: {
            if (!ws_rect_valid(op->u.bounds)) {
                status = WS_ERR_INVALID;
                fail_index = i;
                goto done;
            }
            struct ws_rect bounds = op->u.bounds;
            struct ws_rect old = entry->window.bounds;
            if (bounds.x != old.x || bounds.y != old.y || bounds.width != old.width ||
                bounds.height != old.height) {
                if (entry->window.on_screen) {
                    bool shadow = (entry->window.flags & WS_WINDOW_SHADOW) != 0;
                    status = damage_add_whole(scene, old, shadow);
                    if (status != WS_OK)
                        goto done;
                    status = damage_add_whole(scene, bounds, shadow);
                    if (status != WS_OK)
                        goto done;
                }
                entry->window.bounds = bounds;
            }
            break;
        }
        case WS_OP_SET_LEVEL: {
            if (entry->window.level != op->u.level) {
                entry->window.level = op->u.level;
                if (entry->window.on_screen) {
                    order_changed = true;
                    bool shadow = (entry->window.flags & WS_WINDOW_SHADOW) != 0;
                    status = damage_add_whole(scene, entry->window.bounds, shadow);
                    if (status != WS_OK)
                        goto done;
                }
            }
            break;
        }
        case WS_OP_ORDER:
            status = apply_order(scene, entry, client, op, &ring);
            if (status == WS_ERR_NO_MEMORY)
                goto done;
            if (status != WS_OK) {
                fail_index = i;
                goto done;
            }
            break;
        case WS_OP_SET_ALPHA: {
            float alpha = op->u.alpha;
            if (alpha != alpha || alpha > FLT_MAX || alpha < -FLT_MAX) {
                status = WS_ERR_INVALID;
                fail_index = i;
                goto done;
            }
            if (alpha <= 0.0f)
                alpha = 0.0f;
            else if (alpha >= 1.0f)
                alpha = 1.0f;
            if (alpha != entry->window.alpha) {
                entry->window.alpha = alpha;
                if (entry->window.on_screen) {
                    bool shadow = (entry->window.flags & WS_WINDOW_SHADOW) != 0;
                    status = damage_add_whole(scene, entry->window.bounds, shadow);
                    if (status != WS_OK)
                        goto done;
                }
            }
            break;
        }
        case WS_OP_SET_FLAGS: {
            if ((op->u.flags & ~(uint32_t)WS_WINDOW_FLAGS_ALL) != 0) {
                status = WS_ERR_INVALID;
                fail_index = i;
                goto done;
            }
            if (op->u.flags != entry->window.flags) {
                bool shadow = ((entry->window.flags | op->u.flags) & WS_WINDOW_SHADOW) != 0;
                entry->window.flags = op->u.flags;
                if (entry->window.on_screen) {
                    status = damage_add_whole(scene, entry->window.bounds, shadow);
                    if (status != WS_OK)
                        goto done;
                }
            }
            break;
        }
        case WS_OP_SET_SURFACE:
            if (!uses_make(&uses, scene, client, ops, count)) {
                status = WS_ERR_NO_MEMORY;
                goto done;
            }
            status = apply_surface(scene, entry, client, op, &uses, candidates, &candidate_count);
            if (status == WS_ERR_INVALID) {
                fail_index = i;
                goto done;
            }
            if (status != WS_OK)
                goto done;
            break;
        case WS_OP_DESTROY: {
            struct ws_rect bounds = entry->window.bounds;
            bool shadow = (entry->window.flags & WS_WINDOW_SHADOW) != 0;
            uint32_t surface = entry->window.surface;
            const bool placed = entry->window.on_screen || entry->returned;
            if ((placed && !ring_make(&ring, scene)) ||
                (surface != 0 && !uses_make(&uses, scene, client, ops, count))) {
                status = WS_ERR_NO_MEMORY;
                goto done;
            }
            entry->going = true;
            if (placed && ring.links[wi].id != 0)
                ring_remove(&ring, wi);
            if (entry->window.on_screen) {
                status = damage_add_whole(scene, bounds, shadow);
                if (status != WS_OK)
                    goto done;
                entry->window.on_screen = false;
            }
            if (surface != 0) {
                scene->contents_count--;
                if (--use_find(&uses, surface)->windows == 0)
                    candidate_add(candidates, &candidate_count, client, surface);
                if (!release_ensure_for_state(scene, candidate_count)) {
                    status = WS_ERR_NO_MEMORY;
                    goto done;
                }
            }
            break;
        }
        default:
            status = WS_ERR_INVALID;
            fail_index = i;
            goto done;
        }
        if (status == WS_ERR_NO_MEMORY)
            goto done;
        if (status != WS_OK) {
            fail_index = i;
            goto done;
        }
    }
    if ((order_changed || ring.links != NULL) && !order_store(scene, &ring)) {
        status = WS_ERR_NO_MEMORY;
        goto done;
    }
    // Nothing below can fail.
    finalize_releases(scene, &uses, candidates, candidate_count);
    for (size_t i = 0; i < undo.count; i++)
        scene->windows[undo.notes[i].at].noted = false;
    for (size_t i = 0; i < undo.count; i++) {
        size_t at = find_index(scene, undo.notes[i].was.window.id); // others moved meanwhile
        if (scene->windows[at].going)
            window_remove(scene, at);
    }
    scene->changed_count = 0;
    scene->changed_next = 0;
    scene->visible_stale = true;
    free(candidates);
    free(uses.at);
    free(ring.links);
    undo_free(&undo);
    return WS_OK;
done:
    free(candidates);
    free(uses.at);
    free(ring.links);
    undo_do(&undo, scene);
    if (status == WS_ERR_NO_MEMORY)
        fail_index = 0;
    if (failed != NULL)
        *failed = fail_index;
    return status;
}

void ws_scene_client_gone(struct ws_scene *scene, ws_client_id client)
{
    if (scene == NULL)
        return;
    size_t kept_reports = 0;
    for (size_t i = 0; i < scene->release_count; i++) {
        if (scene->released[i].client == client)
            continue;
        if (kept_reports != i)
            scene->released[kept_reports] = scene->released[i];
        kept_reports++;
    }
    scene->release_count = kept_reports;
    struct scene_client *leaving = scene_client(scene, client);
    if (leaving == NULL)
        return;
    bool on_screen = false;
    for (size_t i = leaving->first; i != NONE; i = scene->windows[i].next) {
        struct ws_window *window = &scene->windows[i].window;
        scene->contents_count -= window->surface != 0;
        if (!window->on_screen)
            continue;
        on_screen = true;
        window->on_screen = false; // so that window_remove leaves `shown` to the others
        bool shadow = (window->flags & WS_WINDOW_SHADOW) != 0;
        if (damage_add_whole(scene, window->bounds, shadow) != WS_OK) {
            scene->damage_all = true;
            ws_region_clear(&scene->damage);
        }
    }
    if (on_screen) { // the others stay in their order
        size_t kept = 0;
        for (size_t i = 0; i < scene->order_count; i++) {
            size_t at = find_index(scene, scene->order[i]);
            if (at == SIZE_MAX || scene->windows[at].owner != leaving ||
                scene->windows[at].returned)
                scene->order[kept++] = scene->order[i];
        }
        scene->order_count = kept;
        if (scene->book != NULL)
            ws_book_write(scene->book, scene->order, scene->order_count);
        kept = 0;
        for (size_t i = 0; i < scene->shown_count; i++) {
            size_t at = scene->shown[i];
            if (scene->windows[at].owner == leaving)
                continue;
            scene->windows[at].shown_at = kept;
            scene->shown[kept++] = at;
        }
        scene->shown_count = kept;
    }
    for (size_t left = leaving->window_count; left > 0; left--)
        window_remove(scene, leaving->first);
    scene->visible_stale = true;
}

static void changed_note(struct ws_scene *scene, struct scene_window *entry)
{
    entry->window.visible = entry->seen;
    if (entry->window.visible != entry->reported)
        scene->changed[scene->changed_count++] = entry->window.id;
}

enum ws_status ws_scene_update_visibility(struct ws_scene *scene)
{
    if (scene == NULL)
        return WS_ERR_INVALID;
    if (!scene->visible_stale)
        return WS_OK;
    for (size_t i = 0; i < scene->window_count; i++)
        scene->windows[i].seen = false;
    if (scene->shown_count > 0 && scene->display_count > 0) {
        struct ws_cover_layer *layers = malloc(scene->shown_count * sizeof(*layers));
        if (layers == NULL)
            return WS_ERR_NO_MEMORY;
        for (size_t i = 0; i < scene->shown_count; i++) {
            const struct ws_window *window = &scene->windows[scene->shown[i]].window;
            layers[i].bounds = window->bounds;
            layers[i].covers = (window->flags & WS_WINDOW_OPAQUE) != 0 && window->alpha == 1.0f &&
                               window->surface != 0;
        }
        bool done = true;
        for (size_t i = 0; i < scene->display_count && done; i++)
            done = display_visibility(scene, scene->displays[i], layers);
        free(layers);
        if (!done)
            return WS_ERR_NO_MEMORY;
    }
    scene->changed_count = 0;
    scene->changed_next = 0;
    for (size_t i = 0; i < scene->shown_count; i++)
        changed_note(scene, &scene->windows[scene->shown[i]]);
    for (size_t i = 0; i < scene->window_count; i++) {
        if (!scene->windows[i].window.on_screen)
            changed_note(scene, &scene->windows[i]);
    }
    scene->visible_stale = false;
    return WS_OK;
}

const struct ws_window *ws_scene_find(const struct ws_scene *scene, ws_window_id id)
{
    if (scene == NULL)
        return NULL;
    size_t index = find_index(scene, id);
    if (index == SIZE_MAX)
        return NULL;
    return &scene->windows[index].window;
}

size_t ws_scene_front_to_back(const struct ws_scene *scene, const struct ws_window **out,
                              size_t capacity)
{
    if (scene == NULL)
        return 0;
    for (size_t i = 0; i < scene->shown_count && i < capacity; i++) {
        if (out == NULL)
            break;
        size_t wi = scene->shown[i];
        out[i] = wi >= scene->window_count ? NULL : &scene->windows[wi].window;
    }
    return scene->shown_count;
}

enum ws_status ws_scene_take_damage(struct ws_scene *scene, struct ws_region *out)
{
    if (scene == NULL || out == NULL)
        return WS_ERR_INVALID;
    if (scene->damage_all) {
        struct ws_region all = {0};
        for (size_t i = 0; i < scene->display_count; i++) {
            if (ws_region_add(&all, scene->displays[i]) != WS_OK) {
                ws_region_free(&all);
                return WS_ERR_NO_MEMORY;
            }
        }
        if (ws_region_copy(out, &all) != WS_OK) {
            ws_region_free(&all);
            return WS_ERR_NO_MEMORY;
        }
        ws_region_free(&all);
        ws_region_simplify(out, WS_DAMAGE_LIMIT);
        scene->damage_all = false;
        ws_region_clear(&scene->damage);
        return WS_OK;
    }
    if (ws_region_copy(out, &scene->damage) != WS_OK)
        return WS_ERR_NO_MEMORY;
    ws_region_simplify(out, WS_DAMAGE_LIMIT);
    ws_region_clear(&scene->damage);
    return WS_OK;
}

bool ws_scene_next_visibility(struct ws_scene *scene, ws_window_id *window, bool *visible)
{
    while (scene != NULL && scene->changed_next < scene->changed_count) {
        ws_window_id id = scene->changed[scene->changed_next++];
        size_t index = find_index(scene, id);
        if (index == SIZE_MAX ||
            scene->windows[index].reported == scene->windows[index].window.visible)
            continue; // gone since, or gone and restored
        struct scene_window *entry = &scene->windows[index];
        entry->reported = entry->window.visible;
        if (window != NULL)
            *window = id;
        if (visible != NULL)
            *visible = entry->window.visible;
        return true;
    }
    return false;
}

bool ws_scene_next_released(struct ws_scene *scene, ws_client_id *client, uint32_t *surface)
{
    if (scene == NULL || scene->release_count == 0)
        return false;
    if (client != NULL)
        *client = scene->released[0].client;
    if (surface != NULL)
        *surface = scene->released[0].surface;
    size_t after = scene->release_count - 1;
    if (after > 0)
        memmove(scene->released, scene->released + 1, after * sizeof(*scene->released));
    scene->release_count = after;
    return true;
}
