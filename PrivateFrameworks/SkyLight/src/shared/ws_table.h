// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The two containers both ends of the protocol are made of. Neither owns what is in it.

#ifndef WS_TABLE_H
#define WS_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// ---- tables: things that begin with their uint32_t number, sorted by it, each number once ----

struct ws_table {
    void **items;
    size_t count;
    size_t capacity;
};

static inline uint32_t ws_table_number(const void *item)
{
    return *(const uint32_t *)item;
}

// The place of the first thing whose number is not below `number`.
static inline size_t ws_table_place(const struct ws_table *table, uint32_t number)
{
    size_t low = 0;
    size_t high = table->count;
    if (high > 0 && ws_table_number(table->items[high - 1]) < number)
        return high; // new numbers are usually the highest
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (ws_table_number(table->items[middle]) < number)
            low = middle + 1;
        else
            high = middle;
    }
    return low;
}

static inline void *ws_table_find(const struct ws_table *table, uint32_t number)
{
    size_t at = ws_table_place(table, number);
    if (at == table->count || ws_table_number(table->items[at]) != number)
        return NULL;
    return table->items[at];
}

// Room for `more` things, so that as many ws_table_add that follow cannot fail.
static inline bool ws_table_reserve(struct ws_table *table, size_t more)
{
    size_t capacity = table->capacity == 0 ? 8 : table->capacity;
    if (table->capacity - table->count >= more)
        return true;
    while (capacity - table->count < more)
        capacity *= 2;
    void **items = realloc(table->items, capacity * sizeof *items);
    if (items == NULL)
        return false;
    table->items = items;
    table->capacity = capacity;
    return true;
}

static inline void ws_table_add(struct ws_table *table, void *item)
{
    size_t at = ws_table_place(table, ws_table_number(item));
    memmove(&table->items[at + 1], &table->items[at], (table->count - at) * sizeof *table->items);
    table->items[at] = item;
    table->count++;
}

static inline void ws_table_remove(struct ws_table *table, const void *item)
{
    size_t at = ws_table_place(table, ws_table_number(item));
    table->count--;
    memmove(&table->items[at], &table->items[at + 1], (table->count - at) * sizeof *table->items);
}

// ---- lists: rings whose links lie in the things themselves, so that nothing can fail ----

struct ws_link {
    struct ws_link *previous;
    struct ws_link *next;
};

// The thing whose member the link is.
#define WS_LINK_OWNER(link, type, member)                                                          \
    ((type *)(void *)((char *)(link) - offsetof(type, member)))

static inline void ws_list_init(struct ws_link *list)
{
    list->previous = list;
    list->next = list;
}

static inline bool ws_list_empty(const struct ws_link *list)
{
    return list->next == list;
}

// Before `next`, which may be the list itself: then it is the last.
static inline void ws_list_insert(struct ws_link *next, struct ws_link *item)
{
    item->previous = next->previous;
    item->next = next;
    next->previous->next = item;
    next->previous = item;
}

static inline void ws_list_append(struct ws_link *list, struct ws_link *item)
{
    ws_list_insert(list, item);
}

static inline void ws_list_remove(struct ws_link *item)
{
    item->previous->next = item->next;
    item->next->previous = item->previous;
}

#endif
