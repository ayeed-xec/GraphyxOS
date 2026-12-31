// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A sweep from top to bottom. The rows where a rectangle begins or ends cut the area into bands.
// In each band the layers are taken front to back, and `next` tells for every column the first one
// from there on that nothing covers yet, so a covered run is stepped over at once.

#include "ws_cover.h"

#include <stdlib.h>
#include <string.h>

// A test counts the work done in these loops; a plain build does nothing here.
#ifndef WS_WORK
#define WS_WORK(n) ((void)(n))
#endif

#define NO_ITEM UINT32_MAX
#define WORD_BITS 64u

// The rectangles of the area come first and then the layers, front to back: the items.
struct item {
    uint32_t left; // from the left edge of all of the area
    uint32_t right;
    uint32_t next_begun; // of those that begin in the same row
    uint32_t next_ended;
    bool covers;
};

struct cover_work {
    int32_t x; // of all of the area
    int32_t y;
    uint32_t width;
    uint32_t height;
    uint32_t rows_max;
    uint32_t row; // where the next band begins
    size_t area_count;
    size_t item_count;
    size_t area_active;
    struct item *items;
    uint64_t *active; // a bit for each item that is in the band
    struct ws_cover_span *columns;
    struct ws_cover_span *spans;
    uint32_t *begun; // for each row the first item that begins there
    uint32_t *ended; // and the first whose last row was the one above
    uint32_t *next;
};

static void item_put(struct cover_work *w, uint32_t at, struct ws_rect rect, bool covers)
{
    const struct ws_rect all = {w->x, w->y, (int32_t)w->width, (int32_t)w->height};
    struct ws_rect part = ws_rect_intersect(rect, all);
    if (ws_rect_empty(part))
        return;
    uint32_t top = (uint32_t)(part.y - w->y);
    uint32_t bottom = top + (uint32_t)part.height;
    uint32_t left = (uint32_t)(part.x - w->x);
    w->items[at] =
        (struct item){left, left + (uint32_t)part.width, w->begun[top], w->ended[bottom], covers};
    w->begun[top] = at;
    w->ended[bottom] = at;
}

static bool area_bounds(const struct ws_rect *area, size_t count, struct ws_rect *all)
{
    int32_t left = INT32_MAX;
    int32_t top = INT32_MAX;
    int32_t right = INT32_MIN;
    int32_t bottom = INT32_MIN;
    for (size_t i = 0; i < count; i++) {
        struct ws_rect r = area[i];
        if (ws_rect_empty(r))
            continue;
        left = r.x < left ? r.x : left;
        top = r.y < top ? r.y : top;
        right = r.x + r.width > right ? r.x + r.width : right;
        bottom = r.y + r.height > bottom ? r.y + r.height : bottom;
    }
    if (left >= right)
        return false;
    *all = (struct ws_rect){left, top, right - left, bottom - top};
    return true;
}

enum ws_status ws_cover_start(struct ws_cover *cover, const struct ws_rect *area, size_t area_count,
                              const struct ws_cover_layer *layers, size_t count, uint32_t rows_max)
{
    memset(cover, 0, sizeof *cover);
    struct ws_rect all;
    if (!area_bounds(area, area_count, &all))
        return WS_OK; // ws_cover_next finds nothing
    if (area_count > UINT32_MAX / 4 || count > UINT32_MAX / 4)
        return WS_ERR_NO_MEMORY;
    size_t items = area_count + count;
    size_t words = (items + WORD_BITS - 1) / WORD_BITS;
    size_t width = (size_t)all.width;
    size_t height = (size_t)all.height;
    // Covering spans are at least a column each and do not overlap; the others are one a layer.
    size_t spans = width + count;
    // One piece of memory, the parts with the strictest alignment first.
    size_t bytes = sizeof(struct cover_work) + words * sizeof(uint64_t) +
                   (area_count + spans) * sizeof(struct ws_cover_span) +
                   items * sizeof(struct item) + (2 * (height + 1) + width + 1) * sizeof(uint32_t);
    struct cover_work *w = malloc(bytes);
    if (w == NULL)
        return WS_ERR_NO_MEMORY;
    *w = (struct cover_work){.x = all.x,
                             .y = all.y,
                             .width = (uint32_t)width,
                             .height = (uint32_t)height,
                             .rows_max = rows_max == 0 ? 1 : rows_max,
                             .area_count = area_count,
                             .item_count = items};
    w->active = (uint64_t *)(void *)(w + 1);
    w->columns = (struct ws_cover_span *)(void *)(w->active + words);
    w->spans = w->columns + area_count;
    w->items = (struct item *)(void *)(w->spans + spans);
    w->begun = (uint32_t *)(void *)(w->items + items);
    w->ended = w->begun + height + 1;
    w->next = w->ended + height + 1;
    memset(w->active, 0, words * sizeof *w->active);
    for (size_t i = 0; i <= height; i++)
        w->begun[i] = w->ended[i] = NO_ITEM;
    for (size_t i = 0; i < area_count; i++)
        item_put(w, (uint32_t)i, area[i], false);
    for (size_t i = 0; i < count; i++)
        item_put(w, (uint32_t)(area_count + i), layers[i].bounds, layers[i].covers);
    cover->work = w;
    return WS_OK;
}

void ws_cover_end(struct ws_cover *cover)
{
    free(cover->work);
    memset(cover, 0, sizeof *cover);
}

// The first active item from `at` on, or `limit`.
static size_t active_from(const struct cover_work *w, size_t at, size_t limit)
{
    while (at < limit) {
        uint64_t rest = w->active[at / WORD_BITS] >> at % WORD_BITS;
        if (rest != 0) {
            at += (size_t)__builtin_ctzll(rest);
            return at < limit ? at : limit;
        }
        at = (at / WORD_BITS + 1) * WORD_BITS;
    }
    return limit;
}

static void row_enter(struct cover_work *w, uint32_t row)
{
    for (uint32_t i = w->ended[row]; i != NO_ITEM; i = w->items[i].next_ended) {
        w->active[i / WORD_BITS] &= ~(UINT64_C(1) << i % WORD_BITS);
        w->area_active -= i < w->area_count;
    }
    for (uint32_t i = w->begun[row]; i != NO_ITEM; i = w->items[i].next_begun) {
        w->active[i / WORD_BITS] |= UINT64_C(1) << i % WORD_BITS;
        w->area_active += i < w->area_count;
    }
}

// The first column from `x` on that nothing covers, or the width.
static uint32_t open_from(uint32_t *next, uint32_t x)
{
    while (next[x] != x) {
        next[x] = next[next[x]];
        x = next[x];
    }
    return x;
}

// Opens the columns of the area and returns how many there are.
static uint32_t columns_open(struct ws_cover *cover)
{
    struct cover_work *w = cover->work;
    uint32_t open = 0;
    memset(w->next, 0, w->width * sizeof *w->next);
    for (size_t i = active_from(w, 0, w->area_count); i < w->area_count;
         i = active_from(w, i + 1, w->area_count)) {
        const struct item *item = &w->items[i];
        for (uint32_t x = item->left; x < item->right; x++)
            w->next[x] = 1;
        open += item->right - item->left;
    }
    for (uint32_t x = 0; x < w->width; x++) {
        if (w->next[x] == 0)
            continue;
        uint32_t left = x;
        while (x < w->width && w->next[x] != 0)
            x++;
        w->columns[cover->column_count++] =
            (struct ws_cover_span){0, w->x + (int32_t)left, w->x + (int32_t)x};
    }
    w->next[w->width] = w->width;
    for (uint32_t x = w->width; x-- > 0;)
        w->next[x] = w->next[x] != 0 ? x : w->next[x + 1];
    return open;
}

static void band_fill(struct ws_cover *cover)
{
    struct cover_work *w = cover->work;
    cover->columns = w->columns;
    cover->column_count = 0;
    uint32_t open = columns_open(cover);
    size_t count = 0;
    size_t i = w->area_count;
    cover->steps = w->width;
    while (open > 0) {
        i = active_from(w, i, w->item_count);
        WS_WORK(1);
        cover->steps++;
        // Behind all layers is one that covers everything.
        const struct item behind = {0, w->width, NO_ITEM, NO_ITEM, true};
        const struct item *item = i == w->item_count ? &behind : &w->items[i];
        size_t layer = i == w->item_count ? WS_COVER_NOTHING : i - w->area_count;
        uint32_t x = open_from(w->next, item->left);
        if (!item->covers && x < item->right)
            w->spans[count++] =
                (struct ws_cover_span){layer, w->x + (int32_t)x, w->x + (int32_t)item->right};
        while (item->covers && x < item->right) {
            uint32_t left = x;
            while (x < item->right && w->next[x] == x)
                w->next[x++] = item->right;
            open -= x - left;
            w->spans[count++] =
                (struct ws_cover_span){layer, w->x + (int32_t)left, w->x + (int32_t)x};
            WS_WORK(1);
            x = x < item->right ? open_from(w->next, x) : x;
        }
        i++;
    }
    cover->spans = w->spans;
    cover->span_count = count;
}

bool ws_cover_next(struct ws_cover *cover)
{
    struct cover_work *w = cover->work;
    while (w != NULL && w->row < w->height) {
        uint32_t top = w->row;
        row_enter(w, top);
        uint32_t end = top + 1;
        while (end < w->height && end - top < w->rows_max && w->begun[end] == NO_ITEM &&
               w->ended[end] == NO_ITEM)
            end++;
        w->row = end;
        if (w->area_active == 0)
            continue;
        cover->top = w->y + (int32_t)top;
        cover->bottom = w->y + (int32_t)end;
        band_fill(cover);
        return true;
    }
    return false;
}
