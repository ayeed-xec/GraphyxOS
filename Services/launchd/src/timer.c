/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "timer.h"

#include <stddef.h>

/* Joins two heaps; both are roots without siblings. */
static struct timer *join(struct timer *a, struct timer *b)
{
    struct timer *swap;

    if (a == NULL) {
        return b;
    }
    if (b == NULL) {
        return a;
    }
    if (b->deadline_ms < a->deadline_ms) {
        swap = a;
        a = b;
        b = swap;
    }
    b->next = a->child;
    if (a->child != NULL) {
        a->child->previous = b;
    }
    b->previous = a;
    a->child = b;
    return a;
}

/* Joins the children of a removed root: in pairs, then the pairs from the end. */
static struct timer *join_children(struct timer *child)
{
    struct timer *pairs = NULL;
    struct timer *root = NULL;

    while (child != NULL) {
        struct timer *a = child;
        struct timer *b = a->next;

        child = b != NULL ? b->next : NULL;
        a->next = NULL;
        a->previous = NULL;
        if (b != NULL) {
            b->next = NULL;
            b->previous = NULL;
        }
        a = join(a, b);
        a->next = pairs;
        pairs = a;
    }
    while (pairs != NULL) {
        struct timer *next = pairs->next;

        pairs->next = NULL;
        root = join(root, pairs);
        pairs = next;
    }
    return root;
}

void timer_disarm(struct timer_heap *heap, struct timer *timer)
{
    struct timer *rest;

    if (!timer->armed) {
        return;
    }
    rest = join_children(timer->child);
    if (heap->first == timer) {
        heap->first = rest;
    }
    else {
        if (timer->previous->child == timer) {
            timer->previous->child = timer->next;
        }
        else {
            timer->previous->next = timer->next;
        }
        if (timer->next != NULL) {
            timer->next->previous = timer->previous;
        }
        heap->first = join(heap->first, rest);
    }
    timer->child = NULL;
    timer->next = NULL;
    timer->previous = NULL;
    timer->armed = false;
}

void timer_arm(struct timer_heap *heap, struct timer *timer, uint64_t deadline_ms)
{
    if (timer->armed) {
        if (timer->deadline_ms == deadline_ms) {
            return;
        }
        timer_disarm(heap, timer);
    }
    timer->deadline_ms = deadline_ms;
    timer->armed = true;
    heap->first = join(heap->first, timer);
}
