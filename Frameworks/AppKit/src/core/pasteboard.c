/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "pasteboard.h"

#include <stdlib.h>
#include <string.h>

// Every distinct type name is kept once for the whole pasteboard, in a block of its own, so
// that the pointers given to readers survive the growth of every array here, and so that
// "does this item have this type" is a comparison of pointers.
struct type_name {
    size_t length;
    uint64_t hash;
    // Where a walk over the items first meets the type. An item never loses a type and
    // items are only added at the end, so this only ever moves towards the start.
    size_t first_item;
    size_t first_place;
    char bytes[];
};

struct slot {
    struct type_name *name;
    void *data; // NULL when promised and when the data is empty
    size_t length;
    bool promised;
};

struct item {
    struct slot *slots;
    size_t count;
    size_t capacity;
};

// One (item, type) pair and its place in the item: without it an item with the most types
// allowed would be searched from the start for every type given to it.
struct place {
    const struct type_name *name; // NULL: free
    size_t item;
    size_t place;
};

struct pasteboard {
    int64_t change_count;
    struct item *items;
    size_t item_count;
    size_t item_capacity;
    // The union, kept sorted by (first_item, first_place) by the writers: the readers take
    // a const pasteboard and may run side by side under a reader's lock, so they cannot
    // build it when asked.
    struct type_name **order;
    size_t order_count;
    size_t order_capacity;
    // Open addressing, a power of two, at most half full; it holds order_count names.
    struct type_name **names;
    size_t names_capacity;
    struct place *places;
    size_t place_count;
    size_t places_capacity;
};

// Doubling keeps the copying linear in total. The old block is untouched on failure.
static void *grown(void *array, size_t *capacity, size_t wanted, size_t element)
{
    if (wanted <= *capacity)
        return array;
    size_t larger = *capacity < 8 ? 8 : *capacity;
    while (larger < wanted) {
        if (larger > SIZE_MAX / 2)
            return NULL;
        larger *= 2;
    }
    if (larger > SIZE_MAX / element)
        return NULL;
    void *moved = realloc(array, larger * element);
    if (moved != NULL)
        *capacity = larger;
    return moved;
}

static uint64_t hash_bytes(const char *bytes, size_t length) // FNV-1a
{
    uint64_t hash = 0xcbf29ce484222325u;
    for (size_t i = 0; i < length; i++) {
        hash ^= (unsigned char)bytes[i];
        hash *= 0x100000001b3u;
    }
    return hash;
}

static size_t folded(uint64_t hash, size_t capacity)
{
    hash ^= hash >> 32; // the multiplications leave the best bits at the top
    return (size_t)(hash & (uint64_t)(capacity - 1));
}

static struct type_name *find_name(const struct pasteboard *pasteboard, const char *type,
                                   size_t length, uint64_t hash)
{
    if (pasteboard->names_capacity == 0)
        return NULL;
    size_t mask = pasteboard->names_capacity - 1;
    for (size_t i = folded(hash, pasteboard->names_capacity);; i = (i + 1) & mask) {
        struct type_name *name = pasteboard->names[i];
        if (name == NULL)
            return NULL;
        if (name->hash == hash && name->length == length && memcmp(name->bytes, type, length) == 0)
            return name;
    }
}

static void enter_name(struct type_name **names, size_t capacity, struct type_name *name)
{
    size_t i = folded(name->hash, capacity);
    while (names[i] != NULL)
        i = (i + 1) & (capacity - 1);
    names[i] = name;
}

static bool reserve_name(struct pasteboard *pasteboard)
{
    if (pasteboard->order_count < pasteboard->names_capacity / 2)
        return true;
    if (pasteboard->names_capacity > SIZE_MAX / 2)
        return false;
    size_t capacity = pasteboard->names_capacity == 0 ? 16 : pasteboard->names_capacity * 2;
    struct type_name **names = calloc(capacity, sizeof *names);
    if (names == NULL)
        return false;
    for (size_t i = 0; i < pasteboard->order_count; i++)
        enter_name(names, capacity, pasteboard->order[i]);
    free(pasteboard->names);
    pasteboard->names = names;
    pasteboard->names_capacity = capacity;
    return true;
}

static uint64_t place_hash(const struct type_name *name, size_t item)
{
    return name->hash ^ (((uint64_t)item + 1) * 0x9e3779b97f4a7c15u);
}

static const struct place *find_place(const struct pasteboard *pasteboard,
                                      const struct type_name *name, size_t item)
{
    if (pasteboard->places_capacity == 0)
        return NULL;
    size_t mask = pasteboard->places_capacity - 1;
    size_t i = folded(place_hash(name, item), pasteboard->places_capacity);
    for (;; i = (i + 1) & mask) {
        const struct place *place = &pasteboard->places[i];
        if (place->name == NULL)
            return NULL;
        if (place->name == name && place->item == item)
            return place;
    }
}

static void enter_place(struct place *places, size_t capacity, struct place place)
{
    size_t i = folded(place_hash(place.name, place.item), capacity);
    while (places[i].name != NULL)
        i = (i + 1) & (capacity - 1);
    places[i] = place;
}

static bool reserve_place(struct pasteboard *pasteboard)
{
    if (pasteboard->place_count < pasteboard->places_capacity / 2)
        return true;
    if (pasteboard->places_capacity > SIZE_MAX / 2)
        return false;
    size_t capacity = pasteboard->places_capacity == 0 ? 16 : pasteboard->places_capacity * 2;
    struct place *places = calloc(capacity, sizeof *places);
    if (places == NULL)
        return false;
    for (size_t i = 0; i < pasteboard->places_capacity; i++) {
        if (pasteboard->places[i].name != NULL)
            enter_place(places, capacity, pasteboard->places[i]);
    }
    free(pasteboard->places);
    pasteboard->places = places;
    pasteboard->places_capacity = capacity;
    return true;
}

// How many types of the union a walk meets before it reaches this place of this item.
static size_t order_index(const struct pasteboard *pasteboard, size_t item, size_t place)
{
    size_t low = 0, high = pasteboard->order_count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        const struct type_name *name = pasteboard->order[middle];
        if (name->first_item < item || (name->first_item == item && name->first_place < place))
            low = middle + 1;
        else
            high = middle;
    }
    return low;
}

static bool valid_type(const char *type, size_t type_length)
{
    return type != NULL && type_length != 0 && type_length <= PASTEBOARD_TYPE_LENGTH_MAX;
}

static const struct slot *find_slot(const struct pasteboard *pasteboard, size_t item,
                                    const char *type, size_t type_length)
{
    const struct type_name *name =
        find_name(pasteboard, type, type_length, hash_bytes(type, type_length));
    if (name == NULL)
        return NULL;
    const struct place *place = find_place(pasteboard, name, item);
    return place == NULL ? NULL : &pasteboard->items[item].slots[place->place];
}

// Both writers of a type. Everything that can fail happens before the first visible change.
static enum pasteboard_status put(struct pasteboard *pasteboard, int64_t change_count, size_t index,
                                  const char *type, size_t type_length, const void *bytes,
                                  size_t length, bool promised)
{
    // A writer that lost the pasteboard is told so whatever else it got wrong: its item
    // numbers belong to contents that are gone.
    if (change_count != pasteboard->change_count)
        return PASTEBOARD_STALE;
    if (index >= pasteboard->item_count || !valid_type(type, type_length))
        return PASTEBOARD_INVALID;
    if (length != 0 && bytes == NULL)
        return PASTEBOARD_INVALID;

    struct item *item = &pasteboard->items[index];
    uint64_t hash = hash_bytes(type, type_length);
    struct type_name *name = find_name(pasteboard, type, type_length, hash);
    const struct place *place = name == NULL ? NULL : find_place(pasteboard, name, index);
    if (place == NULL && item->count >= PASTEBOARD_TYPES_MAX)
        return PASTEBOARD_INVALID;
    size_t at = place == NULL ? item->count : place->place;

    void *copy = NULL;
    if (length != 0) {
        copy = malloc(length);
        if (copy == NULL)
            return PASTEBOARD_NO_MEMORY;
        memcpy(copy, bytes, length);
    }

    if (place == NULL) {
        struct type_name *made = NULL;
        bool room = true;
        if (name == NULL) {
            made = malloc(sizeof *made + type_length);
            struct type_name **order = grown(pasteboard->order, &pasteboard->order_capacity,
                                             pasteboard->order_count + 1, sizeof *order);
            if (order != NULL)
                pasteboard->order = order;
            room = made != NULL && order != NULL && reserve_name(pasteboard);
        }
        struct slot *slots = grown(item->slots, &item->capacity, item->count + 1, sizeof *slots);
        if (slots != NULL)
            item->slots = slots;
        // Room that was made and is not used after a failure stays: capacity is not contents.
        if (!room || slots == NULL || !reserve_place(pasteboard)) {
            free(made);
            free(copy);
            return PASTEBOARD_NO_MEMORY;
        }

        size_t to = order_index(pasteboard, index, item->count);
        if (made != NULL) {
            made->length = type_length;
            made->hash = hash;
            memcpy(made->bytes, type, type_length);
            enter_name(pasteboard->names, pasteboard->names_capacity, made);
            memmove(&pasteboard->order[to + 1], &pasteboard->order[to],
                    (pasteboard->order_count - to) * sizeof *pasteboard->order);
            pasteboard->order_count++;
            name = made;
        }
        else if (name->first_item > index) {
            size_t from = order_index(pasteboard, name->first_item, name->first_place);
            memmove(&pasteboard->order[to + 1], &pasteboard->order[to],
                    (from - to) * sizeof *pasteboard->order);
        }
        if (made != NULL || name->first_item > index) {
            name->first_item = index;
            name->first_place = item->count;
            pasteboard->order[to] = name;
        }
        enter_place(pasteboard->places, pasteboard->places_capacity,
                    (struct place){.name = name, .item = index, .place = item->count});
        pasteboard->place_count++;
        item->slots[item->count] = (struct slot){.name = name};
        item->count++;
    }

    struct slot *slot = &item->slots[at];
    free(slot->data);
    slot->data = copy;
    slot->length = length;
    slot->promised = promised;
    return PASTEBOARD_OK;
}

struct pasteboard *pasteboard_create(void)
{
    return calloc(1, sizeof(struct pasteboard));
}

static void empty(struct pasteboard *pasteboard)
{
    for (size_t i = 0; i < pasteboard->item_count; i++) {
        struct item *item = &pasteboard->items[i];
        for (size_t k = 0; k < item->count; k++)
            free(item->slots[k].data);
        free(item->slots);
    }
    for (size_t i = 0; i < pasteboard->order_count; i++)
        free(pasteboard->order[i]);
    free(pasteboard->items);
    free(pasteboard->order);
    free(pasteboard->names);
    free(pasteboard->places);
    // Nothing is kept for the next contents: a pasteboard that once held a great deal
    // should not hold on to that memory, nor pay for its size at every later clear.
    int64_t change_count = pasteboard->change_count;
    *pasteboard = (struct pasteboard){.change_count = change_count};
}

void pasteboard_destroy(struct pasteboard *pasteboard)
{
    if (pasteboard == NULL)
        return;
    empty(pasteboard);
    free(pasteboard);
}

int64_t pasteboard_change_count(const struct pasteboard *pasteboard)
{
    return pasteboard->change_count;
}

int64_t pasteboard_clear(struct pasteboard *pasteboard)
{
    empty(pasteboard);
    // The header gives no answer for the 2^63rd clear; stopping is defined, wrapping is not.
    if (pasteboard->change_count < INT64_MAX)
        pasteboard->change_count++;
    return pasteboard->change_count;
}

enum pasteboard_status pasteboard_add_item(struct pasteboard *pasteboard, int64_t change_count,
                                           size_t *index)
{
    if (change_count != pasteboard->change_count)
        return PASTEBOARD_STALE;
    if (pasteboard->item_count >= PASTEBOARD_ITEMS_MAX)
        return PASTEBOARD_INVALID;
    struct item *items = grown(pasteboard->items, &pasteboard->item_capacity,
                               pasteboard->item_count + 1, sizeof *items);
    if (items == NULL)
        return PASTEBOARD_NO_MEMORY;
    pasteboard->items = items;
    items[pasteboard->item_count] = (struct item){0};
    if (index != NULL)
        *index = pasteboard->item_count;
    pasteboard->item_count++;
    return PASTEBOARD_OK;
}

enum pasteboard_status pasteboard_set_data(struct pasteboard *pasteboard, int64_t change_count,
                                           size_t item, const char *type, size_t type_length,
                                           const void *bytes, size_t length)
{
    return put(pasteboard, change_count, item, type, type_length, bytes, length, false);
}

enum pasteboard_status pasteboard_promise(struct pasteboard *pasteboard, int64_t change_count,
                                          size_t item, const char *type, size_t type_length)
{
    return put(pasteboard, change_count, item, type, type_length, NULL, 0, true);
}

size_t pasteboard_item_count(const struct pasteboard *pasteboard)
{
    return pasteboard->item_count;
}

size_t pasteboard_item_type_count(const struct pasteboard *pasteboard, size_t item)
{
    return item < pasteboard->item_count ? pasteboard->items[item].count : 0;
}

static const char *name_bytes(const struct type_name *name, size_t *type_length)
{
    if (type_length != NULL)
        *type_length = name == NULL ? 0 : name->length;
    return name == NULL ? NULL : name->bytes;
}

const char *pasteboard_item_type(const struct pasteboard *pasteboard, size_t item, size_t index,
                                 size_t *type_length)
{
    if (item >= pasteboard->item_count || index >= pasteboard->items[item].count)
        return name_bytes(NULL, type_length);
    return name_bytes(pasteboard->items[item].slots[index].name, type_length);
}

size_t pasteboard_type_count(const struct pasteboard *pasteboard)
{
    return pasteboard->order_count;
}

const char *pasteboard_type(const struct pasteboard *pasteboard, size_t index, size_t *type_length)
{
    return name_bytes(index < pasteboard->order_count ? pasteboard->order[index] : NULL,
                      type_length);
}

enum pasteboard_status pasteboard_data(const struct pasteboard *pasteboard, size_t item,
                                       const char *type, size_t type_length, const void **bytes,
                                       size_t *length, bool *promised)
{
    // Whatever the answer, the caller is not left holding what was in its variables before.
    if (bytes != NULL)
        *bytes = NULL;
    if (length != NULL)
        *length = 0;
    if (promised != NULL)
        *promised = false;
    if (item >= pasteboard->item_count || !valid_type(type, type_length))
        return PASTEBOARD_INVALID;
    const struct slot *slot = find_slot(pasteboard, item, type, type_length);
    if (slot == NULL)
        return PASTEBOARD_NOT_FOUND;
    if (bytes != NULL)
        *bytes = slot->data;
    if (length != NULL)
        *length = slot->length;
    if (promised != NULL)
        *promised = slot->promised;
    return PASTEBOARD_OK;
}

bool pasteboard_first_item_with_type(const struct pasteboard *pasteboard, const char *type,
                                     size_t type_length, size_t *item)
{
    if (!valid_type(type, type_length))
        return false;
    const struct type_name *name =
        find_name(pasteboard, type, type_length, hash_bytes(type, type_length));
    if (name == NULL)
        return false;
    if (item != NULL)
        *item = name->first_item;
    return true;
}
