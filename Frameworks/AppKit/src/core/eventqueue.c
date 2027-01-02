// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "eventqueue.h"

#include <stdlib.h>

// Spare nodes kept for the next events, so that a steady stream allocates nothing. A
// reservation may go above it; the list shrinks again as nodes come back.
#define SPARES_KEPT 128u

struct node {
    struct node *next, *previous;
    uint64_t order;
    struct event_record event;
};

struct event_queue {
    struct node *head, *tail;
    struct node *spares; // linked by next
    size_t spare_count;
    size_t count;
    size_t of_type[EVENT_TYPE_MAX + 1];
    uint64_t present;    // the mask of the types that wait, so that a miss needs no walk
    uint64_t last_order; // of the newest event to arrive
    bool mouse_joining;
    void (*release)(void *object);
};

static void spare(struct event_queue *queue, struct node *node)
{
    if (queue->spare_count >= SPARES_KEPT) {
        free(node);
        return;
    }
    node->next = queue->spares;
    queue->spares = node;
    queue->spare_count++;
}

static void unlink_node(struct event_queue *queue, struct node *node)
{
    if (node->previous != NULL)
        node->previous->next = node->next;
    else
        queue->head = node->next;
    if (node->next != NULL)
        node->next->previous = node->previous;
    else
        queue->tail = node->previous;
    queue->count--;
    if (--queue->of_type[node->event.type] == 0)
        queue->present &= ~EVENT_MASK(node->event.type);
}

static struct node *find(struct event_queue *queue, uint64_t mask)
{
    if ((queue->present & mask) == 0)
        return NULL;
    struct node *node = queue->head;
    while ((EVENT_MASK(node->event.type) & mask) == 0)
        node = node->next;
    return node;
}

struct event_queue *event_queue_create(void (*release)(void *object))
{
    struct event_queue *queue = calloc(1, sizeof(*queue));
    if (queue == NULL)
        return NULL;
    queue->mouse_joining = true;
    queue->release = release;
    return queue;
}

void event_queue_destroy(struct event_queue *queue)
{
    if (queue == NULL)
        return;
    // A released object may post again, so until nothing is left.
    while (queue->count > 0)
        event_queue_discard(queue, EVENT_MASK_ANY, 0);
    while (queue->spares != NULL) {
        struct node *node = queue->spares;
        queue->spares = node->next;
        free(node);
    }
    free(queue);
}

bool event_queue_reserve(struct event_queue *queue, size_t count)
{
    struct node *made = NULL;
    struct node *last = NULL;
    size_t need = count > queue->spare_count ? count - queue->spare_count : 0;
    for (size_t i = 0; i < need; i++) {
        struct node *node = malloc(sizeof(*node));
        if (node == NULL) {
            while (made != NULL) {
                struct node *next = made->next;
                free(made);
                made = next;
            }
            return false;
        }
        node->next = made;
        made = node;
        if (last == NULL)
            last = node;
    }
    if (made != NULL) {
        last->next = queue->spares;
        queue->spares = made;
        queue->spare_count += need;
    }
    return true;
}

static bool is_mouse_motion(uint32_t type)
{
    return type == EVENT_MOUSE_MOVED || type == EVENT_LEFT_DRAGGED || type == EVENT_RIGHT_DRAGGED ||
           type == EVENT_OTHER_DRAGGED;
}

static bool join(struct event_queue *queue, const struct event_record *event)
{
    struct node *tail = queue->tail;
    // The tail must also be the newest to arrive: one that came after it and was taken out
    // already still stands between the two.
    if (tail == NULL || tail->order != queue->last_order)
        return false;
    struct event_record *last = &tail->event;
    if (!(event->type == EVENT_SCROLL || (queue->mouse_joining && is_mouse_motion(event->type))))
        return false;
    if (event->object != NULL || last->object != NULL || last->type != event->type ||
        last->window != event->window || last->button != event->button ||
        last->modifiers != event->modifiers || last->phase != event->phase ||
        last->momentum_phase != event->momentum_phase)
        return false;
    last->timestamp = event->timestamp;
    last->window_x = event->window_x;
    last->window_y = event->window_y;
    last->screen_x = event->screen_x;
    last->screen_y = event->screen_y;
    last->pressure = event->pressure;
    last->click_count = event->click_count;
    last->delta_x += event->delta_x;
    last->delta_y += event->delta_y;
    return true;
}

bool event_queue_post(struct event_queue *queue, const struct event_record *event, bool first)
{
    if (event->type == 0 || event->type > EVENT_TYPE_MAX)
        return false;
    if (!first && join(queue, event))
        return true;
    if (!event_queue_reserve(queue, 1))
        return false;
    struct node *node = queue->spares;
    queue->spares = node->next;
    queue->spare_count--;

    node->event = *event;
    node->order = ++queue->last_order;
    node->previous = first ? NULL : queue->tail;
    node->next = first ? queue->head : NULL;
    if (node->previous != NULL)
        node->previous->next = node;
    else
        queue->head = node;
    if (node->next != NULL)
        node->next->previous = node;
    else
        queue->tail = node;
    queue->count++;
    queue->of_type[event->type]++;
    queue->present |= EVENT_MASK(event->type);
    return true;
}

void event_queue_set_mouse_joining(struct event_queue *queue, bool joining)
{
    queue->mouse_joining = joining;
}

struct event_record *event_queue_first(struct event_queue *queue, uint64_t mask)
{
    struct node *node = find(queue, mask);
    return node != NULL ? &node->event : NULL;
}

bool event_queue_take(struct event_queue *queue, uint64_t mask, struct event_record *event,
                      uint64_t *order)
{
    struct node *node = find(queue, mask);
    if (node == NULL)
        return false;
    unlink_node(queue, node);
    *event = node->event;
    if (order != NULL)
        *order = node->order;
    spare(queue, node);
    return true;
}

size_t event_queue_discard(struct event_queue *queue, uint64_t mask, uint64_t order)
{
    if ((queue->present & mask) == 0)
        return 0;
    // All are out of the queue before the first object is released, because a release may
    // change the queue.
    struct node *dropped = NULL;
    struct node **end = &dropped;
    size_t count = 0;
    struct node *next;
    for (struct node *node = queue->head; node != NULL; node = next) {
        next = node->next;
        if ((EVENT_MASK(node->event.type) & mask) == 0 || (order != 0 && node->order >= order))
            continue;
        unlink_node(queue, node);
        node->next = NULL;
        *end = node;
        end = &node->next;
        count++;
    }
    while (dropped != NULL) {
        struct node *node = dropped;
        dropped = node->next;
        void *object = node->event.object;
        spare(queue, node);
        if (object != NULL && queue->release != NULL)
            queue->release(object);
    }
    return count;
}

size_t event_queue_count(const struct event_queue *queue)
{
    return queue->count;
}
