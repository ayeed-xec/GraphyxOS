/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ws_xhci_ring.h: the kernel-free core of the WS-23 xHCI driver — the ring
 * layout and cycle rules of the public "eXtensible Host Controller Interface
 * for USB" specification, revision 1.1, chapter 6 (data structures). The
 * design is Docs/design/WS23-INPUT.md. The register interface is a HAL above
 * this; the host suite proves the rings without any controller.
 *
 * A ring is WS_XHCI_RING_SEGS segments of WS_XHCI_TRBS_PER_SEG TRBs. The last
 * TRB of every segment is a Link TRB written by this core: it points to the
 * next segment and carries the producer's cycle when the enqueue crosses it.
 * Only the link from the last segment back to the first has Toggle Cycle set;
 * the producer's cycle flips there and nowhere else. The data slots of a
 * segment are the first WS_XHCI_TRBS_PER_SEG - 1 TRBs, so a full ring holds
 * WS_XHCI_RING_SEGS * (WS_XHCI_TRBS_PER_SEG - 1) TRBs and then reports and
 * changes nothing.
 *
 * The consumer reads a TRB only when its Cycle bit equals the consumer's own
 * cycle (1 at first, flipping at the wrap link); there is no private fill
 * counter in the read path, so an event ring the controller writes directly
 * is read correctly. A Link TRB's parameter holds the next segment's index
 * here; the kernel HAL replaces it with the DMA address of that segment.
 */

#ifndef WS_XHCI_RING_H
#define WS_XHCI_RING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ws_types.h"

#define WS_XHCI_TRB_BYTES 16u /* the specification's chapter 6: one TRB is 16 bytes */
#define WS_XHCI_RING_SEGS 4u  /* segments per ring */
#define WS_XHCI_TRBS_PER_SEG 64u
#define WS_XHCI_LINK_TRB_INDEX (WS_XHCI_TRBS_PER_SEG - 1u)

/* TRB types the driver needs (the specification's table 6-91, "TRB Types"). */
enum ws_xhci_trb_type {
    WS_XHCI_TRB_NORMAL = 1,
    WS_XHCI_TRB_SETUP = 2,
    WS_XHCI_TRB_DATA_STAGE = 3, /* Data Stage TRB */
    WS_XHCI_TRB_STATUS = 4,     /* Status Stage TRB */
    WS_XHCI_TRB_LINK = 6,       /* Link TRB, last TRB of every segment */
    WS_XHCI_TRB_TRANSFER_EVENT = 32,
    WS_XHCI_TRB_PORT_STATUS = 34,
};

/* One TRB: parameter (8), status (4), control (4), little endian words. */
struct ws_xhci_trb {
    uint64_t parameter;
    uint32_t status;
    uint32_t control;
};

/* Control word fields (the specification's figure 6-13 for transfer TRBs). */
#define WS_XHCI_CTRL_TYPE_SHIFT 10
#define WS_XHCI_CTRL_CYCLE_SHIFT 0
#define WS_XHCI_CTRL_TOGGLE_SHIFT 1 /* link TRB's toggle cycle, bit 1 of control */
#define WS_XHCI_CTRL_IOC_SHIFT 5    /* interrupt on completion */

enum ws_xhci_trb_type ws_xhci_trb_type(const struct ws_xhci_trb *t);
uint32_t ws_xhci_trb_cycle(const struct ws_xhci_trb *t);

struct ws_xhci_ring;

/*
 * A ring of WS_XHCI_RING_SEGS segments; every byte is owned by the caller's
 * DMA memory in the kernel part. Create allocates the segment table and
 * writes every segment's Link TRB with cycle 1.
 */
enum ws_status ws_xhci_ring_create(struct ws_xhci_ring **out);
void ws_xhci_ring_destroy(struct ws_xhci_ring *r);

/* Direct access to one TRB for the DMA binding and the host suite; NULL when
 * seg or index is out of range. The last index of each segment is its Link TRB. */
struct ws_xhci_trb *ws_xhci_ring_trb(struct ws_xhci_ring *r, size_t seg, size_t index);

/*
 * Enqueue one data TRB of the given type at the producer position, then
 * advance, writing the crossed segment's Link TRB and toggling the producer's
 * cycle only at the wrap link. WS_ERR_LIMIT when the ring is full, with
 * nothing written or advanced.
 */
enum ws_status ws_xhci_ring_enqueue(struct ws_xhci_ring *r, uint64_t parameter, uint32_t status,
                                    enum ws_xhci_trb_type type, bool interrupt_on_complete);

/*
 * The TRB at the consumer position when its Cycle bit equals the consumer's
 * cycle, for the event handler to read; NULL when there is none yet.
 */
const struct ws_xhci_trb *ws_xhci_ring_peek(const struct ws_xhci_ring *r);

/*
 * Advance the consumer past one readable TRB (does nothing when peek is NULL),
 * skipping over each segment's Link TRB and flipping the consumer's cycle at
 * the wrap link.
 */
void ws_xhci_ring_dequeue(struct ws_xhci_ring *r);

/* Producer-side count of unconsumed enqueued TRBs (not used by peek). */
size_t ws_xhci_ring_fill(const struct ws_xhci_ring *r);

/* Data TRBs a ring holds: every segment less its one Link TRB. */
size_t ws_xhci_ring_capacity(const struct ws_xhci_ring *r);

#endif /* WS_XHCI_RING_H */
