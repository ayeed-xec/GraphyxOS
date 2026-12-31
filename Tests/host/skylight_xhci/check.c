/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host suite for ws_xhci_ring.c: the xHCI ring layout and cycle rules of the
 * public specification revision 1.1, chapter 6, against ws_xhci_ring.h.
 * Link TRBs exist at the end of every segment, only the wrap link toggles the
 * cycle, the TRB type numbers are the specification's, and an event ring is
 * read by its cycle bit.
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

static uint32_t type_of(const struct ws_xhci_trb *t)
{
    return (t->control >> WS_XHCI_CTRL_TYPE_SHIFT) & 0x3Fu;
}

static bool toggle_of(const struct ws_xhci_trb *t)
{
    return ((t->control >> WS_XHCI_CTRL_TOGGLE_SHIFT) & 1u) != 0;
}

static void put_trb(struct ws_xhci_trb *t, uint64_t parameter, enum ws_xhci_trb_type type,
                    uint32_t cycle)
{
    t->parameter = parameter;
    t->status = 0;
    t->control =
        ((uint32_t)type << WS_XHCI_CTRL_TYPE_SHIFT) | ((cycle & 1u) << WS_XHCI_CTRL_CYCLE_SHIFT);
}

static void test_type_numbers(void)
{
    CHECK(WS_XHCI_TRB_NORMAL == 1);
    CHECK(WS_XHCI_TRB_SETUP == 2);
    CHECK(WS_XHCI_TRB_DATA_STAGE == 3);
    CHECK(WS_XHCI_TRB_STATUS == 4);
    CHECK(WS_XHCI_TRB_LINK == 6);
    CHECK(WS_XHCI_TRB_TRANSFER_EVENT == 32);
    CHECK(WS_XHCI_TRB_PORT_STATUS == 34);
}

static void test_empty_peek_and_links(void)
{
    struct ws_xhci_ring *r = NULL;
    CHECK(ws_xhci_ring_create(&r) == WS_OK);
    CHECK(ws_xhci_ring_peek(r) == NULL);
    CHECK(ws_xhci_ring_fill(r) == 0);
    CHECK(ws_xhci_ring_capacity(r) == WS_XHCI_RING_SEGS * (WS_XHCI_TRBS_PER_SEG - 1));
    CHECK(ws_xhci_ring_capacity(r) == 252);

    /* Every segment ends in a real Link TRB to the next segment; only the
     * link from the last segment back to the first has Toggle Cycle set. */
    for (size_t s = 0; s < WS_XHCI_RING_SEGS; s++) {
        const struct ws_xhci_trb *link = ws_xhci_ring_trb(r, s, WS_XHCI_TRBS_PER_SEG - 1);
        CHECK(link != NULL);
        if (link == NULL)
            continue;
        CHECK(type_of(link) == WS_XHCI_TRB_LINK);
        CHECK(link->parameter == (uint64_t)((s + 1) % WS_XHCI_RING_SEGS));
        CHECK(ws_xhci_trb_cycle(link) == 1u);
        if (s + 1 == WS_XHCI_RING_SEGS)
            CHECK(toggle_of(link)); /* the wrap link toggles */
        else
            CHECK(!toggle_of(link)); /* intermediate links do not */
    }
    CHECK(ws_xhci_ring_trb(r, WS_XHCI_RING_SEGS, 0) == NULL);
    CHECK(ws_xhci_ring_trb(r, 0, WS_XHCI_TRBS_PER_SEG) == NULL);
    CHECK(ws_xhci_ring_trb(NULL, 0, 0) == NULL);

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

static void test_full_ring_refuses_and_changes_nothing(void)
{
    struct ws_xhci_ring *r = NULL;
    CHECK(ws_xhci_ring_create(&r) == WS_OK);
    const size_t cap = ws_xhci_ring_capacity(r);
    for (size_t i = 0; i < cap; i++)
        CHECK(ws_xhci_ring_enqueue(r, i, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
    CHECK(ws_xhci_ring_fill(r) == cap);
    CHECK(ws_xhci_ring_enqueue(r, 0xDEAD, 0, WS_XHCI_TRB_NORMAL, false) == WS_ERR_LIMIT);
    CHECK(ws_xhci_ring_fill(r) == cap);          /* nothing was written or advanced */
    CHECK(ws_xhci_ring_peek(r)->parameter == 0); /* oldest still first */
    /* Every segment's link is still a link after a whole ring of data. */
    for (size_t s = 0; s < WS_XHCI_RING_SEGS; s++) {
        const struct ws_xhci_trb *link = ws_xhci_ring_trb(r, s, WS_XHCI_TRBS_PER_SEG - 1);
        CHECK(link != NULL && type_of(link) == WS_XHCI_TRB_LINK);
    }
    /* Draining one frees exactly one slot. */
    ws_xhci_ring_dequeue(r);
    CHECK(ws_xhci_ring_enqueue(r, 999, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
    const struct ws_xhci_trb *t = ws_xhci_ring_peek(r);
    CHECK(t->parameter == 1); /* the oldest is still first */
    ws_xhci_ring_destroy(r);
}

static void test_only_wrap_link_toggles(void)
{
    struct ws_xhci_ring *r = NULL;
    CHECK(ws_xhci_ring_create(&r) == WS_OK);
    /* One segment of data crosses segment 0's link: cycle must NOT flip. */
    for (size_t i = 0; i < WS_XHCI_TRBS_PER_SEG - 1; i++)
        CHECK(ws_xhci_ring_enqueue(r, i, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
    const struct ws_xhci_trb *link0 = ws_xhci_ring_trb(r, 0, WS_XHCI_TRBS_PER_SEG - 1);
    CHECK(link0 != NULL && ws_xhci_trb_cycle(link0) == 1u);
    CHECK(ws_xhci_ring_enqueue(r, 63, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
    const struct ws_xhci_trb *next = ws_xhci_ring_trb(r, 1, 0);
    CHECK(next != NULL && next->parameter == 63);
    CHECK(ws_xhci_trb_cycle(next) == 1u); /* still cycle 1 after crossing link 0 */

    /* Fill to the end of segment 3: crossing the wrap link toggles to 0. */
    for (size_t i = 64; i < ws_xhci_ring_capacity(r); i++)
        CHECK(ws_xhci_ring_enqueue(r, i, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
    const struct ws_xhci_trb *link3 = ws_xhci_ring_trb(r, 3, WS_XHCI_TRBS_PER_SEG - 1);
    CHECK(link3 != NULL && type_of(link3) == WS_XHCI_TRB_LINK);
    CHECK(toggle_of(link3));
    CHECK(ws_xhci_trb_cycle(link3) == 1u);
    /* Free one slot at the oldest end and enqueue at the new position seg0[0]:
     * the first TRB of the second pass has cycle 0. */
    ws_xhci_ring_dequeue(r);
    CHECK(ws_xhci_ring_enqueue(r, 0x9000, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
    const struct ws_xhci_trb *wrapped = ws_xhci_ring_trb(r, 0, 0);
    CHECK(wrapped != NULL && wrapped->parameter == 0x9000);
    CHECK(ws_xhci_trb_cycle(wrapped) == 0u); /* toggled at the wrap link only */

    /* Finish segment 0 of the second pass and cross its link: the link now
     * carries cycle 0 and the next segment still has cycle 0. */
    for (size_t i = 1; i < WS_XHCI_TRBS_PER_SEG - 1; i++) {
        ws_xhci_ring_dequeue(r);
        CHECK(ws_xhci_ring_enqueue(r, 0x9000 + i, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
    }
    link0 = ws_xhci_ring_trb(r, 0, WS_XHCI_TRBS_PER_SEG - 1);
    CHECK(link0 != NULL && ws_xhci_trb_cycle(link0) == 0u);
    CHECK(!toggle_of(link0));
    ws_xhci_ring_dequeue(r);
    CHECK(ws_xhci_ring_enqueue(r, 0x9FFF, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
    const struct ws_xhci_trb *seg1_first = ws_xhci_ring_trb(r, 1, 0);
    CHECK(seg1_first != NULL && seg1_first->parameter == 0x9FFF);
    CHECK(ws_xhci_trb_cycle(seg1_first) == 0u);
    ws_xhci_ring_destroy(r);
}

static void test_consumer_skips_segments_without_toggle(void)
{
    struct ws_xhci_ring *r = NULL;
    CHECK(ws_xhci_ring_create(&r) == WS_OK);
    for (size_t i = 0; i < WS_XHCI_TRBS_PER_SEG - 1; i++)
        CHECK(ws_xhci_ring_enqueue(r, i, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
    for (size_t i = 0; i < WS_XHCI_TRBS_PER_SEG - 1; i++) {
        CHECK(ws_xhci_ring_peek(r) != NULL);
        ws_xhci_ring_dequeue(r);
    }
    CHECK(ws_xhci_ring_peek(r) == NULL);
    CHECK(ws_xhci_ring_fill(r) == 0);
    /* The consumer crossed segment 0's link with no toggle: a hardware event
     * in segment 1 written with cycle 1 must be seen. */
    struct ws_xhci_trb *event = ws_xhci_ring_trb(r, 1, 0);
    CHECK(event != NULL);
    put_trb(event, 0xABC, WS_XHCI_TRB_TRANSFER_EVENT, 1);
    const struct ws_xhci_trb *seen = ws_xhci_ring_peek(r);
    CHECK(seen != NULL && seen->parameter == 0xABC);
    CHECK(ws_xhci_ring_fill(r) == 0); /* event ring reads by cycle, not fill */
    ws_xhci_ring_dequeue(r);
    CHECK(ws_xhci_ring_peek(r) == NULL);
    ws_xhci_ring_destroy(r);
}

static void test_event_ring_read_by_cycle_bit(void)
{
    struct ws_xhci_ring *r = NULL;
    CHECK(ws_xhci_ring_create(&r) == WS_OK);
    /* Hardware writes into ring memory; no enqueue call, so fill stays 0. */
    struct ws_xhci_trb *slot = ws_xhci_ring_trb(r, 0, 0);
    CHECK(slot != NULL);
    put_trb(slot, 0x111, WS_XHCI_TRB_TRANSFER_EVENT, 0);
    CHECK(ws_xhci_ring_peek(r) == NULL); /* wrong cycle: not readable yet */
    put_trb(slot, 0x111, WS_XHCI_TRB_TRANSFER_EVENT, 1);
    const struct ws_xhci_trb *ev = ws_xhci_ring_peek(r);
    CHECK(ev != NULL && ev->parameter == 0x111);
    CHECK(ws_xhci_ring_fill(r) == 0);
    ws_xhci_ring_dequeue(r);
    CHECK(ws_xhci_ring_peek(r) == NULL);
    ws_xhci_ring_destroy(r);
    CHECK(ws_xhci_ring_create(&r) == WS_OK);

    /* Fill every data slot across all segments with cycle 1 and consume it
     * all: the consumer wraps and now expects cycle 0. */
    for (size_t s = 0; s < WS_XHCI_RING_SEGS; s++) {
        for (size_t i = 0; i < WS_XHCI_TRBS_PER_SEG - 1; i++) {
            struct ws_xhci_trb *t = ws_xhci_ring_trb(r, s, i);
            CHECK(t != NULL);
            put_trb(t, (uint64_t)(s * 1000 + i), WS_XHCI_TRB_TRANSFER_EVENT, 1);
        }
    }
    for (size_t n = 0; n < WS_XHCI_RING_SEGS * (WS_XHCI_TRBS_PER_SEG - 1); n++) {
        const struct ws_xhci_trb *t = ws_xhci_ring_peek(r);
        CHECK(t != NULL);
        ws_xhci_ring_dequeue(r);
    }
    CHECK(ws_xhci_ring_peek(r) == NULL);
    /* A stale cycle-1 TRB at the wrapped position is ignored... */
    slot = ws_xhci_ring_trb(r, 0, 0);
    put_trb(slot, 0x222, WS_XHCI_TRB_TRANSFER_EVENT, 1);
    CHECK(ws_xhci_ring_peek(r) == NULL);
    /* ...and the new cycle-0 event written over it is seen. */
    put_trb(slot, 0x222, WS_XHCI_TRB_TRANSFER_EVENT, 0);
    ev = ws_xhci_ring_peek(r);
    CHECK(ev != NULL && ev->parameter == 0x222);
    ws_xhci_ring_dequeue(r);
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
            CHECK(t != NULL && t->parameter == round * 100 + i); /* in order, once */
            ws_xhci_ring_dequeue(r);
        }
        CHECK(ws_xhci_ring_peek(r) == NULL);
    }
    ws_xhci_ring_destroy(r);
}

/* One hostile ring cannot damage a second one: random types, raw writes,
 * full-ring attempts and drains on one ring leave the other intact. */
static void test_hostile_ring_isolation(void)
{
    struct ws_xhci_ring *bad = NULL, *good = NULL;
    CHECK(ws_xhci_ring_create(&bad) == WS_OK);
    CHECK(ws_xhci_ring_create(&good) == WS_OK);
    CHECK(ws_xhci_ring_enqueue(good, 0x1000, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
    const struct ws_xhci_trb *good_link =
        ws_xhci_ring_trb(good, WS_XHCI_RING_SEGS - 1, WS_XHCI_TRBS_PER_SEG - 1);
    uint32_t good_link_control = good_link != NULL ? good_link->control : 0;
    uint64_t good_next = 0x1000;
    uint32_t seed = 0x5EED1234u;
    for (int round = 0; round < 400; round++) {
        seed = seed * 1664525u + 1013904223u;
        unsigned op = seed % 4u;
        if (op == 0) {
            enum ws_xhci_trb_type type = (enum ws_xhci_trb_type)(1u + (seed >> 8) % 40u);
            enum ws_status st = ws_xhci_ring_enqueue(bad, seed, seed >> 3, type, (seed & 1u) != 0);
            CHECK(st == WS_OK || st == WS_ERR_LIMIT);
        }
        else if (op == 1) {
            ws_xhci_ring_dequeue(bad);
        }
        else if (op == 2) {
            (void)ws_xhci_ring_peek(bad);
        }
        else {
            struct ws_xhci_trb *t = ws_xhci_ring_trb(bad, (seed >> 4) % WS_XHCI_RING_SEGS,
                                                     (seed >> 12) % (WS_XHCI_TRBS_PER_SEG - 1));
            if (t != NULL)
                put_trb(t, seed, WS_XHCI_TRB_NORMAL, (seed >> 2) & 1u);
        }
        CHECK(ws_xhci_ring_fill(bad) <= ws_xhci_ring_capacity(bad));
        CHECK(ws_xhci_ring_fill(good) <= ws_xhci_ring_capacity(good));

        /* The good ring still enqueues, reads and drains in order. */
        uint64_t want = 0x1000 + (uint64_t)(round + 1);
        CHECK(ws_xhci_ring_enqueue(good, want, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
        const struct ws_xhci_trb *t = ws_xhci_ring_peek(good);
        CHECK(t != NULL && t->parameter == good_next);
        ws_xhci_ring_dequeue(good);
        good_next++;
        good_link = ws_xhci_ring_trb(good, WS_XHCI_RING_SEGS - 1, WS_XHCI_TRBS_PER_SEG - 1);
        CHECK(good_link != NULL && good_link->control == good_link_control);
    }
    ws_xhci_ring_destroy(bad);
    CHECK(ws_xhci_ring_fill(good) == 1); /* the one TRB not yet drained */
    const struct ws_xhci_trb *last = ws_xhci_ring_peek(good);
    CHECK(last != NULL && last->parameter == good_next);
    ws_xhci_ring_dequeue(good);
    CHECK(ws_xhci_ring_enqueue(good, 0x7777, 0, WS_XHCI_TRB_NORMAL, false) == WS_OK);
    const struct ws_xhci_trb *t = ws_xhci_ring_peek(good);
    CHECK(t != NULL && t->parameter == 0x7777);
    ws_xhci_ring_dequeue(good);
    ws_xhci_ring_destroy(good);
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
    test_type_numbers();
    test_empty_peek_and_links();
    test_enqueue_cycle_layout();
    test_full_ring_refuses_and_changes_nothing();
    test_only_wrap_link_toggles();
    test_consumer_skips_segments_without_toggle();
    test_event_ring_read_by_cycle_bit();
    test_drain_refill_in_order();
    test_hostile_ring_isolation();
    test_type_and_null();
    printf("skylight_xhci: %d checks, %d failed\n", checks, failed);
    return failed == 0 ? 0 : 1;
}
