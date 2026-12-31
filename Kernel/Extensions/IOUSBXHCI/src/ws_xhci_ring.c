/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The kernel-free core of WS-23's controller half: the xHCI ring layout and
 * cycle rules of the public xHCI specification revision 1.1, chapter 6. The
 * design is Docs/design/WS23-INPUT.md; the contract is ws_xhci_ring.h.
 */

#include "ws_xhci_ring.h"

#include <stdlib.h>
#include <string.h>

#define WS_XHCI_DATA_PER_SEG (WS_XHCI_TRBS_PER_SEG - 1u)
#define WS_XHCI_RING_TRBS (WS_XHCI_RING_SEGS * WS_XHCI_DATA_PER_SEG)

struct ws_xhci_seg {
    struct ws_xhci_trb trbs[WS_XHCI_TRBS_PER_SEG];
};

struct ws_xhci_ring {
    struct ws_xhci_seg segs[WS_XHCI_RING_SEGS];
    size_t enqueue_seg, enqueue_trb;
    size_t dequeue_seg, dequeue_trb;
    uint32_t producer_cycle; /* the producer's cycle bit, 1 at first */
    uint32_t consumer_cycle; /* the consumer's cycle bit, 1 at first */
    size_t fill;             /* producer count only; peek never reads it */
};

enum ws_xhci_trb_type ws_xhci_trb_type(const struct ws_xhci_trb *t)
{
    if (t == NULL)
        return 0;
    return (enum ws_xhci_trb_type)((t->control >> WS_XHCI_CTRL_TYPE_SHIFT) & 0x3Fu);
}

uint32_t ws_xhci_trb_cycle(const struct ws_xhci_trb *t)
{
    if (t == NULL)
        return 0;
    return t->control & (1u << WS_XHCI_CTRL_CYCLE_SHIFT);
}

static void put_link(struct ws_xhci_ring *r, size_t seg, uint32_t cycle)
{
    struct ws_xhci_trb *link = &r->segs[seg].trbs[WS_XHCI_LINK_TRB_INDEX];
    bool wrap = seg + 1 == WS_XHCI_RING_SEGS;
    link->parameter = (uint64_t)((seg + 1) % WS_XHCI_RING_SEGS);
    link->status = 0;
    link->control = ((uint32_t)WS_XHCI_TRB_LINK << WS_XHCI_CTRL_TYPE_SHIFT) |
                    ((cycle & 1u) << WS_XHCI_CTRL_CYCLE_SHIFT) |
                    ((wrap ? 1u : 0u) << WS_XHCI_CTRL_TOGGLE_SHIFT);
}

enum ws_status ws_xhci_ring_create(struct ws_xhci_ring **out)
{
    if (out == NULL)
        return WS_ERR_INVALID;
    *out = NULL;
    struct ws_xhci_ring *r = calloc(1, sizeof *r);
    if (r == NULL)
        return WS_ERR_NO_MEMORY;
    r->producer_cycle = 1u; /* the specification: the cycle bit starts at 1 */
    r->consumer_cycle = 1u;
    for (size_t s = 0; s < WS_XHCI_RING_SEGS; s++)
        put_link(r, s, r->producer_cycle);
    *out = r;
    return WS_OK;
}

void ws_xhci_ring_destroy(struct ws_xhci_ring *r)
{
    free(r);
}

struct ws_xhci_trb *ws_xhci_ring_trb(struct ws_xhci_ring *r, size_t seg, size_t index)
{
    if (r == NULL || seg >= WS_XHCI_RING_SEGS || index >= WS_XHCI_TRBS_PER_SEG)
        return NULL;
    return &r->segs[seg].trbs[index];
}

static void put_trb(struct ws_xhci_trb *t, uint64_t parameter, uint32_t status,
                    enum ws_xhci_trb_type type, uint32_t cycle, bool interrupt_on_complete)
{
    t->parameter = parameter;
    t->status = status;
    t->control = ((uint32_t)type << WS_XHCI_CTRL_TYPE_SHIFT) |
                 ((cycle & 1u) << WS_XHCI_CTRL_CYCLE_SHIFT) |
                 ((interrupt_on_complete ? 1u : 0u) << WS_XHCI_CTRL_IOC_SHIFT);
}

enum ws_status ws_xhci_ring_enqueue(struct ws_xhci_ring *r, uint64_t parameter, uint32_t status,
                                    enum ws_xhci_trb_type type, bool interrupt_on_complete)
{
    if (r == NULL)
        return WS_ERR_INVALID;
    if (r->fill >= WS_XHCI_RING_TRBS)
        return WS_ERR_LIMIT; /* full: nothing is written or advanced */
    put_trb(&r->segs[r->enqueue_seg].trbs[r->enqueue_trb], parameter, status, type,
            r->producer_cycle, interrupt_on_complete);
    r->fill++;
    if (r->enqueue_trb + 1 >= WS_XHCI_DATA_PER_SEG) {
        /* The next TRB is this segment's Link TRB: write it with the current
         * cycle, and flip the producer's cycle only at the wrap link. */
        put_link(r, r->enqueue_seg, r->producer_cycle);
        if (r->enqueue_seg + 1 == WS_XHCI_RING_SEGS)
            r->producer_cycle ^= 1u;
        r->enqueue_seg = (r->enqueue_seg + 1) % WS_XHCI_RING_SEGS;
        r->enqueue_trb = 0;
    }
    else {
        r->enqueue_trb++;
    }
    return WS_OK;
}

const struct ws_xhci_trb *ws_xhci_ring_peek(const struct ws_xhci_ring *r)
{
    if (r == NULL)
        return NULL;
    const struct ws_xhci_trb *t = &r->segs[r->dequeue_seg].trbs[r->dequeue_trb];
    if (ws_xhci_trb_cycle(t) != ((r->consumer_cycle & 1u) << WS_XHCI_CTRL_CYCLE_SHIFT))
        return NULL; /* the controller has not written it yet, or it is stale */
    return t;
}

void ws_xhci_ring_dequeue(struct ws_xhci_ring *r)
{
    if (ws_xhci_ring_peek(r) == NULL)
        return;
    if (r->fill > 0)
        r->fill--;
    if (r->dequeue_trb + 1 >= WS_XHCI_DATA_PER_SEG) {
        if (r->dequeue_seg + 1 == WS_XHCI_RING_SEGS) {
            r->dequeue_seg = 0;
            r->consumer_cycle ^= 1u; /* only the wrap link toggles */
        }
        else {
            r->dequeue_seg++;
        }
        r->dequeue_trb = 0;
    }
    else {
        r->dequeue_trb++;
    }
}

size_t ws_xhci_ring_fill(const struct ws_xhci_ring *r)
{
    return r == NULL ? 0 : r->fill;
}

size_t ws_xhci_ring_capacity(const struct ws_xhci_ring *r)
{
    return r == NULL ? 0 : WS_XHCI_RING_TRBS;
}
