/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host suite for the Intel 82574L hardware core against a model of the card.
 * Every value comes from the datasheet (register map, descriptor layout,
 * status and error bits), never from the core itself.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "e82574.h"
#include "model.h"

#define RX_DESCS 16u
#define TX_DESCS 16u
#define RX_RING_PA 0x200000ULL
#define TX_RING_PA 0x210000ULL
#define RX_BUF_PA 0x300000ULL
#define TX_DATA_PA 0x400000ULL
#define TX_STRIDE 0x1000u

static unsigned long checks;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static const uint8_t model_mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};

struct fixture {
    struct e82574_model *m;
    struct e82574 c;
    struct e82574_config cfg;
    uint8_t rx_ring[RX_DESCS * 16u];
    uint8_t tx_ring[TX_DESCS * 16u];
    uint8_t rx_buf[RX_DESCS][E82574_RX_BUF_SIZE];
    uint8_t tx_data[8][1600];
    struct e82574_buf bufs[RX_DESCS];
};

static struct fixture fx;

static uint64_t tx_pa(unsigned int slot)
{
    return TX_DATA_PA + (uint64_t)slot * TX_STRIDE;
}

static void setup(void)
{
    struct e82574_host h;
    unsigned int i;

    memset(&fx, 0, sizeof(fx));
    fx.m = model_create();
    if (fx.m == NULL) {
        fprintf(stderr, "model_create failed\n");
        exit(1);
    }
    model_map(fx.m, RX_RING_PA, fx.rx_ring, sizeof(fx.rx_ring));
    model_map(fx.m, TX_RING_PA, fx.tx_ring, sizeof(fx.tx_ring));
    for (i = 0; i < RX_DESCS; i++) {
        fx.bufs[i].vaddr = fx.rx_buf[i];
        fx.bufs[i].paddr = RX_BUF_PA + (uint64_t)i * 0x800ULL;
        fx.bufs[i].len = E82574_RX_BUF_SIZE;
        model_map(fx.m, fx.bufs[i].paddr, fx.bufs[i].vaddr, fx.bufs[i].len);
    }
    for (i = 0; i < 8; i++)
        model_map(fx.m, tx_pa(i), fx.tx_data[i], sizeof(fx.tx_data[0]));
    model_host(fx.m, &h);
    CHECK(e82574_init(&fx.c, &h) == E82574_OK);
    fx.cfg.rx_ring.vaddr = fx.rx_ring;
    fx.cfg.rx_ring.paddr = RX_RING_PA;
    fx.cfg.rx_ring.bytes = sizeof(fx.rx_ring);
    fx.cfg.tx_ring.vaddr = fx.tx_ring;
    fx.cfg.tx_ring.paddr = TX_RING_PA;
    fx.cfg.tx_ring.bytes = sizeof(fx.tx_ring);
    fx.cfg.rx_descs = RX_DESCS;
    fx.cfg.tx_descs = TX_DESCS;
    fx.cfg.rx_buf_size = E82574_RX_BUF_SIZE;
    fx.cfg.rx_bufs = fx.bufs;
}

static void teardown(void)
{
    model_destroy(fx.m);
    fx.m = NULL;
}

static int start_default(void)
{
    return e82574_start(&fx.c, &fx.cfg);
}

static void check_mac(const uint8_t *expect)
{
    uint8_t mac[6];

    e82574_read_mac(&fx.c, mac);
    CHECK(memcmp(mac, expect, 6) == 0);
}

static int send_one(unsigned int slot, uint32_t len, uint32_t flags, uint16_t vlan, uint32_t *first)
{
    struct e82574_tx_seg seg;

    seg.paddr = tx_pa(slot);
    seg.len = len;
    {
        struct e82574_tx_pkt pkt;

        memset(&pkt, 0, sizeof(pkt));
        pkt.segs = &seg;
        pkt.nsegs = 1;
        pkt.flags = flags;
        pkt.vlan = vlan;
        return e82574_tx_submit(&fx.c, &pkt, first);
    }
}

static void fill_frame(uint8_t *p, uint32_t len, uint8_t seed)
{
    uint32_t i;

    for (i = 0; i < len; i++)
        p[i] = (uint8_t)(seed + i);
}

static void test_mac_and_link(void)
{
    uint8_t mac2[6] = {0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE};
    struct e82574_link link;
    struct e82574_config cfg;

    setup();
    CHECK(start_default() == E82574_OK);
    check_mac(model_mac);
    CHECK(e82574_link_read(&fx.c, &link) == E82574_OK);
    CHECK(link.up && link.full_duplex && link.speed_mbps == 1000);
    CHECK(e82574_stats(&fx.c)->link_changes == 0);
    model_set_link(fx.m, false, false, 0);
    CHECK((e82574_interrupt(&fx.c) & E82574_EV_LINK) != 0);
    CHECK(e82574_link_read(&fx.c, &link) == E82574_OK);
    CHECK(!link.up);
    CHECK(e82574_stats(&fx.c)->link_changes == 1);
    model_set_link(fx.m, true, true, 1);
    CHECK(e82574_link_read(&fx.c, &link) == E82574_OK);
    CHECK(link.up && link.full_duplex && link.speed_mbps == 100);
    CHECK(e82574_stats(&fx.c)->link_changes == 2);
    teardown();

    /* EEPROM invalid: the MAC comes from RAL/RAH when RAH.AV is set. */
    setup();
    model_set_eeprom_mac(fx.m, mac2, false);
    fx.m->regs[0x05400u / 4u] = (uint32_t)mac2[0] | ((uint32_t)mac2[1] << 8) |
                                ((uint32_t)mac2[2] << 16) | ((uint32_t)mac2[3] << 24);
    fx.m->regs[0x05404u / 4u] = (uint32_t)mac2[4] | ((uint32_t)mac2[5] << 8) | 0x80000000u;
    CHECK(start_default() == E82574_OK);
    check_mac(mac2);
    teardown();

    /* Config MAC overrides EEPROM and is written to RAL/RAH. */
    setup();
    cfg = fx.cfg;
    memcpy(cfg.mac, mac2, 6);
    CHECK(e82574_start(&fx.c, &cfg) == E82574_OK);
    check_mac(mac2);
    CHECK(model_reg(fx.m, 0x05400u) == 0xCCBBAA02u);
    CHECK(model_reg(fx.m, 0x05404u) == (0x80000000u | 0xEEDDu));
    teardown();

    /* Neither EEPROM nor RAL has a valid address. */
    setup();
    model_set_eeprom_mac(fx.m, mac2, false);
    fx.m->regs[0x05400u / 4u] = 0;
    fx.m->regs[0x05404u / 4u] = 0;
    CHECK(start_default() == E82574_ERR_IO);
    CHECK(e82574_stats(&fx.c)->tx_packets == 0);
    teardown();
}

static void test_set_mac(void)
{
    uint8_t bad[4][6] = {
        {0x01, 0x00, 0x5E, 0x00, 0x00, 0x01},
        {0, 0, 0, 0, 0, 0},
        {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
        {0x03, 0x00, 0x00, 0x00, 0x00, 0x00},
    };
    uint8_t good[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    unsigned int i;

    setup();
    CHECK(start_default() == E82574_OK);
    for (i = 0; i < 4; i++) {
        CHECK(e82574_set_mac(&fx.c, bad[i]) == E82574_ERR_INVAL);
        check_mac(model_mac);
    }
    CHECK(e82574_set_mac(&fx.c, good) == E82574_OK);
    check_mac(good);
    CHECK(model_reg(fx.m, 0x05400u) == 0x33221102u);
    CHECK(model_reg(fx.m, 0x05404u) == (0x80000000u | 0x5544u));
    /* The address a program set outlives a hang, and so do the filters. */
    CHECK(e82574_set_promiscuous(&fx.c, true) == E82574_OK);
    CHECK(e82574_recover(&fx.c) == E82574_OK);
    check_mac(good);
    CHECK(model_reg(fx.m, 0x05400u) == 0x33221102u);
    CHECK((model_reg(fx.m, 0x00100u) & E82574_RCTL_UPE) != 0);
    teardown();
}

static void test_config_reject(void)
{
    struct e82574_config a;
    struct e82574_buf badbuf[RX_DESCS];
    unsigned int i;

    setup();
    a = fx.cfg;
    a.rx_descs = 5;
    CHECK(e82574_start(&fx.c, &a) == E82574_ERR_INVAL);
    a = fx.cfg;
    a.tx_descs = 3;
    CHECK(e82574_start(&fx.c, &a) == E82574_ERR_INVAL);
    a = fx.cfg;
    a.rx_descs = 4096;
    CHECK(e82574_start(&fx.c, &a) == E82574_ERR_INVAL);
    a = fx.cfg;
    a.rx_buf_size = 1024;
    CHECK(e82574_start(&fx.c, &a) == E82574_ERR_INVAL);
    a = fx.cfg;
    a.rx_bufs = NULL;
    CHECK(e82574_start(&fx.c, &a) == E82574_ERR_INVAL);
    a = fx.cfg;
    a.rx_ring.bytes = 128;
    CHECK(e82574_start(&fx.c, &a) == E82574_ERR_INVAL);
    a = fx.cfg;
    a.tx_ring.bytes = 128;
    CHECK(e82574_start(&fx.c, &a) == E82574_ERR_INVAL);
    a = fx.cfg;
    a.rx_ring.paddr = RX_RING_PA + 4;
    CHECK(e82574_start(&fx.c, &a) == E82574_ERR_INVAL);
    a = fx.cfg;
    a.tx_ring.paddr = TX_RING_PA + 8;
    CHECK(e82574_start(&fx.c, &a) == E82574_ERR_INVAL);
    memcpy(badbuf, fx.bufs, sizeof(badbuf));
    badbuf[3].paddr += 4;
    a = fx.cfg;
    a.rx_bufs = badbuf;
    CHECK(e82574_start(&fx.c, &a) == E82574_ERR_INVAL);
    memcpy(badbuf, fx.bufs, sizeof(badbuf));
    badbuf[3].len = 1024;
    a = fx.cfg;
    a.rx_bufs = badbuf;
    CHECK(e82574_start(&fx.c, &a) == E82574_ERR_INVAL);
    a = fx.cfg;
    a.mac[0] = 0x01;
    CHECK(e82574_start(&fx.c, &a) == E82574_ERR_INVAL);
    CHECK(e82574_start(NULL, &fx.cfg) == E82574_ERR_INVAL);
    CHECK(e82574_start(&fx.c, NULL) == E82574_ERR_INVAL);
    CHECK(e82574_start(&fx.c, &fx.cfg) == E82574_OK);
    /* Ring pointers the core wrote. */
    CHECK(model_reg(fx.m, 0x02800u) == (uint32_t)(RX_RING_PA & 0xFFFFFFFFu));
    CHECK(model_reg(fx.m, 0x02804u) == 0);
    CHECK(model_reg(fx.m, 0x02808u) == (uint32_t)sizeof(fx.rx_ring));
    CHECK(model_reg(fx.m, 0x02818u) == RX_DESCS - 1u);
    CHECK(model_reg(fx.m, 0x03800u) == (uint32_t)(TX_RING_PA & 0xFFFFFFFFu));
    CHECK(model_reg(fx.m, 0x03808u) == (uint32_t)sizeof(fx.tx_ring));
    CHECK(model_reg(fx.m, 0x03818u) == 0);
    CHECK((model_reg(fx.m, 0x00100u) & E82574_RCTL_EN) != 0);
    CHECK((model_reg(fx.m, 0x00400u) & E82574_TCTL_EN) != 0);
    (void)i;
    teardown();
}

static void test_msix_and_moderation(void)
{
    setup();
    CHECK(e82574_set_msix(&fx.c, true) == E82574_OK);
    CHECK(e82574_set_moderation(&fx.c, 128, 16) == E82574_OK);
    CHECK(model_reg(fx.m, 0x000C4u) == 128);
    CHECK(model_reg(fx.m, 0x02820u) == 16);
    CHECK(start_default() == E82574_OK);
    /* A reset clears these registers; the core sets them again. */
    CHECK(model_reg(fx.m, 0x000E4u) == 0x00088888u);
    CHECK(model_reg(fx.m, 0x000C4u) == 128);
    CHECK(model_reg(fx.m, 0x02820u) == 16);
    CHECK(e82574_recover(&fx.c) == E82574_OK);
    CHECK(model_reg(fx.m, 0x000E4u) == 0x00088888u);
    CHECK(model_reg(fx.m, 0x000C4u) == 128);
    CHECK(model_reg(fx.m, 0x02820u) == 16);
    CHECK(e82574_irq_enable(&fx.c, true) == E82574_OK);
    CHECK(model_reg(fx.m, 0x000D0u) == 0x01F000DFu);
    CHECK(e82574_irq_enable(&fx.c, false) == E82574_OK);
    CHECK(model_reg(fx.m, 0x000D0u) == 0);
    CHECK(e82574_set_msix(&fx.c, false) == E82574_OK);
    CHECK(model_reg(fx.m, 0x000E4u) == 0);
    CHECK(e82574_set_msix(NULL, true) == E82574_ERR_INVAL);
    teardown();
}

/* From the driver's start to its stop the link is watched, also while no program
   has the interface up and the rings do not run. */
static void test_link_without_rings(void)
{
    struct e82574_link link;
    uint32_t first;

    setup();
    CHECK(e82574_reset(&fx.c) == E82574_OK);
    check_mac(model_mac);
    CHECK(e82574_set_msix(&fx.c, true) == E82574_OK);
    CHECK(e82574_irq_enable(&fx.c, true) == E82574_OK);
    CHECK(e82574_link_start(&fx.c) == E82574_OK);
    CHECK((model_reg(fx.m, 0x00000u) & E82574_CTRL_SLU) != 0);
    CHECK(model_reg(fx.m, 0x000D0u) == (E82574_ICR_LSC | E82574_ICR_MSIX_OTHER));
    CHECK((model_reg(fx.m, 0x00100u) & E82574_RCTL_EN) == 0);
    CHECK(send_one(0, 60, 0, 0, &first) == E82574_ERR_INVAL);
    model_set_link(fx.m, false, true, 2);
    CHECK(model_irq_count(fx.m) == 1);
    CHECK((e82574_interrupt(&fx.c) & E82574_EV_LINK) != 0);
    CHECK(e82574_link_read(&fx.c, &link) == E82574_OK && !link.up);
    /* The second change interrupts too: the first cause was cleared. */
    model_set_link(fx.m, true, true, 2);
    CHECK(model_irq_count(fx.m) == 2);
    CHECK((e82574_interrupt(&fx.c) & E82574_EV_LINK) != 0);
    CHECK(start_default() == E82574_OK);
    CHECK(model_reg(fx.m, 0x000D0u) == 0x01F000DFu);
    CHECK(e82574_stop(&fx.c) == E82574_OK);
    CHECK(model_reg(fx.m, 0x000D0u) == (E82574_ICR_LSC | E82574_ICR_MSIX_OTHER));
    model_set_link(fx.m, false, true, 2);
    CHECK(model_irq_count(fx.m) == 3);
    CHECK(e82574_link_start(NULL) == E82574_ERR_INVAL);
    teardown();
}

static void test_tx_basic(void)
{
    struct e82574_tx_seg segs[3];
    struct e82574_tx_pkt pkt;
    uint32_t first = 99;
    uint32_t reclaimed = 99;
    uint32_t free_desc = 99;
    const struct model_tx_pkt *tp;
    uint8_t expect[100];
    unsigned int i;

    setup();
    CHECK(e82574_tx_space(&fx.c, &free_desc) == E82574_OK);
    CHECK(free_desc == 0);
    CHECK(send_one(0, 60, 0, 0, &first) == E82574_ERR_INVAL);
    CHECK(start_default() == E82574_OK);
    CHECK(e82574_tx_space(&fx.c, &free_desc) == E82574_OK);
    CHECK(free_desc == TX_DESCS - 1u);
    fill_frame(fx.tx_data[0], 60, 0x10);
    CHECK(send_one(0, 60, 0, 0, &first) == E82574_OK);
    CHECK(first == 0);
    CHECK(model_tx_count(fx.m) == 1);
    tp = model_tx_pkt(fx.m, 0);
    CHECK(tp != NULL);
    CHECK(tp->len == 60);
    CHECK(memcmp(tp->data, fx.tx_data[0], 60) == 0);
    CHECK(!tp->vlan_valid && !tp->csum_ctx && tp->context_count == 0);
    CHECK(e82574_tx_space(&fx.c, &free_desc) == E82574_OK);
    CHECK(free_desc == TX_DESCS - 2u);
    CHECK(e82574_tx_clean(&fx.c, &reclaimed) == E82574_OK);
    CHECK(reclaimed == 1);
    CHECK(e82574_tx_clean(&fx.c, &reclaimed) == E82574_OK);
    CHECK(reclaimed == 0);
    CHECK(e82574_stats(&fx.c)->tx_packets == 1);
    CHECK(e82574_stats(&fx.c)->tx_bytes == 60);
    CHECK(e82574_stats(&fx.c)->tx_errors == 0);

    /* Multi-segment frame: payload is concatenated in descriptor order. */
    segs[0].paddr = tx_pa(1);
    segs[0].len = 14;
    segs[1].paddr = tx_pa(2);
    segs[1].len = 46;
    segs[2].paddr = tx_pa(3);
    segs[2].len = 40;
    fill_frame(fx.tx_data[1], 14, 1);
    fill_frame(fx.tx_data[2], 46, 2);
    fill_frame(fx.tx_data[3], 40, 3);
    memcpy(expect, fx.tx_data[1], 14);
    memcpy(expect + 14, fx.tx_data[2], 46);
    memcpy(expect + 60, fx.tx_data[3], 40);
    memset(&pkt, 0, sizeof(pkt));
    pkt.segs = segs;
    pkt.nsegs = 3;
    CHECK(e82574_tx_submit(&fx.c, &pkt, &first) == E82574_OK);
    CHECK(first == 1);
    CHECK(model_tx_count(fx.m) == 2);
    tp = model_tx_pkt(fx.m, 1);
    CHECK(tp != NULL);
    CHECK(tp->len == 100);
    CHECK(memcmp(tp->data, expect, 100) == 0);
    CHECK(e82574_tx_clean(&fx.c, &reclaimed) == E82574_OK);
    CHECK(reclaimed == 3);
    CHECK(e82574_tx_space(&fx.c, &free_desc) == E82574_OK);
    CHECK(free_desc == TX_DESCS - 1u);

    /* Wrap: tail passes the end of the ring and continues at index 0. */
    first = 99;
    for (i = 0; i < 14; i++) {
        CHECK(send_one(4, 64, 0, 0, &first) == E82574_OK);
        CHECK(first == ((4u + i) & (TX_DESCS - 1u)));
        CHECK(e82574_tx_clean(&fx.c, &reclaimed) == E82574_OK);
        CHECK(reclaimed == 1);
    }
    CHECK(e82574_stats(&fx.c)->tx_packets == 1 + 1 + 14);
    CHECK(e82574_stats(&fx.c)->tx_bytes == 60 + 100 + 14u * 64u);
    CHECK(model_tx_count(fx.m) == 2 + 14);
    teardown();
}

static void test_tx_invalid_and_full(void)
{
    struct e82574_tx_seg segs[17];
    struct e82574_tx_seg seg;
    struct e82574_tx_pkt pkt;
    uint32_t first;
    uint32_t reclaimed;
    unsigned int i;

    setup();
    CHECK(start_default() == E82574_OK);
    seg.paddr = tx_pa(0);
    seg.len = 60;
    CHECK(e82574_tx_submit(NULL, NULL, NULL) == E82574_ERR_INVAL);
    memset(&pkt, 0, sizeof(pkt));
    CHECK(e82574_tx_submit(&fx.c, &pkt, NULL) == E82574_ERR_INVAL);
    pkt.segs = &seg;
    pkt.nsegs = 0;
    CHECK(e82574_tx_submit(&fx.c, &pkt, NULL) == E82574_ERR_INVAL);
    pkt.nsegs = 1;
    seg.len = 0;
    CHECK(e82574_tx_submit(&fx.c, &pkt, NULL) == E82574_ERR_INVAL);
    seg.len = 13;
    CHECK(e82574_tx_submit(&fx.c, &pkt, NULL) == E82574_ERR_INVAL);
    seg.len = 1523;
    CHECK(e82574_tx_submit(&fx.c, &pkt, NULL) == E82574_ERR_INVAL);
    seg.len = 60;
    seg.paddr = 0;
    CHECK(e82574_tx_submit(&fx.c, &pkt, NULL) == E82574_ERR_INVAL);
    seg.paddr = tx_pa(0);
    pkt.flags = 0x80;
    CHECK(e82574_tx_submit(&fx.c, &pkt, NULL) == E82574_ERR_INVAL);
    pkt.flags = E82574_TX_F_VLAN;
    pkt.vlan = 4096;
    CHECK(e82574_tx_submit(&fx.c, &pkt, NULL) == E82574_ERR_INVAL);
    pkt.flags = E82574_TX_F_IPV4_CSUM;
    pkt.ip_css = 0;
    pkt.ip_cso = 40;
    pkt.ip_cse = 30;
    CHECK(e82574_tx_submit(&fx.c, &pkt, NULL) == E82574_ERR_INVAL);
    pkt.ip_cso = 14;
    pkt.ip_cse = 15;
    CHECK(e82574_tx_submit(&fx.c, &pkt, NULL) == E82574_ERR_INVAL);
    pkt.ip_cse = 61;
    CHECK(e82574_tx_submit(&fx.c, &pkt, NULL) == E82574_ERR_INVAL);
    pkt.flags = E82574_TX_F_L4_CSUM;
    pkt.l4_css = 14;
    pkt.l4_cso = 16;
    pkt.l4_cse = 80;
    CHECK(e82574_tx_submit(&fx.c, &pkt, NULL) == E82574_ERR_INVAL);
    pkt.l4_css = 20;
    pkt.l4_cso = 16;
    pkt.l4_cse = 0;
    CHECK(e82574_tx_submit(&fx.c, &pkt, NULL) == E82574_ERR_INVAL);
    for (i = 0; i < 17; i++) {
        segs[i].paddr = tx_pa(0);
        segs[i].len = 4;
    }
    pkt.flags = 0;
    pkt.segs = segs;
    pkt.nsegs = 17;
    CHECK(e82574_tx_submit(&fx.c, &pkt, NULL) == E82574_ERR_INVAL);
    CHECK(model_tx_count(fx.m) == 0);
    CHECK(e82574_stats(&fx.c)->tx_packets == 0);

    /* Fill the ring: the 16th descriptor is reserved for the head. */
    for (i = 0; i < TX_DESCS - 1u; i++)
        CHECK(send_one(0, 60, 0, 0, &first) == E82574_OK);
    CHECK(e82574_tx_space(&fx.c, &first) == E82574_OK);
    CHECK(first == 0);
    CHECK(send_one(0, 60, 0, 0, &first) == E82574_ERR_NOSPC);
    CHECK(e82574_tx_clean(&fx.c, &reclaimed) == E82574_OK);
    CHECK(reclaimed == TX_DESCS - 1u);
    CHECK(send_one(0, 60, 0, 0, &first) == E82574_OK);
    CHECK(e82574_tx_clean(&fx.c, &reclaimed) == E82574_OK);
    CHECK(reclaimed == 1);
    CHECK(e82574_stats(&fx.c)->tx_packets == TX_DESCS - 1u + 1u);
    teardown();
}

static void test_tx_offloads_vlan(void)
{
    struct e82574_tx_seg segs[2];
    struct e82574_tx_pkt pkt;
    const struct model_tx_pkt *tp;
    uint32_t first;
    uint32_t reclaimed;
    uint32_t lower;

    setup();
    CHECK(start_default() == E82574_OK);
    fill_frame(fx.tx_data[0], 14, 0x30);
    fill_frame(fx.tx_data[1], 46, 0x40);
    segs[0].paddr = tx_pa(0);
    segs[0].len = 14;
    segs[1].paddr = tx_pa(1);
    segs[1].len = 46;
    memset(&pkt, 0, sizeof(pkt));
    pkt.segs = segs;
    pkt.nsegs = 2;
    pkt.flags = E82574_TX_F_IPV4_CSUM | E82574_TX_F_L4_CSUM | E82574_TX_F_L4_TCP | E82574_TX_F_VLAN;
    pkt.vlan = 100;
    pkt.ip_css = 0;
    pkt.ip_cso = 14;
    pkt.ip_cse = 34;
    pkt.l4_css = 14;
    pkt.l4_cso = 40;
    pkt.l4_cse = 0;
    CHECK(e82574_tx_submit(&fx.c, &pkt, &first) == E82574_OK);
    CHECK(first == 0);
    CHECK(model_tx_count(fx.m) == 1);
    tp = model_tx_pkt(fx.m, 0);
    CHECK(tp != NULL);
    CHECK(tp->len == 60);
    CHECK(tp->vlan_valid && tp->vlan == 100);
    CHECK(tp->csum_ctx && tp->context_count == 1);
    CHECK(tp->ip_info == ((uint32_t)0 | ((uint32_t)14 << 8) | ((uint32_t)33 << 16)));
    CHECK(tp->tcp_info == (((uint32_t)14) | ((uint32_t)40 << 8)));
    /* The first data descriptor asks for both checksums. */
    CHECK(tp->options == 3u);
    /* Descriptor 0 is the context descriptor, 1 and 2 the data ones. */
    lower = (uint32_t)fx.tx_ring[0 * 16 + 8] | ((uint32_t)fx.tx_ring[0 * 16 + 9] << 8) |
            ((uint32_t)fx.tx_ring[0 * 16 + 10] << 16) | ((uint32_t)fx.tx_ring[0 * 16 + 11] << 24);
    CHECK((lower & 0x20000000u) != 0);
    CHECK((lower & 0x00F00000u) == 0);
    lower = (uint32_t)fx.tx_ring[1 * 16 + 8] | ((uint32_t)fx.tx_ring[1 * 16 + 9] << 8) |
            ((uint32_t)fx.tx_ring[1 * 16 + 10] << 16) | ((uint32_t)fx.tx_ring[1 * 16 + 11] << 24);
    CHECK((lower & 0x00100000u) == E82574_TXD_DTYP_D);
    CHECK((lower & (0x40u << 24)) == 0);
    lower = (uint32_t)fx.tx_ring[2 * 16 + 8] | ((uint32_t)fx.tx_ring[2 * 16 + 9] << 8) |
            ((uint32_t)fx.tx_ring[2 * 16 + 10] << 16) | ((uint32_t)fx.tx_ring[2 * 16 + 11] << 24);
    CHECK(((lower >> 24) & E82574_TXD_CMD_EOP) != 0);
    CHECK(((lower >> 24) & E82574_TXD_CMD_IFCS) != 0);
    CHECK(((lower >> 24) & E82574_TXD_CMD_RS) != 0);
    CHECK(((lower >> 24) & E82574_TXD_CMD_VLE) != 0);
    CHECK(((lower >> 24) & E82574_TXD_CMD_DEXT) != 0);
    CHECK((uint32_t)fx.tx_ring[2 * 16 + 14] == 100u);
    CHECK(e82574_tx_clean(&fx.c, &reclaimed) == E82574_OK);
    CHECK(reclaimed == 3);
    /* Without VLAN the VLE bit and special field stay clear. */
    memset(&pkt, 0, sizeof(pkt));
    pkt.segs = segs;
    pkt.nsegs = 1;
    CHECK(e82574_tx_submit(&fx.c, &pkt, &first) == E82574_OK);
    CHECK((fx.tx_ring[first * 16 + 11] & (E82574_TXD_CMD_VLE | E82574_TXD_CMD_DEXT)) == 0);
    CHECK((fx.tx_ring[first * 16 + 12] & ~1u) == 0);
    CHECK((uint32_t)fx.tx_ring[first * 16 + 13] == 0);
    teardown();
}

static void test_tx_reordered_completions(void)
{
    uint32_t first;
    uint32_t reclaimed;
    struct e82574_tx_seg seg;
    struct e82574_tx_pkt pkt;

    setup();
    CHECK(start_default() == E82574_OK);
    seg.paddr = tx_pa(0);
    seg.len = 64;
    memset(&pkt, 0, sizeof(pkt));
    pkt.segs = &seg;
    pkt.nsegs = 1;
    model_hold_next_tx(fx.m, true);
    CHECK(e82574_tx_submit(&fx.c, &pkt, &first) == E82574_OK);
    CHECK(first == 0);
    model_hold_next_tx(fx.m, true);
    CHECK(e82574_tx_submit(&fx.c, &pkt, &first) == E82574_OK);
    CHECK(first == 1);
    CHECK(e82574_tx_submit(&fx.c, &pkt, &first) == E82574_OK);
    CHECK(first == 2);
    CHECK(model_tx_count(fx.m) == 3);
    /* Frame 0 is still in flight: nothing behind it can be reclaimed. */
    CHECK(e82574_tx_clean(&fx.c, &reclaimed) == E82574_OK);
    CHECK(reclaimed == 0);
    /* Frame 1 completes first; it must wait for frame 0. */
    CHECK(model_complete_held_tx(fx.m, 1) == 0);
    CHECK(e82574_tx_clean(&fx.c, &reclaimed) == E82574_OK);
    CHECK(reclaimed == 0);
    CHECK(e82574_tx_clean(&fx.c, &reclaimed) == E82574_OK);
    CHECK(reclaimed == 0);
    CHECK(model_complete_held_tx(fx.m, 0) == 0);
    CHECK(e82574_tx_clean(&fx.c, &reclaimed) == E82574_OK);
    CHECK(reclaimed == 3);
    CHECK(e82574_stats(&fx.c)->tx_errors == 0);
    teardown();
}

static void test_tx_hang_and_recover(void)
{
    uint32_t first;
    uint32_t reclaimed;
    uint32_t free_desc;

    setup();
    CHECK(start_default() == E82574_OK);
    model_set_tx_hang(fx.m, true);
    CHECK(send_one(0, 60, 0, 0, &first) == E82574_OK);
    CHECK(e82574_watchdog(&fx.c) == 0);
    model_advance_ms(fx.m, 999);
    CHECK(e82574_watchdog(&fx.c) == 0);
    model_advance_ms(fx.m, 1);
    CHECK(e82574_watchdog(&fx.c) == E82574_EV_HANG);
    CHECK(e82574_stats(&fx.c)->tx_hangs == 1);
    CHECK(e82574_stats(&fx.c)->resets == 1);
    CHECK(e82574_stats(&fx.c)->tx_dropped == 1);
    CHECK(e82574_stats(&fx.c)->tx_errors == 1);
    CHECK(e82574_tx_space(&fx.c, &free_desc) == E82574_OK);
    CHECK(free_desc == TX_DESCS - 1u);
    CHECK(e82574_watchdog(&fx.c) == 0);
    /* After recovery the ring works again. */
    model_set_tx_hang(fx.m, false);
    model_set_eeprom_mac(fx.m, model_mac, true);
    /* hw_reset re-reads EEPROM; compensate for the reset clearing regs. */
    CHECK(e82574_recover(&fx.c) == E82574_OK);
    CHECK(e82574_stats(&fx.c)->resets == 2);
    CHECK(send_one(1, 64, 0, 0, &first) == E82574_OK);
    CHECK(e82574_tx_clean(&fx.c, &reclaimed) == E82574_OK);
    CHECK(reclaimed == 1);
    teardown();
}

/* Frames that complete slowly are not a hang. */
static void test_slow_is_not_a_hang(void)
{
    uint32_t first;
    uint32_t reclaimed;
    unsigned int i;

    setup();
    CHECK(start_default() == E82574_OK);
    for (i = 0; i < 3; i++) {
        model_hold_next_tx(fx.m, true);
        CHECK(send_one(i, 60, 0, 0, &first) == E82574_OK);
    }
    for (i = 0; i < 2; i++) {
        model_advance_ms(fx.m, 900);
        CHECK(model_complete_held_tx(fx.m, i) == 0);
        CHECK(e82574_tx_clean(&fx.c, &reclaimed) == E82574_OK);
        CHECK(reclaimed == 1);
        CHECK(e82574_watchdog(&fx.c) == 0);
    }
    model_advance_ms(fx.m, 1000);
    CHECK(e82574_watchdog(&fx.c) == E82574_EV_HANG);
    teardown();
}

static void test_reset_and_stop(void)
{
    struct e82574_rx rx;
    uint32_t first;
    uint32_t reclaimed;
    uint8_t frame[64];

    setup();
    CHECK(start_default() == E82574_OK);
    fill_frame(frame, 64, 0x55);
    model_set_tx_hang(fx.m, true);
    CHECK(send_one(0, 60, 0, 0, &first) == E82574_OK);
    CHECK(model_rx_inject(fx.m, frame, 64, 0, 0) == 0);
    model_rx_pump(fx.m);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_OK);
    CHECK(e82574_reset(&fx.c) == E82574_OK);
    CHECK(e82574_rx_pop(&fx.c, NULL) == E82574_ERR_INVAL);
    CHECK(e82574_stats(&fx.c)->resets == 1);
    CHECK(e82574_stats(&fx.c)->tx_dropped == 1);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_ERR_AGAIN);
    CHECK(model_reg(fx.m, 0x02818u) == RX_DESCS - 1u);
    model_set_tx_hang(fx.m, false);
    model_set_eeprom_mac(fx.m, model_mac, true);
    CHECK(model_rx_inject(fx.m, frame, 64, 0, 0) == 0);
    model_rx_pump(fx.m);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_OK);
    CHECK(rx.len == 64);
    CHECK(e82574_rx_release(&fx.c, &rx) == E82574_OK);
    CHECK(e82574_stop(&fx.c) == E82574_OK);
    CHECK(e82574_tx_clean(&fx.c, &reclaimed) == E82574_OK);
    CHECK(reclaimed == 0);
    CHECK(send_one(0, 60, 0, 0, &first) == E82574_ERR_INVAL);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_ERR_AGAIN);
    CHECK(e82574_watchdog(&fx.c) == 0);
    teardown();
}

static void test_removed_card(void)
{
    uint8_t frame[64];

    setup();
    CHECK(start_default() == E82574_OK);
    CHECK(!e82574_gone(&fx.c));
    model_set_removed(fx.m, true);
    CHECK((e82574_interrupt(&fx.c) & E82574_EV_GONE) != 0);
    CHECK(e82574_gone(&fx.c));
    CHECK(e82574_link_read(&fx.c, NULL) == E82574_ERR_INVAL);
    {
        struct e82574_link link;

        CHECK(e82574_link_read(&fx.c, &link) == E82574_ERR_NODEV);
    }
    CHECK(send_one(0, 60, 0, 0, NULL) == E82574_ERR_NODEV);
    {
        struct e82574_rx rx;

        CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_ERR_NODEV);
        CHECK(e82574_rx_release(&fx.c, &rx) == E82574_ERR_NODEV);
    }
    CHECK(e82574_watchdog(&fx.c) == E82574_EV_GONE);
    CHECK(e82574_interrupt(&fx.c) == E82574_EV_GONE);
    CHECK(e82574_set_mac(&fx.c, model_mac) == E82574_ERR_NODEV);
    CHECK(e82574_reset(&fx.c) == E82574_ERR_NODEV);
    CHECK(e82574_stop(&fx.c) == E82574_ERR_NODEV);
    CHECK(e82574_set_msix(&fx.c, true) == E82574_ERR_NODEV);
    CHECK(e82574_set_promiscuous(&fx.c, true) == E82574_ERR_NODEV);
    (void)frame;
    teardown();
}

static void test_rx_normal_and_release(void)
{
    struct e82574_rx rx;
    uint8_t frame[64];
    uint8_t good[100];
    unsigned int i;

    setup();
    CHECK(start_default() == E82574_OK);
    fill_frame(frame, 64, 0x70);
    fill_frame(good, 100, 0x20);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_ERR_AGAIN);
    CHECK(model_rx_inject(fx.m, frame, 64, 10, E82574_RXD_STAT_VP | E82574_RXD_STAT_IPCS) == 0);
    model_rx_pump(fx.m);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_OK);
    CHECK(rx.index == 0);
    CHECK(rx.len == 64);
    CHECK(rx.data == fx.rx_buf[0]);
    CHECK(memcmp(rx.data, frame, 64) == 0);
    CHECK(rx.vlan_tagged && rx.vlan == 10);
    CHECK((rx.status & (E82574_RXD_STAT_DD | E82574_RXD_STAT_EOP | E82574_RXD_STAT_VP |
                        E82574_RXD_STAT_IPCS)) ==
          (E82574_RXD_STAT_DD | E82574_RXD_STAT_EOP | E82574_RXD_STAT_VP | E82574_RXD_STAT_IPCS));
    CHECK(rx.errors == 0);
    CHECK(e82574_stats(&fx.c)->rx_packets == 1);
    CHECK(e82574_stats(&fx.c)->rx_bytes == 64);
    /* A second pop before the release must not deliver another frame. */
    CHECK(model_rx_inject(fx.m, good, 100, 0, 0) == 0);
    model_rx_pump(fx.m);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_ERR_BUSY);
    CHECK(e82574_rx_release(&fx.c, NULL) == E82574_ERR_INVAL);
    {
        struct e82574_rx stale = rx;

        CHECK(e82574_rx_release(&fx.c, &stale) == E82574_OK);
        CHECK(e82574_rx_release(&fx.c, &stale) == E82574_ERR_INVAL);
    }
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_OK);
    CHECK(rx.index == 1);
    CHECK(rx.len == 100);
    CHECK(memcmp(rx.data, good, 100) == 0);
    CHECK(!rx.vlan_tagged);
    CHECK(e82574_rx_release(&fx.c, &rx) == E82574_OK);
    /* Fill every descriptor but the reserved one and drain again. */
    for (i = 0; i < RX_DESCS - 2u; i++) {
        CHECK(model_rx_inject(fx.m, frame, 64, 0, 0) == 0);
        model_rx_pump(fx.m);
        CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_OK);
        CHECK(rx.index == ((2u + i) & (RX_DESCS - 1u)));
        CHECK(e82574_rx_release(&fx.c, &rx) == E82574_OK);
    }
    CHECK(e82574_stats(&fx.c)->rx_packets == 2 + (RX_DESCS - 2u));
    CHECK(e82574_stats(&fx.c)->rx_dropped == 0);
    teardown();
}

static void test_rx_reordered(void)
{
    struct e82574_rx rx;
    uint8_t a[60];
    uint8_t b[70];

    setup();
    CHECK(start_default() == E82574_OK);
    fill_frame(a, 60, 0x01);
    fill_frame(b, 70, 0x02);
    /* The card writes slot 0 held, then slot 1 held, and completes 1 first. */
    CHECK(model_rx_inject_raw(fx.m, a, 60, 60, 0x02, 0, 0, true) == 0);
    CHECK(model_rx_inject_raw(fx.m, b, 70, 70, 0x02, 0, 0, true) == 0);
    model_rx_pump(fx.m);
    CHECK(model_rx_present(fx.m, 1) == 0);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_ERR_AGAIN);
    CHECK(model_rx_present(fx.m, 0) == 0);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_OK);
    CHECK(rx.index == 0 && rx.len == 60);
    CHECK(memcmp(rx.data, a, 60) == 0);
    CHECK(e82574_rx_release(&fx.c, &rx) == E82574_OK);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_OK);
    CHECK(rx.index == 1 && rx.len == 70);
    CHECK(memcmp(rx.data, b, 70) == 0);
    CHECK(e82574_rx_release(&fx.c, &rx) == E82574_OK);
    CHECK(e82574_stats(&fx.c)->rx_packets == 2);
    teardown();
}

static void test_rx_bad_descriptors(void)
{
    struct e82574_rx rx;
    const struct e82574_stats *st;
    uint8_t data[1600];
    uint8_t good[64];
    unsigned int i;

    setup();
    CHECK(start_default() == E82574_OK);
    fill_frame(data, sizeof(data), 0x33);
    fill_frame(good, 64, 0x77);
    st = e82574_stats(&fx.c);
    /* Claimed length zero, below the minimum, above the frame limit. */
    CHECK(model_rx_inject_raw(fx.m, data, 0, 0, 0x02, 0, 0, false) == 0);
    model_rx_pump(fx.m);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_ERR_AGAIN);
    CHECK(st->rx_dropped == 1 && st->rx_length_errors == 1);
    CHECK(model_rx_inject_raw(fx.m, data, 13, 13, 0x02, 0, 0, false) == 0);
    model_rx_pump(fx.m);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_ERR_AGAIN);
    CHECK(st->rx_dropped == 2 && st->rx_length_errors == 2);
    CHECK(model_rx_inject_raw(fx.m, data, 20, 1523, 0x02, 0, 0, false) == 0);
    model_rx_pump(fx.m);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_ERR_AGAIN);
    CHECK(st->rx_dropped == 3 && st->rx_length_errors == 3);
    CHECK(model_rx_inject_raw(fx.m, data, 20, 65535, 0x02, 0, 0, false) == 0);
    model_rx_pump(fx.m);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_ERR_AGAIN);
    CHECK(st->rx_dropped == 4 && st->rx_length_errors == 4);
    /* A multi-descriptor frame (no EOP) is dropped, not delivered. */
    CHECK(model_rx_inject_raw(fx.m, data, 64, 64, 0, 0, 0, false) == 0);
    model_rx_pump(fx.m);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_ERR_AGAIN);
    CHECK(st->rx_dropped == 5 && st->rx_length_errors == 5);
    /* A damaged frame is dropped: CE, SE, SEQ, CXE, RXE. */
    for (i = 0; i < 5; i++) {
        static const uint8_t damage[5] = {0x01, 0x02, 0x04, 0x10, 0x80};
        uint8_t err = damage[i];

        CHECK(model_rx_inject_raw(fx.m, data, 64, 64, 0x02, err, 0, false) == 0);
        model_rx_pump(fx.m);
        CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_ERR_AGAIN);
        CHECK(st->rx_dropped == 6 + i);
        CHECK(st->rx_errors == 1 + i);
    }
    /* The next valid frame after the bad ones is delivered. */
    CHECK(model_rx_inject(fx.m, good, 64, 0, 0) == 0);
    model_rx_pump(fx.m);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_OK);
    CHECK(rx.len == 64);
    CHECK(memcmp(rx.data, good, 64) == 0);
    CHECK(e82574_rx_release(&fx.c, &rx) == E82574_OK);
    CHECK(st->rx_packets == 1);
    CHECK(st->rx_dropped == 10);
    CHECK(st->rx_length_errors == 5);
    CHECK(st->rx_errors == 5);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_ERR_AGAIN);
    /* A frame with a wrong checksum in it (TCPE, IPE) is the stack's to judge. */
    CHECK(model_rx_inject_raw(fx.m, good, 64, 64, 0x02, 0x60, 0, false) == 0);
    model_rx_pump(fx.m);
    CHECK(e82574_rx_pop(&fx.c, &rx) == E82574_OK);
    CHECK(rx.errors == 0x60);
    CHECK(e82574_rx_release(&fx.c, &rx) == E82574_OK);
    CHECK(st->rx_errors == 5 && st->rx_dropped == 10);
    teardown();
}

/* 82574 datasheet, RCTL.MO: a 12-bit slice of the internally stored
   destination address (bytes reversed), shifts 36, 35, 34 and 32. */
static uint32_t test_ds_hash(const uint8_t mac[6], unsigned int mo)
{
    static const unsigned int shifts[4] = {36, 35, 34, 32};
    uint64_t addr = 0;
    unsigned int i;

    for (i = 0; i < 6; i++)
        addr |= (uint64_t)mac[i] << (8 * i);
    return (uint32_t)((addr >> shifts[mo & 3u]) & 0xFFFu);
}

static void test_filters(void)
{
    uint8_t macs[3][6] = {
        {0x01, 0x00, 0x5E, 0x00, 0x00, 0x01},
        {0x33, 0x33, 0x00, 0x00, 0x00, 0x01},
        {0x01, 0x80, 0xC2, 0x00, 0x00, 0x00},
    };
    uint16_t vids[3] = {10, 100, 4095};
    uint16_t badvid = 4096;
    uint32_t h;
    unsigned int i;
    unsigned int j;
    const uint8_t example[6] = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC};

    CHECK(test_ds_hash(example, 0) == 0xBC9u);
    CHECK(test_ds_hash(example, 1) == 0x793u);
    CHECK(test_ds_hash(example, 2) == 0xF26u);
    CHECK(test_ds_hash(example, 3) == 0xC9Au);

    setup();
    CHECK(start_default() == E82574_OK);
    CHECK(e82574_set_multicast(&fx.c, macs, 3) == E82574_OK);
    CHECK(e82574_set_multicast(&fx.c, macs, 1025) == E82574_ERR_INVAL);
    for (i = 0; i < 128; i++) {
        uint32_t want = 0;

        for (j = 0; j < 3; j++) {
            h = test_ds_hash(macs[j], 0);
            if ((h >> 5) == i)
                want |= 1u << (h & 31u);
        }
        CHECK(model_reg(fx.m, 0x05200u + i * 4u) == want);
    }
    /* RCTL.MO selects the slice; index 0xBC9 lands in MTA word 0x5E. */
    CHECK(e82574_set_multicast_offset(&fx.c, 1) == E82574_OK);
    CHECK((model_reg(fx.m, 0x00100u) & E82574_RCTL_MO_MASK) == (1u << E82574_RCTL_MO_SHIFT));
    CHECK(e82574_set_multicast(&fx.c, &example, 1) == E82574_OK);
    CHECK(model_reg(fx.m, 0x05200u + (0x793u >> 5) * 4u) == (1u << (0x793u & 31u)));
    CHECK(e82574_set_multicast_offset(&fx.c, 4) == E82574_ERR_INVAL);
    CHECK(e82574_set_multicast_offset(&fx.c, 0) == E82574_OK);
    CHECK(e82574_set_multicast(&fx.c, macs, 3) == E82574_OK);
    CHECK((model_reg(fx.m, 0x00100u) & E82574_RCTL_MO_MASK) == 0);
    CHECK(e82574_set_multicast(&fx.c, NULL, 0) == E82574_OK);
    for (i = 0; i < 128; i++)
        CHECK(model_reg(fx.m, 0x05200u + i * 4u) == 0);

    CHECK(e82574_set_promiscuous(&fx.c, true) == E82574_OK);
    CHECK((model_reg(fx.m, 0x00100u) & (E82574_RCTL_UPE | E82574_RCTL_MPE)) ==
          (E82574_RCTL_UPE | E82574_RCTL_MPE));
    CHECK(e82574_set_promiscuous(&fx.c, false) == E82574_OK);
    CHECK((model_reg(fx.m, 0x00100u) & (E82574_RCTL_UPE | E82574_RCTL_MPE)) == 0);
    CHECK(e82574_set_all_multicast(&fx.c, true) == E82574_OK);
    CHECK((model_reg(fx.m, 0x00100u) & (E82574_RCTL_UPE | E82574_RCTL_MPE)) == E82574_RCTL_MPE);
    CHECK(e82574_set_all_multicast(&fx.c, false) == E82574_OK);
    CHECK((model_reg(fx.m, 0x00100u) & E82574_RCTL_MPE) == 0);

    CHECK(e82574_set_vlan(&fx.c, true, vids, 3) == E82574_OK);
    CHECK((model_reg(fx.m, 0x00000u) & E82574_CTRL_VME) != 0);
    CHECK((model_reg(fx.m, 0x00100u) & E82574_RCTL_VFE) != 0);
    CHECK(model_reg(fx.m, 0x05600u + 0 * 4u) == (1u << 10));
    CHECK(model_reg(fx.m, 0x05600u + 3 * 4u) == (1u << 4));
    CHECK(model_reg(fx.m, 0x05600u + 127 * 4u) == (1u << 31));
    for (i = 1; i < 3; i++)
        CHECK(model_reg(fx.m, 0x05600u + i * 4u) == 0);
    CHECK(e82574_set_vlan(&fx.c, true, &badvid, 1) == E82574_ERR_INVAL);
    CHECK(e82574_set_vlan(&fx.c, false, NULL, 0) == E82574_OK);
    CHECK((model_reg(fx.m, 0x00000u) & E82574_CTRL_VME) == 0);
    CHECK((model_reg(fx.m, 0x00100u) & E82574_RCTL_VFE) == 0);
    CHECK(model_reg(fx.m, 0x05600u + 127 * 4u) == 0);
    teardown();
}

static void test_interrupts(void)
{
    uint32_t first;
    uint32_t ev;
    uint8_t frame[64];

    setup();
    CHECK(e82574_set_msix(&fx.c, true) == E82574_OK);
    CHECK(e82574_irq_enable(&fx.c, true) == E82574_OK);
    CHECK(start_default() == E82574_OK);
    CHECK(model_reg(fx.m, 0x000D0u) == 0x01F000DFu);
    CHECK(e82574_interrupt(&fx.c) == 0);
    CHECK(model_irq_count(fx.m) == 0);
    CHECK(send_one(0, 60, 0, 0, &first) == E82574_OK);
    CHECK(model_irq_count(fx.m) == 1);
    ev = e82574_interrupt(&fx.c);
    CHECK((ev & E82574_EV_TX) != 0);
    CHECK(e82574_interrupt(&fx.c) == 0);
    fill_frame(frame, 64, 0x90);
    CHECK(model_rx_inject(fx.m, frame, 64, 0, 0) == 0);
    model_rx_pump(fx.m);
    CHECK(model_irq_count(fx.m) == 2);
    ev = e82574_interrupt(&fx.c);
    CHECK((ev & E82574_EV_RX) != 0);
    model_raise_interrupt(fx.m, E82574_ICR_RXO);
    ev = e82574_interrupt(&fx.c);
    CHECK((ev & E82574_EV_ERROR) != 0);
    CHECK(e82574_stats(&fx.c)->rx_overflows == 1);
    model_raise_interrupt(fx.m, E82574_ICR_RXSEQ);
    ev = e82574_interrupt(&fx.c);
    CHECK((ev & E82574_EV_ERROR) != 0);
    model_raise_interrupt(fx.m, E82574_ICR_LSC);
    ev = e82574_interrupt(&fx.c);
    CHECK((ev & E82574_EV_LINK) != 0);
    CHECK(e82574_irq_enable(&fx.c, false) == E82574_OK);
    CHECK(model_reg(fx.m, 0x000D0u) == 0);
    CHECK(send_one(0, 60, 0, 0, &first) == E82574_OK);
    /* One each for sent, received, overrun and link; RXSEQ has no vector with MSI-X. */
    CHECK(model_irq_count(fx.m) == 4);
    /* In MSI-X mode the per-queue causes route to vector 0 through IVAR. */
    CHECK(e82574_irq_enable(&fx.c, true) == E82574_OK);
    model_raise_interrupt(fx.m, E82574_ICR_RXQ0);
    ev = e82574_interrupt(&fx.c);
    CHECK((ev & E82574_EV_RX) != 0);
    model_raise_interrupt(fx.m, E82574_ICR_TXQ0);
    ev = e82574_interrupt(&fx.c);
    CHECK((ev & E82574_EV_TX) != 0);
    /* The same cause again, before the driver looks at the rings, is not lost. */
    model_raise_interrupt(fx.m, E82574_ICR_TXQ0);
    CHECK((e82574_interrupt(&fx.c) & E82574_EV_TX) != 0);
    CHECK(e82574_interrupt(&fx.c) == 0);
    teardown();
}

int main(void)
{
    test_mac_and_link();
    test_set_mac();
    test_config_reject();
    test_msix_and_moderation();
    test_link_without_rings();
    test_tx_basic();
    test_tx_invalid_and_full();
    test_tx_offloads_vlan();
    test_tx_reordered_completions();
    test_tx_hang_and_recover();
    test_slow_is_not_a_hang();
    test_reset_and_stop();
    test_removed_card();
    test_rx_normal_and_release();
    test_rx_reordered();
    test_rx_bad_descriptors();
    test_filters();
    test_interrupts();
    printf("io82574l: %lu checks, 0 failed\n", checks);
    return 0;
}
