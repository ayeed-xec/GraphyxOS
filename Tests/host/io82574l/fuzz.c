/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Receive fuzzer for the 82574L hardware core. Input bytes drive descriptor
 * contents, lengths, error bits, TX submissions, resets and card removal.
 * The invariants hold for every input: no out-of-bounds access or undefined
 * behaviour, buffer canaries intact, statistics monotone, and a frame handed
 * to the caller is always well formed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "e82574.h"
#include "model.h"

#define FZ_RX_DESCS 8u
#define FZ_TX_DESCS 8u
#define FZ_RX_RING_PA 0x200000ULL
#define FZ_TX_RING_PA 0x210000ULL
#define FZ_RX_BUF_PA 0x300000ULL
#define FZ_TX_PA 0x400000ULL
#define FZ_STRIDE 0x800u
#define FZ_CANARY 0xA5u
#define FZ_TAIL 32u

struct fz_fixture {
    struct e82574_model *m;
    struct e82574 c;
    struct e82574_config cfg;
    uint8_t rx_ring[FZ_RX_DESCS * 16u];
    uint8_t tx_ring[FZ_TX_DESCS * 16u];
    uint8_t rx_buf[FZ_RX_DESCS][E82574_RX_BUF_SIZE + FZ_TAIL];
    uint8_t tx_data[2][FZ_STRIDE];
    struct e82574_buf bufs[FZ_RX_DESCS];
};

static struct fz_fixture f;
static uint8_t fz_frame[MODEL_MAX_FRAME];
static unsigned long fz_failures;

static void fz_die(const char *what, unsigned int line)
{
    fprintf(stderr, "fuzz invariant failed at %u: %s\n", line, what);
    fz_failures++;
    abort();
}

#define FZ_REQUIRE(cond)                                                                           \
    do {                                                                                           \
        if (!(cond))                                                                               \
            fz_die(#cond, __LINE__);                                                               \
    } while (0)

static void fz_setup(void)
{
    struct e82574_host h;
    unsigned int i;
    unsigned int j;

    memset(&f, 0, sizeof(f));
    f.m = model_create();
    if (f.m == NULL)
        fz_die("model_create", __LINE__);
    for (i = 0; i < FZ_RX_DESCS; i++)
        memset(f.rx_buf[i] + E82574_RX_BUF_SIZE, FZ_CANARY, FZ_TAIL);
    model_map(f.m, FZ_RX_RING_PA, f.rx_ring, sizeof(f.rx_ring));
    model_map(f.m, FZ_TX_RING_PA, f.tx_ring, sizeof(f.tx_ring));
    for (i = 0; i < FZ_RX_DESCS; i++) {
        f.bufs[i].vaddr = f.rx_buf[i];
        f.bufs[i].paddr = FZ_RX_BUF_PA + (uint64_t)i * 0x800ULL;
        f.bufs[i].len = E82574_RX_BUF_SIZE;
        model_map(f.m, f.bufs[i].paddr, f.bufs[i].vaddr, f.bufs[i].len);
    }
    for (j = 0; j < 2; j++)
        model_map(f.m, FZ_TX_PA + (uint64_t)j * FZ_STRIDE, f.tx_data[j], sizeof(f.tx_data[j]));
    model_host(f.m, &h);
    FZ_REQUIRE(e82574_init(&f.c, &h) == E82574_OK);
    f.cfg.rx_ring.vaddr = f.rx_ring;
    f.cfg.rx_ring.paddr = FZ_RX_RING_PA;
    f.cfg.rx_ring.bytes = sizeof(f.rx_ring);
    f.cfg.tx_ring.vaddr = f.tx_ring;
    f.cfg.tx_ring.paddr = FZ_TX_RING_PA;
    f.cfg.tx_ring.bytes = sizeof(f.tx_ring);
    f.cfg.rx_descs = FZ_RX_DESCS;
    f.cfg.tx_descs = FZ_TX_DESCS;
    f.cfg.rx_buf_size = E82574_RX_BUF_SIZE;
    f.cfg.rx_bufs = f.bufs;
}

static void fz_check_canaries(void)
{
    unsigned int i;
    unsigned int j;

    for (i = 0; i < FZ_RX_DESCS; i++)
        for (j = 0; j < FZ_TAIL; j++)
            FZ_REQUIRE(f.rx_buf[i][E82574_RX_BUF_SIZE + j] == FZ_CANARY);
}

static void fz_check_stats(const struct e82574_stats *prev)
{
    const struct e82574_stats *s = e82574_stats(&f.c);

    FZ_REQUIRE(s->rx_packets >= prev->rx_packets);
    FZ_REQUIRE(s->rx_bytes >= prev->rx_bytes);
    FZ_REQUIRE(s->rx_dropped >= prev->rx_dropped);
    FZ_REQUIRE(s->rx_errors >= prev->rx_errors);
    FZ_REQUIRE(s->rx_length_errors >= prev->rx_length_errors);
    FZ_REQUIRE(s->rx_overflows >= prev->rx_overflows);
    FZ_REQUIRE(s->tx_packets >= prev->tx_packets);
    FZ_REQUIRE(s->tx_bytes >= prev->tx_bytes);
    FZ_REQUIRE(s->tx_errors >= prev->tx_errors);
    FZ_REQUIRE(s->tx_dropped >= prev->tx_dropped);
    FZ_REQUIRE(s->tx_hangs >= prev->tx_hangs);
    FZ_REQUIRE(s->resets >= prev->resets);
    FZ_REQUIRE(s->link_changes >= prev->link_changes);
}

static uint8_t fz_next(const uint8_t *data, size_t size, size_t *pos)
{
    if (*pos >= size)
        return 0;
    return data[(*pos)++];
}

static void fz_tx(const uint8_t *data, size_t size, size_t *pos)
{
    struct e82574_tx_seg segs[3];
    struct e82574_tx_pkt pkt;
    uint32_t total;
    uint32_t n;
    uint32_t len1;
    uint32_t len2;
    uint32_t first;
    unsigned int i;

    total = 14u + (uint32_t)(fz_next(data, size, pos) % 1500u);
    n = 1u + (uint32_t)(fz_next(data, size, pos) % 3u);
    if (n == 1u) {
        segs[0].paddr = FZ_TX_PA;
        segs[0].len = total;
    }
    else if (n == 2u) {
        len1 = 14u + (uint32_t)(fz_next(data, size, pos) % (total - 13u));
        segs[0].paddr = FZ_TX_PA;
        segs[0].len = len1;
        segs[1].paddr = FZ_TX_PA + FZ_STRIDE;
        segs[1].len = total - len1;
    }
    else {
        len1 = 1u + (uint32_t)(fz_next(data, size, pos) % (total - 2u));
        len2 = 1u + (uint32_t)(fz_next(data, size, pos) % (total - len1 - 1u));
        segs[0].paddr = FZ_TX_PA;
        segs[0].len = len1;
        segs[1].paddr = FZ_TX_PA + FZ_STRIDE;
        segs[1].len = len2;
        segs[2].paddr = FZ_TX_PA;
        segs[2].len = total - len1 - len2;
    }
    memset(&pkt, 0, sizeof(pkt));
    pkt.segs = segs;
    pkt.nsegs = n;
    pkt.flags = (uint32_t)fz_next(data, size, pos) & 0x1Fu;
    pkt.vlan = (uint16_t)(fz_next(data, size, pos) & 0x0FFFu);
    pkt.ip_css = 0;
    pkt.ip_cso = (uint8_t)(fz_next(data, size, pos) % (total < 256u ? total : 1500u));
    pkt.ip_cse = pkt.ip_cso;
    pkt.l4_css = 14;
    pkt.l4_cso = pkt.ip_cso;
    pkt.l4_cse = 0;
    for (i = 0; i < 2; i++)
        f.tx_data[i][0] = fz_next(data, size, pos);
    if (e82574_tx_submit(&f.c, &pkt, &first) == E82574_OK)
        FZ_REQUIRE(first < FZ_TX_DESCS);
}

static void fz_rx(const uint8_t *data, size_t size, size_t *pos)
{
    uint32_t actual = (uint32_t)fz_next(data, size, pos);
    uint32_t claimed;
    uint8_t status;
    uint8_t errors;
    uint16_t special;
    bool hold;
    unsigned int i;

    actual = 14u + actual * 5u;
    if (actual > MODEL_MAX_FRAME)
        actual = MODEL_MAX_FRAME;
    claimed = (uint32_t)fz_next(data, size, pos) | ((uint32_t)fz_next(data, size, pos) << 8);
    if ((fz_next(data, size, pos) & 7u) == 0)
        claimed = (uint32_t)fz_next(data, size, pos);
    status = fz_next(data, size, pos);
    errors = fz_next(data, size, pos);
    special = (uint16_t)(fz_next(data, size, pos) | (uint16_t)(fz_next(data, size, pos) << 8));
    hold = (fz_next(data, size, pos) & 1u) != 0;
    for (i = 0; i < actual; i++)
        fz_frame[i] = fz_next(data, size, pos);
    (void)model_rx_inject_raw(f.m, fz_frame, actual, claimed, status, errors, special, hold);
    model_rx_pump(f.m);
}

static void fz_drain(void)
{
    struct e82574_rx rx;
    unsigned int guard;

    for (guard = 0; guard < 4; guard++) {
        int r = e82574_rx_pop(&f.c, &rx);

        if (r == E82574_ERR_AGAIN || r == E82574_ERR_BUSY || r == E82574_ERR_NODEV)
            break;
        FZ_REQUIRE(r == E82574_OK);
        FZ_REQUIRE(rx.len >= 14u && rx.len <= 1522u);
        FZ_REQUIRE(rx.index < FZ_RX_DESCS);
        FZ_REQUIRE(rx.data == f.rx_buf[rx.index]);
        if (rx.vlan_tagged)
            FZ_REQUIRE(rx.vlan <= 4095u);
        if ((guard & 1u) == 0) {
            /* Pop again before releasing: must be refused. */
            struct e82574_rx again;

            FZ_REQUIRE(e82574_rx_pop(&f.c, &again) == E82574_ERR_BUSY);
        }
        FZ_REQUIRE(e82574_rx_release(&f.c, &rx) == E82574_OK);
        FZ_REQUIRE(e82574_rx_release(&f.c, &rx) != E82574_OK);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    struct e82574_stats prev;
    size_t pos = 0;
    unsigned int steps = 0;

    fz_setup();
    FZ_REQUIRE(e82574_enable_msix(&f.c, 0xFEE01000ULL, 0x40u) == E82574_OK);
    FZ_REQUIRE(e82574_irq_enable(&f.c, true) == E82574_OK);
    FZ_REQUIRE(e82574_start(&f.c, &f.cfg) == E82574_OK);
    prev = *e82574_stats(&f.c);
    while (pos < size && steps < 256u) {
        uint8_t op = fz_next(data, size, &pos) & 7u;
        struct e82574_link link;
        uint32_t free_desc = 0xFFFFFFFFu;
        uint32_t reclaimed = 0;
        uint32_t ev;

        steps++;
        switch (op) {
        case 0:
        case 1:
            fz_rx(data, size, &pos);
            break;
        case 2:
            fz_tx(data, size, &pos);
            break;
        case 3: {
            int r = e82574_tx_clean(&f.c, &reclaimed);

            FZ_REQUIRE(r == E82574_OK || (r == E82574_ERR_NODEV && e82574_gone(&f.c)));
            break;
        }
        case 4:
            fz_drain();
            break;
        case 5:
            (void)e82574_set_promiscuous(&f.c, (fz_next(data, size, &pos) & 1u) != 0);
            (void)e82574_set_all_multicast(&f.c, (fz_next(data, size, &pos) & 1u) != 0);
            model_set_link(f.m, (fz_next(data, size, &pos) & 1u) != 0,
                           (fz_next(data, size, &pos) & 1u) != 0,
                           (uint8_t)(fz_next(data, size, &pos) % 3u));
            (void)e82574_link_read(&f.c, &link);
            (void)e82574_interrupt(&f.c);
            break;
        case 6:
            model_advance_ms(f.m, (uint32_t)fz_next(data, size, &pos) * 8u);
            ev = e82574_watchdog(&f.c);
            if ((ev & (E82574_EV_HANG | E82574_EV_GONE)) != 0)
                (void)e82574_recover(&f.c);
            if ((fz_next(data, size, &pos) & 7u) == 0)
                (void)e82574_reset(&f.c);
            break;
        case 7:
            if ((fz_next(data, size, &pos) & 7u) == 0) {
                model_set_removed(f.m, true);
                ev = e82574_interrupt(&f.c);
                FZ_REQUIRE((ev & E82574_EV_GONE) != 0);
                model_set_removed(f.m, false);
                FZ_REQUIRE(e82574_gone(&f.c));
                FZ_REQUIRE(e82574_stop(&f.c) == E82574_ERR_NODEV);
                FZ_REQUIRE(e82574_start(&f.c, &f.cfg) == E82574_ERR_NODEV);
            }
            else {
                (void)model_rx_present(f.m, (uint32_t)fz_next(data, size, &pos) % FZ_RX_DESCS);
            }
            break;
        default:
            break;
        }
        FZ_REQUIRE(model_tx_bad(f.m) == 0);
        FZ_REQUIRE(model_rx_bad(f.m) == 0);
        FZ_REQUIRE(e82574_tx_space(&f.c, &free_desc) == E82574_OK || free_desc == 0);
        FZ_REQUIRE(free_desc <= FZ_TX_DESCS - 1u);
        FZ_REQUIRE(e82574_tx_space(&f.c, &free_desc) == E82574_OK || e82574_gone(&f.c));
        fz_check_canaries();
        fz_check_stats(&prev);
        prev = *e82574_stats(&f.c);
    }
    fz_check_canaries();
    if (!e82574_gone(&f.c))
        FZ_REQUIRE(e82574_stop(&f.c) == E82574_OK);
    model_destroy(f.m);
    return 0;
}

#ifdef E82574_FUZZ_STANDALONE
static uint32_t fz_rand_state = 0x12345678u;

static uint32_t fz_rand(void)
{
    uint32_t x = fz_rand_state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    fz_rand_state = x;
    return x;
}

int main(int argc, char **argv)
{
    unsigned long iterations = 20000;
    unsigned long it;
    uint8_t buf[512];
    unsigned long seed;

    if (argc > 1)
        iterations = strtoul(argv[1], NULL, 10);
    seed = 0x9E3779B9u;
    for (it = 0; it < iterations; it++) {
        size_t len = 4u + (size_t)(fz_rand() % (sizeof(buf) - 3u));
        size_t i;

        fz_rand_state = (uint32_t)(seed + it * 2654435761u);
        for (i = 0; i < len; i++)
            buf[i] = (uint8_t)fz_rand();
        LLVMFuzzerTestOneInput(buf, len);
    }
    if (fz_failures != 0) {
        fprintf(stderr, "io82574l-fuzz: %lu failures\n", fz_failures);
        return 1;
    }
    printf("io82574l-fuzz: %lu iterations, 0 failures\n", iterations);
    return 0;
}
#endif
