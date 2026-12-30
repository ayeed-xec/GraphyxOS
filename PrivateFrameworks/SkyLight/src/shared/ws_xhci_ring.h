/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ws_xhci_ring.h: the kernel-free core of the WS-23 xHCI driver — the ring
 * layout and cycle rules of the public "eXtensible Host Controller Interface
 * for USB" specification, revision 1.1, chapter 6 (data structures). The
 * design is Docs/design/WS23-INPUT.md. The register interface is a HAL above
 * this; the host suite proves the rings without any controller.
 *
 * A ring is a bounded circular array of Transfer Request Blocks. The enqueue
 * pointer only ever moves at the producer's cycle; the dequeue pointer only at
 * the consumer's; a link segment with its Toggle Cycle bit flips the producer's
 * cycle when the enqueue crosses it. A full ring reports and changes nothing.
 */

#ifndef WS_XHCI_RING_H
#define WS_XHCI_RING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ws_types.h"

#define WS_XHCI_TRB_BYTES 16u /* the specification's chapter 6: one TRB is 16 bytes */
#define WS_XHCI_RING_SEGS 4u  /* segments per ring; each holds WS_XHCI_TRBS_PER_SEG TRBs */
#define WS_XHCI_TRBS_PER_SEG 64u

/* TRB types the driver needs (the specification's table 6-91, "TRB Types"). */
enum ws_xhci_trb_type {
    WS_XHCI_TRB_NORMAL = 1,
    WS_XHCI_TRB_SETUP = 2,
    WS_XHCI_TRB_STATUS = 3,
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
#define WS_XHCI_CTRL_ENT_SHIFT 1    /* evaluate next TRB (no, bit 1 is toggle for link) */

enum ws_xhci_trb_type ws_xhci_trb_type(const struct ws_xhci_trb *t);
uint32_t ws_xhci_trb_cycle(const struct ws_xhci_trb *t);

struct ws_xhci_ring;

/*
 * A ring of WS_XHCI_RING_SEGS segments; every byte is owned by the caller's
 * DMA memory in the kernel part. Create allocates the segment table only.
 */
enum ws_status ws_xhci_ring_create(struct ws_xhci_ring **out);
void ws_xhci_ring_destroy(struct ws_xhci_ring *r);

/* Enqueue one TRB of the given type. WS_ERR_LIMIT when the ring is full. */
enum ws_status ws_xhci_ring_enqueue(struct ws_xhci_ring *r, uint64_t parameter, uint32_t status,
                                    enum ws_xhci_trb_type type, bool interrupt_on_complete);

/* The TRB at the dequeue position, for the event handler to read; NULL when empty. */
const struct ws_xhci_trb *ws_xhci_ring_peek(const struct ws_xhci_ring *r);

/* Advance dequeue past one TRB; the cycle rule of the specification's chapter 6. */
void ws_xhci_ring_dequeue(struct ws_xhci_ring *r);

size_t ws_xhci_ring_fill(const struct ws_xhci_ring *r);
size_t ws_xhci_ring_capacity(const struct ws_xhci_ring *r);

#endif /* WS_XHCI_RING_H */
