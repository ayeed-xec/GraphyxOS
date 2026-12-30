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

struct ws_xhci_seg {
    struct ws_xhci_trb trbs[WS_XHCI_TRBS_PER_SEG];
    bool linked; /* the last TRB is a link to the next segment */
    bool toggle; /* the link's toggle cycle: the producer's cycle flips here */
};

struct ws_xhci_ring {
    struct ws_xhci_seg segs[WS_XHCI_RING_SEGS];
    size_t enqueue_seg, enqueue_trb;
    size_t dequeue_seg, dequeue_trb;
    uint32_t cycle; /* the producer's cycle bit */
    size_t fill;
};

static const struct ws_xhci_seg *seg_at_dequeue(const struct ws_xhci_ring *r)
{
    return &r->segs[r->dequeue_seg];
}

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

enum ws_status ws_xhci_ring_create(struct ws_xhci_ring **out)
{
    if (out == NULL)
        return WS_ERR_INVALID;
    *out = NULL;
    struct ws_xhci_ring *r = calloc(1, sizeof *r);
    if (r == NULL)
        return WS_ERR_NO_MEMORY;
    r->cycle = 1u; /* the specification: the cycle bit starts at 1 */
    for (size_t s = 0; s < WS_XHCI_RING_SEGS; s++) {
        r->segs[s].linked = s + 1 < WS_XHCI_RING_SEGS;
        r->segs[s].toggle = r->segs[s].linked; /* every link but the wrap flips */
    }
    /* The ring closes: the last segment links back to the first with a toggle. */
    r->segs[WS_XHCI_RING_SEGS - 1].linked = true;
    *out = r;
    return WS_OK;
}

void ws_xhci_ring_destroy(struct ws_xhci_ring *r)
{
    free(r);
}

static void put_trb(struct ws_xhci_seg *seg, size_t i, uint64_t parameter, uint32_t status,
                    enum ws_xhci_trb_type type, uint32_t cycle, bool interrupt_on_complete)
{
    seg->trbs[i].parameter = parameter;
    seg->trbs[i].status = status;
    seg->trbs[i].control = ((uint32_t)type << WS_XHCI_CTRL_TYPE_SHIFT) |
                           (cycle << WS_XHCI_CTRL_CYCLE_SHIFT) |
                           ((interrupt_on_complete ? 1u : 0u) << WS_XHCI_CTRL_IOC_SHIFT);
}

enum ws_status ws_xhci_ring_enqueue(struct ws_xhci_ring *r, uint64_t parameter, uint32_t status,
                                    enum ws_xhci_trb_type type, bool interrupt_on_complete)
{
    if (r == NULL)
        return WS_ERR_INVALID;
    if (r->fill >= WS_XHCI_RING_SEGS * WS_XHCI_TRBS_PER_SEG - 1)
        return WS_ERR_LIMIT; /* the specification reserves one TRB for the link */
    struct ws_xhci_seg *seg = &r->segs[r->enqueue_seg];
    bool is_last = r->enqueue_trb + 1 == WS_XHCI_TRBS_PER_SEG;
    if (is_last && !seg->linked)
        return WS_ERR_LIMIT; /* unreachable with the closed ring above */
    put_trb(seg, r->enqueue_trb, parameter, status, type, r->cycle, interrupt_on_complete);
    r->fill++;
    if (is_last) {
        /* The link's Toggle Cycle flips the producer's cycle at the wrap. */
        if (seg->toggle)
            r->cycle ^= 1u;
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
    if (r == NULL || r->fill == 0)
        return NULL;
    return &seg_at_dequeue(r)->trbs[r->dequeue_trb];
}

void ws_xhci_ring_dequeue(struct ws_xhci_ring *r)
{
    if (r == NULL || r->fill == 0)
        return;
    r->fill--;
    if (++r->dequeue_trb == WS_XHCI_TRBS_PER_SEG) {
        r->dequeue_trb = 0;
        r->dequeue_seg = (r->dequeue_seg + 1) % WS_XHCI_RING_SEGS;
    }
}

size_t ws_xhci_ring_fill(const struct ws_xhci_ring *r)
{
    return r == NULL ? 0 : r->fill;
}

size_t ws_xhci_ring_capacity(const struct ws_xhci_ring *r)
{
    return r == NULL ? 0 : WS_XHCI_RING_SEGS * WS_XHCI_TRBS_PER_SEG - 1;
}
