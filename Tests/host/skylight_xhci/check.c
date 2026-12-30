/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host suite for ws_xhci_ring.c: the xHCI ring layout and cycle rules of the
 * public specification revision 1.1, chapter 6, against ws_xhci_ring.h.
 */

#include "ws_xhci_ring.h"

#include <stdio.h>
#include <string.h>

static int checks;
static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failed++;                                                                              \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
        }                                                                                          \
    } while (0)

static void test_empty_peek(void)
{
    struct ws_xhci_ring *r = NULL;
    CHECK(ws_xhci_ring_create(&r) == WS_OK);
    CHECK(ws_xhci_ring_peek(r) == NULL);
    CHECK(ws_xhci_ring_fill(r) == 0);
    CHECK(ws_xhci_ring_capacity(r) == WS_XHCI_RING_SEGS * WS_XHCI_TRBS_PER_SEG - 1);
    ws_xhci_ring_dequeue(r); /* empty dequeue: nothing happens */
    CHECK(ws_xhci_ring_peek(NULL) == NULL);
    ws_xhci_ring_destroy(r);
    ws_xhci_ring_destroy(NULL);
}

static void test_enqueue_cycle_layout(void)
{
    struct ws_xhci_ring *r = NULL;
    CHECK(ws_xhci_ring_create(&r) == WS_OK);
    CHECK(ws_xhci_ring_enqueue(r, 0x1122334455667788, 0x44440001, WS_XHCI_TRB_NORMAL, true) ==
          WS_OK);
    const struct ws_xhci_trb *t = ws_xhci_ring_peek(r);
    CHECK(t != NULL);
    CHECK(t->parameter == 0x1122334455667788); /* the specification's layout */
    CHECK(t->status == 0x44440001);
    CHECK(ws_xhci_trb_type(t) == WS_XHCI_TRB_NORMAL);
    CHECK(ws_xhci_trb_cycle(t) == (1u << 0));           /* the first cycle is 1 */
    CHECK(t->control & (1u << WS_XHCI_CTRL_IOC_SHIFT)); /* IOC was asked */
    ws_xhci_ring_dequeue(r);
    CHECK(ws_xhci_ring_peek(r) == NULL);
    ws_xhci_ring_destroy(r);
}

static void test_wrap_toggles_cycle(void)
{
    struct ws_xhci_ring *r = NULL;
    CHECK(ws_xhci_ring_create(&r) == WS_OK);
    /* Fill exactly one segment plus one TRB: the cycle flips at the link. */
    for (size_t i = 0; i < WS_XHCI_TRBS_PER_SEG + 1; i++)
        CHECK(ws_xhci_ring_enqueue(r, i, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
    /* TRB 0 of segment 0: cycle 1. TRB 0 of segment 1: cycle 0 (toggled). */
    size_t seen = 0;
    uint32_t cycles[WS_XHCI_TRBS_PER_SEG + 1];
    while (ws_xhci_ring_peek(r) != NULL && seen < WS_XHCI_TRBS_PER_SEG + 1) {
        cycles[seen] = ws_xhci_trb_cycle(ws_xhci_ring_peek(r)) >> 0;
        ws_xhci_ring_dequeue(r);
        seen++;
    }
    CHECK(seen == WS_XHCI_TRBS_PER_SEG + 1);
    CHECK(cycles[0] == 1);
    CHECK(cycles[WS_XHCI_TRBS_PER_SEG - 1] == 1); /* last TRB of segment 0 */
    CHECK(cycles[WS_XHCI_TRBS_PER_SEG] == 0);     /* wrapped: the cycle toggled */
    ws_xhci_ring_destroy(r);
}

static void test_full_ring_refuses(void)
{
    struct ws_xhci_ring *r = NULL;
    CHECK(ws_xhci_ring_create(&r) == WS_OK);
    const size_t cap = ws_xhci_ring_capacity(r);
    for (size_t i = 0; i < cap; i++)
        CHECK(ws_xhci_ring_enqueue(r, i, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
    CHECK(ws_xhci_ring_enqueue(r, 0, 0, WS_XHCI_TRB_NORMAL, false) == WS_ERR_LIMIT);
    /* Draining one frees exactly one slot. */
    ws_xhci_ring_dequeue(r);
    CHECK(ws_xhci_ring_enqueue(r, 999, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
    const struct ws_xhci_trb *t = ws_xhci_ring_peek(r);
    CHECK(t->parameter == 1); /* the oldest is still first */
    ws_xhci_ring_destroy(r);
}

static void test_drain_refill_in_order(void)
{
    struct ws_xhci_ring *r = NULL;
    CHECK(ws_xhci_ring_create(&r) == WS_OK);
    for (uint64_t round = 0; round < 3; round++) {
        for (size_t i = 0; i < 10; i++)
            CHECK(ws_xhci_ring_enqueue(r, round * 100 + i, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
        for (size_t i = 0; i < 10; i++) {
            const struct ws_xhci_trb *t = ws_xhci_ring_peek(r);
            CHECK(t->parameter == round * 100 + i); /* in order, once */
            ws_xhci_ring_dequeue(r);
        }
        CHECK(ws_xhci_ring_peek(r) == NULL);
    }
    ws_xhci_ring_destroy(r);
}

static void test_type_and_null(void)
{
    struct ws_xhci_ring *r = NULL;
    CHECK(ws_xhci_ring_create(&r) == WS_OK);
    CHECK(ws_xhci_ring_enqueue(r, 0, 0, WS_XHCI_TRB_SETUP, false) == WS_OK);
    CHECK(ws_xhci_trb_type(ws_xhci_ring_peek(r)) == WS_XHCI_TRB_SETUP);
    CHECK(ws_xhci_trb_type(NULL) == 0);
    CHECK(ws_xhci_trb_cycle(NULL) == 0);
    CHECK(ws_xhci_ring_enqueue(NULL, 0, 0, WS_XHCI_TRB_SETUP, false) == WS_ERR_INVALID);
    ws_xhci_ring_destroy(r);
    CHECK(ws_xhci_ring_fill(NULL) == 0);
    CHECK(ws_xhci_ring_capacity(NULL) == 0);
    CHECK(ws_xhci_ring_create(NULL) == WS_ERR_INVALID);
}

int main(void)
{
    test_empty_peek();
    test_enqueue_cycle_layout();
    test_wrap_toggles_cycle();
    test_full_ring_refuses();
    test_drain_refill_in_order();
    test_type_and_null();
    printf("skylight_xhci: %d checks, %d failed\n", checks, failed);
    return failed == 0 ? 0 : 1;
}
