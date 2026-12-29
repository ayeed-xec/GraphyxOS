/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "e82574.h"

#include <string.h>

#define E82574_RAH_AV 0x80000000u
#define E82574_GONE_VALUE 0xFFFFFFFFu
#define E82574_TIPG_DEFAULT 0x0060200Au
#define E82574_TCTL_CT 15u
#define E82574_TCTL_COLD 64u
#define E82574_RING_DESC_SIZE 16u
#define E82574_MAX_DESC_BYTES (E82574_RING_DESCS_MAX * 16u)
#define E82574_PCI_CAP_PTR 0x34u
#define E82574_PCI_CAP_MSIX 0x11u

static uint16_t get_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void put_le64(uint8_t *p, uint64_t v)
{
    put_le32(p, (uint32_t)(v & 0xFFFFFFFFu));
    put_le32(p + 4, (uint32_t)(v >> 32));
}

static bool is_present_offset(uint32_t off)
{
    switch (off) {
    case E82574_REG_CTRL:
    case E82574_REG_STATUS:
    case E82574_REG_EERD:
    case E82574_REG_ICR:
    case E82574_REG_RAL:
    case E82574_REG_RAH:
    case E82574_REG_RDBAL:
    case E82574_REG_RDBAH:
    case E82574_REG_RDLEN:
    case E82574_REG_TDBAL:
    case E82574_REG_TDBAH:
    case E82574_REG_TDLEN:
        return true;
    default:
        return false;
    }
}

static int reg_rd(struct e82574 *c, uint32_t off, uint32_t *out)
{
    uint32_t v;

    if (c->gone)
        return E82574_ERR_NODEV;
    v = c->host.read32(c->host.ctx, off);
    if (is_present_offset(off) && v == E82574_GONE_VALUE) {
        c->gone = true;
        c->started = false;
        c->failed = true;
        return E82574_ERR_NODEV;
    }
    *out = v;
    return E82574_OK;
}

static int reg_wr(struct e82574 *c, uint32_t off, uint32_t val)
{
    if (c->gone)
        return E82574_ERR_NODEV;
    c->host.write32(c->host.ctx, off, val);
    return E82574_OK;
}

static void dma_wmb(struct e82574 *c)
{
    if (c->host.dma_wmb != NULL)
        c->host.dma_wmb(c->host.ctx);
}

static void dma_rmb(struct e82574 *c)
{
    if (c->host.dma_rmb != NULL)
        c->host.dma_rmb(c->host.ctx);
}

static uint32_t host_now(struct e82574 *c)
{
    return c->host.now_ms(c->host.ctx);
}

static void host_delay(struct e82574 *c, uint32_t ms)
{
    if (c->host.delay_ms != NULL)
        c->host.delay_ms(c->host.ctx, ms);
}

static bool power_of_two(uint32_t n)
{
    return n != 0 && (n & (n - 1)) == 0;
}

static bool mac_is_zero(const uint8_t mac[6])
{
    uint8_t or_all = 0;
    uint8_t and_all = 0xFF;
    size_t i;

    for (i = 0; i < 6; i++) {
        or_all = (uint8_t)(or_all | mac[i]);
        and_all = (uint8_t)(and_all & mac[i]);
    }
    return or_all == 0 || and_all == 0xFF;
}

static bool mac_is_unicast(const uint8_t mac[6])
{
    return (mac[0] & 1u) == 0;
}

static bool mac_valid(const uint8_t mac[6])
{
    return mac_is_unicast(mac) && !mac_is_zero(mac);
}

static int write_ral(struct e82574 *c, const uint8_t mac[6])
{
    uint32_t ral = (uint32_t)mac[0] | ((uint32_t)mac[1] << 8) | ((uint32_t)mac[2] << 16) |
                   ((uint32_t)mac[3] << 24);
    uint32_t rah = (uint32_t)mac[4] | ((uint32_t)mac[5] << 8) | E82574_RAH_AV;
    int err;

    err = reg_wr(c, E82574_REG_RAL, ral);
    if (err != E82574_OK)
        return err;
    return reg_wr(c, E82574_REG_RAH, rah);
}

static int read_ral_mac(struct e82574 *c, uint8_t mac[6])
{
    uint32_t ral;
    uint32_t rah;
    int err;

    err = reg_rd(c, E82574_REG_RAL, &ral);
    if (err != E82574_OK)
        return err;
    err = reg_rd(c, E82574_REG_RAH, &rah);
    if (err != E82574_OK)
        return err;
    if ((rah & E82574_RAH_AV) == 0)
        return E82574_ERR_INVAL;
    mac[0] = (uint8_t)(ral & 0xFFu);
    mac[1] = (uint8_t)((ral >> 8) & 0xFFu);
    mac[2] = (uint8_t)((ral >> 16) & 0xFFu);
    mac[3] = (uint8_t)((ral >> 24) & 0xFFu);
    mac[4] = (uint8_t)(rah & 0xFFu);
    mac[5] = (uint8_t)((rah >> 8) & 0xFFu);
    if (!mac_valid(mac))
        return E82574_ERR_INVAL;
    return E82574_OK;
}

static int eeprom_read(struct e82574 *c, uint32_t word, uint16_t *out)
{
    uint32_t i;
    uint32_t v;
    int err;

    if (word >= 64)
        return E82574_ERR_INVAL;
    err = reg_wr(c, E82574_REG_EERD, E82574_EERD_START | (word << E82574_EERD_ADDR_SHIFT));
    if (err != E82574_OK)
        return err;
    for (i = 0; i < 100; i++) {
        err = reg_rd(c, E82574_REG_EERD, &v);
        if (err != E82574_OK)
            return err;
        if ((v & E82574_EERD_DONE) != 0) {
            *out = (uint16_t)((v >> E82574_EERD_DATA_SHIFT) & 0xFFFFu);
            return E82574_OK;
        }
        host_delay(c, 1);
    }
    return E82574_ERR_TIMEOUT;
}

static int read_eeprom_mac(struct e82574 *c, uint8_t mac[6])
{
    uint16_t w[4];
    uint32_t i;
    int err;

    for (i = 0; i < 4; i++) {
        err = eeprom_read(c, i, &w[i]);
        if (err != E82574_OK)
            return err;
    }
    if ((w[3] >> 8) != 0x5Au)
        return E82574_ERR_INVAL;
    mac[0] = (uint8_t)(w[0] & 0xFFu);
    mac[1] = (uint8_t)((w[0] >> 8) & 0xFFu);
    mac[2] = (uint8_t)(w[1] & 0xFFu);
    mac[3] = (uint8_t)((w[1] >> 8) & 0xFFu);
    mac[4] = (uint8_t)(w[2] & 0xFFu);
    mac[5] = (uint8_t)((w[2] >> 8) & 0xFFu);
    if (!mac_valid(mac))
        return E82574_ERR_INVAL;
    return E82574_OK;
}

static void msix_set_word(struct e82574 *c, uint32_t entry, uint32_t word, uint32_t value)
{
    if (c->host.msix_write32 != NULL)
        c->host.msix_write32(c->host.ctx, entry, word, value);
}

static int msix_apply(struct e82574 *c)
{
    uint32_t w0;
    uint32_t msg;

    if (c->msi_cap == 0 || c->host.cfg_read32 == NULL || c->host.cfg_write32 == NULL)
        return E82574_ERR_NOSYS;
    w0 = c->host.cfg_read32(c->host.ctx, c->msi_cap);
    if (w0 == E82574_GONE_VALUE) {
        c->gone = true;
        c->started = false;
        return E82574_ERR_NODEV;
    }
    msg = (w0 >> 16) & 0xFFFFu;
    msg = (msg & 0x07FFu) | 0x8000u;
    c->host.cfg_write32(c->host.ctx, c->msi_cap, (w0 & 0xFFFFu) | (msg << 16));
    msix_set_word(c, 0, 0, (uint32_t)(c->msi_addr & 0xFFFFFFFFu));
    msix_set_word(c, 0, 1, (uint32_t)(c->msi_addr >> 32));
    msix_set_word(c, 0, 2, c->msi_data);
    msix_set_word(c, 0, 3, 0);
    /* IVAR: INT_Alloc[0..4] = RxQ0, RxQ1, TxQ0, TxQ1, Other; each nibble is a
       3-bit vector number and a valid bit at bit 3. Only table entry 0 is
       programmed, so every cause is routed to vector 0 (0x00088888). */
    (void)reg_wr(c, E82574_REG_IVAR, 0x00088888u);
    return E82574_OK;
}

static uint32_t rctl_value(const struct e82574 *c)
{
    uint32_t v = E82574_RCTL_EN | E82574_RCTL_BAM | E82574_RCTL_SECRC | E82574_RCTL_BSIZE_2048;

    if (c->promisc)
        v |= E82574_RCTL_UPE | E82574_RCTL_MPE;
    else if (c->allmulti)
        v |= E82574_RCTL_MPE;
    if (c->vlan_enabled)
        v |= E82574_RCTL_VFE;
    v |= ((uint32_t)(c->mc_offset & 3u)) << E82574_RCTL_MO_SHIFT;
    return v;
}

static int refresh_link(struct e82574 *c)
{
    uint32_t st;
    uint32_t code;
    uint32_t speed;
    uint32_t cur;
    int err;

    err = reg_rd(c, E82574_REG_STATUS, &st);
    if (err != E82574_OK)
        return err;
    code = (st & E82574_STATUS_SPEED_MASK) >> E82574_STATUS_SPEED_SHIFT;
    if (code == 0)
        speed = 10;
    else if (code == 1)
        speed = 100;
    else if (code == 2)
        speed = 1000;
    else
        speed = 0;
    cur = ((st & E82574_STATUS_LU) != 0 ? 0x1u : 0u) | ((st & E82574_STATUS_FD) != 0 ? 0x2u : 0u) |
          (speed << 8);
    if (c->last_link != 0xFFFFFFFFu && c->last_link != cur)
        c->stats.link_changes++;
    c->last_link = cur;
    return E82574_OK;
}

static int hw_reset(struct e82574 *c)
{
    uint32_t v;
    uint32_t i;
    uint8_t mac[6];
    int err;
    bool done = false;

    if (c->gone)
        return E82574_ERR_NODEV;
    c->stats.tx_dropped += c->tx_in_use;
    c->stats.tx_errors += c->tx_in_use;
    err = reg_wr(c, E82574_REG_IMC, 0xFFFFFFFFu);
    if (err != E82574_OK)
        return err;
    err = reg_wr(c, E82574_REG_RCTL, 0);
    if (err != E82574_OK)
        return err;
    err = reg_wr(c, E82574_REG_TCTL, 0);
    if (err != E82574_OK)
        return err;
    err = reg_rd(c, E82574_REG_CTRL, &v);
    if (err != E82574_OK)
        return err;
    err = reg_wr(c, E82574_REG_CTRL, v | E82574_CTRL_RST);
    if (err != E82574_OK)
        return err;
    for (i = 0; i < 100; i++) {
        err = reg_rd(c, E82574_REG_CTRL, &v);
        if (err != E82574_OK)
            return err;
        if ((v & E82574_CTRL_RST) == 0) {
            done = true;
            break;
        }
        host_delay(c, 1);
    }
    if (!done) {
        c->failed = true;
        return E82574_ERR_TIMEOUT;
    }
    host_delay(c, 2);

    err = read_eeprom_mac(c, mac);
    if (err == E82574_ERR_NODEV)
        return err;
    if (err != E82574_OK) {
        err = read_ral_mac(c, mac);
        if (err == E82574_ERR_NODEV)
            return err;
        if (err != E82574_OK) {
            c->failed = true;
            return E82574_ERR_IO;
        }
    }
    if (!mac_is_zero(c->cfg.mac)) {
        if (!mac_valid(c->cfg.mac)) {
            c->failed = true;
            return E82574_ERR_INVAL;
        }
        memcpy(mac, c->cfg.mac, 6);
    }
    memcpy(c->mac, mac, 6);
    err = write_ral(c, mac);
    if (err != E82574_OK)
        return err;

    c->rx_clean = 0;
    c->rx_held = 0;
    c->rx_busy = false;
    c->tx_clean = 0;
    c->tx_tail = 0;
    c->tx_in_use = 0;
    c->tx_pending = false;
    c->started = false;
    c->failed = false;

    if (c->msix_enabled) {
        err = msix_apply(c);
        if (err != E82574_OK)
            return err;
    }
    return E82574_OK;
}

static uint8_t *rx_desc_ptr(struct e82574 *c, uint32_t idx)
{
    return (uint8_t *)c->cfg.rx_ring.vaddr + ((size_t)idx * E82574_RING_DESC_SIZE);
}

static uint8_t *tx_desc_ptr(struct e82574 *c, uint32_t idx)
{
    return (uint8_t *)c->cfg.tx_ring.vaddr + ((size_t)idx * E82574_RING_DESC_SIZE);
}

static void rx_desc_arm(struct e82574 *c, uint32_t idx)
{
    uint8_t *d = rx_desc_ptr(c, idx);

    put_le64(d, c->cfg.rx_bufs[idx].paddr);
    put_le16(d + 8, 0);
    put_le16(d + 10, 0);
    d[12] = 0;
    d[13] = 0;
    put_le16(d + 14, 0);
}

static int write_filters(struct e82574 *c)
{
    uint32_t i;
    int err;

    for (i = 0; i < 128; i++) {
        err = reg_wr(c, E82574_REG_MTA + i * 4u, c->mta[i]);
        if (err != E82574_OK)
            return err;
        err = reg_wr(c, E82574_REG_VFTA + i * 4u, c->vfta[i]);
        if (err != E82574_OK)
            return err;
    }
    return E82574_OK;
}

static uint32_t irq_mask_value(const struct e82574 *c);

static int program_rings(struct e82574 *c)
{
    uint32_t i;
    uint16_t rdt;
    uint32_t rlen = (uint32_t)c->cfg.rx_descs * E82574_RING_DESC_SIZE;
    uint32_t tlen = (uint32_t)c->cfg.tx_descs * E82574_RING_DESC_SIZE;
    uint32_t ctrl;
    uint32_t tctl;
    int err;

    for (i = 0; i < c->cfg.rx_descs; i++)
        rx_desc_arm(c, i);
    for (i = 0; i < c->cfg.tx_descs; i++)
        memset(tx_desc_ptr(c, i), 0, E82574_RING_DESC_SIZE);
    dma_wmb(c);

    err = reg_wr(c, E82574_REG_RDBAL, (uint32_t)(c->cfg.rx_ring.paddr & 0xFFFFFFFFu));
    if (err != E82574_OK)
        return err;
    err = reg_wr(c, E82574_REG_RDBAH, (uint32_t)(c->cfg.rx_ring.paddr >> 32));
    if (err != E82574_OK)
        return err;
    err = reg_wr(c, E82574_REG_RDLEN, rlen);
    if (err != E82574_OK)
        return err;
    err = reg_wr(c, E82574_REG_RDH, 0);
    if (err != E82574_OK)
        return err;
    rdt = (uint16_t)(c->cfg.rx_descs - 1);
    err = reg_wr(c, E82574_REG_RDT, rdt);
    if (err != E82574_OK)
        return err;

    err = reg_wr(c, E82574_REG_TDBAL, (uint32_t)(c->cfg.tx_ring.paddr & 0xFFFFFFFFu));
    if (err != E82574_OK)
        return err;
    err = reg_wr(c, E82574_REG_TDBAH, (uint32_t)(c->cfg.tx_ring.paddr >> 32));
    if (err != E82574_OK)
        return err;
    err = reg_wr(c, E82574_REG_TDLEN, tlen);
    if (err != E82574_OK)
        return err;
    err = reg_wr(c, E82574_REG_TDH, 0);
    if (err != E82574_OK)
        return err;
    err = reg_wr(c, E82574_REG_TDT, 0);
    if (err != E82574_OK)
        return err;

    err = write_filters(c);
    if (err != E82574_OK)
        return err;
    err = reg_wr(c, E82574_REG_TIPG, E82574_TIPG_DEFAULT);
    if (err != E82574_OK)
        return err;
    ctrl = E82574_CTRL_SLU | (c->vlan_enabled ? E82574_CTRL_VME : 0u);
    err = reg_wr(c, E82574_REG_CTRL, ctrl);
    if (err != E82574_OK)
        return err;
    err = reg_wr(c, E82574_REG_RCTL, rctl_value(c));
    if (err != E82574_OK)
        return err;
    tctl = E82574_TCTL_EN | E82574_TCTL_PSP | (E82574_TCTL_CT << E82574_TCTL_CT_SHIFT) |
           (E82574_TCTL_COLD << E82574_TCTL_COLD_SHIFT);
    err = reg_wr(c, E82574_REG_TCTL, tctl);
    if (err != E82574_OK)
        return err;
    err = reg_wr(c, E82574_REG_RDT, rdt);
    if (err != E82574_OK)
        return err;

    dma_wmb(c);
    c->started = true;
    if (c->irq_mask) {
        err = reg_wr(c, E82574_REG_IMS, irq_mask_value(c));
        if (err != E82574_OK)
            return err;
        err = reg_wr(c, E82574_REG_IMC, 0);
        if (err != E82574_OK)
            return err;
    }
    else {
        err = reg_wr(c, E82574_REG_IMC, 0xFFFFFFFFu);
        if (err != E82574_OK)
            return err;
    }
    return refresh_link(c);
}

static bool cfg_valid(const struct e82574_config *cfg)
{
    uint32_t i;

    if (cfg->rx_descs < E82574_RING_DESCS_MIN || cfg->rx_descs > E82574_RING_DESCS_MAX ||
        cfg->tx_descs < E82574_RING_DESCS_MIN || cfg->tx_descs > E82574_RING_DESCS_MAX)
        return false;
    if (!power_of_two(cfg->rx_descs) || !power_of_two(cfg->tx_descs))
        return false;
    if (cfg->rx_ring.vaddr == NULL || cfg->tx_ring.vaddr == NULL || cfg->rx_bufs == NULL)
        return false;
    if (cfg->rx_ring.bytes < (size_t)cfg->rx_descs * E82574_RING_DESC_SIZE ||
        cfg->tx_ring.bytes < (size_t)cfg->tx_descs * E82574_RING_DESC_SIZE)
        return false;
    if (cfg->rx_ring.bytes > E82574_MAX_DESC_BYTES || cfg->tx_ring.bytes > E82574_MAX_DESC_BYTES)
        return false;
    if ((cfg->rx_ring.paddr & 0xFu) != 0 || (cfg->tx_ring.paddr & 0xFu) != 0)
        return false;
    if (cfg->rx_ring.paddr > UINT64_MAX - cfg->rx_ring.bytes ||
        cfg->tx_ring.paddr > UINT64_MAX - cfg->tx_ring.bytes)
        return false;
    if (cfg->rx_buf_size != E82574_RX_BUF_SIZE)
        return false;
    for (i = 0; i < cfg->rx_descs; i++) {
        const struct e82574_buf *b = &cfg->rx_bufs[i];

        if (b->len < cfg->rx_buf_size || (b->paddr & 0xFu) != 0)
            return false;
        if (b->paddr > UINT64_MAX - b->len)
            return false;
    }
    if (!mac_is_zero(cfg->mac) && !mac_valid(cfg->mac))
        return false;
    return true;
}

int e82574_init(struct e82574 *c, const struct e82574_host *host)
{
    if (c == NULL || host == NULL || host->read32 == NULL || host->write32 == NULL ||
        host->now_ms == NULL)
        return E82574_ERR_INVAL;
    memset(c, 0, sizeof(*c));
    c->host = *host;
    c->last_link = 0xFFFFFFFFu;
    c->tx_timeout_ms = 1000;
    return E82574_OK;
}

void e82574_fini(struct e82574 *c)
{
    if (c == NULL)
        return;
    c->started = false;
    c->host.ctx = NULL;
}

bool e82574_gone(const struct e82574 *c)
{
    return c != NULL && c->gone;
}

void e82574_read_mac(const struct e82574 *c, uint8_t mac[6])
{
    if (c == NULL || mac == NULL)
        return;
    memcpy(mac, c->mac, 6);
}

int e82574_set_mac(struct e82574 *c, const uint8_t mac[6])
{
    int err;

    if (c == NULL || mac == NULL)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    if (!mac_valid(mac))
        return E82574_ERR_INVAL;
    err = write_ral(c, mac);
    if (err != E82574_OK)
        return err;
    memcpy(c->mac, mac, 6);
    return E82574_OK;
}

int e82574_link_read(struct e82574 *c, struct e82574_link *out)
{
    uint32_t st;
    uint32_t code;
    int err;

    if (c == NULL || out == NULL)
        return E82574_ERR_INVAL;
    err = reg_rd(c, E82574_REG_STATUS, &st);
    if (err != E82574_OK)
        return err;
    out->up = (st & E82574_STATUS_LU) != 0;
    out->full_duplex = (st & E82574_STATUS_FD) != 0;
    code = (st & E82574_STATUS_SPEED_MASK) >> E82574_STATUS_SPEED_SHIFT;
    if (code == 0)
        out->speed_mbps = 10;
    else if (code == 1)
        out->speed_mbps = 100;
    else if (code == 2)
        out->speed_mbps = 1000;
    else
        out->speed_mbps = 0;
    err = refresh_link(c);
    if (err != E82574_OK)
        return err;
    return E82574_OK;
}

int e82574_set_promiscuous(struct e82574 *c, bool promisc)
{
    int err;

    if (c == NULL)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    c->promisc = promisc;
    if (!c->started)
        return E82574_OK;
    err = reg_wr(c, E82574_REG_RCTL, rctl_value(c));
    if (err != E82574_OK)
        return err;
    return E82574_OK;
}

int e82574_set_all_multicast(struct e82574 *c, bool allmulti)
{
    int err;

    if (c == NULL)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    c->allmulti = allmulti;
    if (!c->started)
        return E82574_OK;
    err = reg_wr(c, E82574_REG_RCTL, rctl_value(c));
    if (err != E82574_OK)
        return err;
    return E82574_OK;
}

static uint32_t mc_hash(const uint8_t mac[6], uint8_t mo)
{
    /* 82574 datasheet 7.2.5.2 / Table 7-? RCTL.MO: a 12-bit slice of the
       internally stored destination address (bytes in reverse order), with
       the first bit of the first byte on the wire at bit 0. */
    uint64_t addr = ((uint64_t)mac[5] << 40) | ((uint64_t)mac[4] << 32) | ((uint64_t)mac[3] << 24) |
                    ((uint64_t)mac[2] << 16) | ((uint64_t)mac[1] << 8) | (uint64_t)mac[0];
    static const uint8_t shifts[4] = {36, 35, 34, 32};

    return (uint32_t)((addr >> shifts[mo & 3u]) & 0xFFFu);
}

int e82574_set_multicast(struct e82574 *c, const uint8_t (*macs)[6], size_t count)
{
    size_t i;
    int err;

    if (c == NULL || (count > 0 && macs == NULL))
        return E82574_ERR_INVAL;
    if (count > 1024)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    memset(c->mta, 0, sizeof(c->mta));
    for (i = 0; i < count; i++) {
        uint32_t h = mc_hash(macs[i], c->mc_offset);
        if (macs[i][0] == 0 && macs[i][1] == 0 && macs[i][2] == 0 && macs[i][3] == 0 &&
            macs[i][4] == 0 && macs[i][5] == 0)
            continue;
        c->mta[h >> 5] |= 1u << (h & 31u);
    }
    if (!c->started)
        return E82574_OK;
    for (i = 0; i < 128; i++) {
        err = reg_wr(c, E82574_REG_MTA + (uint32_t)i * 4u, c->mta[i]);
        if (err != E82574_OK)
            return err;
    }
    return E82574_OK;
}

int e82574_set_multicast_offset(struct e82574 *c, uint8_t mo)
{
    if (c == NULL || mo > 3)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    c->mc_offset = mo;
    if (!c->started)
        return E82574_OK;
    return reg_wr(c, E82574_REG_RCTL, rctl_value(c));
}

int e82574_set_vlan(struct e82574 *c, bool enable, const uint16_t *vids, size_t nvids)
{
    size_t i;
    uint32_t r;
    int err;

    if (c == NULL || (nvids > 0 && vids == NULL))
        return E82574_ERR_INVAL;
    if (nvids > 4096)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    memset(c->vfta, 0, sizeof(c->vfta));
    for (i = 0; i < nvids; i++) {
        uint16_t vid = vids[i];

        if (vid > 4095)
            return E82574_ERR_INVAL;
        c->vfta[vid >> 5] |= 1u << (vid & 31u);
    }
    c->vlan_enabled = enable;
    if (!c->started)
        return E82574_OK;
    for (i = 0; i < 128; i++) {
        err = reg_wr(c, E82574_REG_VFTA + (uint32_t)i * 4u, c->vfta[i]);
        if (err != E82574_OK)
            return err;
    }
    err = reg_rd(c, E82574_REG_CTRL, &r);
    if (err != E82574_OK)
        return err;
    if (enable)
        r |= E82574_CTRL_VME;
    else
        r &= ~E82574_CTRL_VME;
    err = reg_wr(c, E82574_REG_CTRL, r);
    if (err != E82574_OK)
        return err;
    return reg_wr(c, E82574_REG_RCTL, rctl_value(c));
}

int e82574_enable_msix(struct e82574 *c, uint64_t addr, uint32_t data)
{
    uint32_t ptr;
    uint32_t i;
    uint32_t w0 = 0;
    uint32_t w1;
    uint32_t msg;
    uint32_t nvec;
    uint32_t bir;
    uint32_t offset;
    int err;

    if (c == NULL)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    if (c->host.cfg_read32 == NULL || c->host.cfg_write32 == NULL || c->host.msix_read32 == NULL ||
        c->host.msix_write32 == NULL)
        return E82574_ERR_NOSYS;
    ptr = c->host.cfg_read32(c->host.ctx, E82574_PCI_CAP_PTR);
    if (ptr == E82574_GONE_VALUE) {
        c->gone = true;
        return E82574_ERR_NODEV;
    }
    ptr &= 0xFCu;
    for (i = 0; i < 48 && ptr >= 0x40u; i++) {
        w0 = c->host.cfg_read32(c->host.ctx, ptr);
        if (w0 == E82574_GONE_VALUE) {
            c->gone = true;
            return E82574_ERR_NODEV;
        }
        if ((w0 & 0xFFu) == E82574_PCI_CAP_MSIX)
            break;
        ptr = (w0 >> 8) & 0xFCu;
    }
    if (i == 48 || ptr < 0x40u || (w0 & 0xFFu) != E82574_PCI_CAP_MSIX)
        return E82574_ERR_NOSYS;
    msg = (w0 >> 16) & 0xFFFFu;
    nvec = (msg & 0x07FFu) + 1u;
    if (nvec == 0 || nvec > 32)
        return E82574_ERR_INVAL;
    w1 = c->host.cfg_read32(c->host.ctx, ptr + 4u);
    bir = w1 & 0x7u;
    offset = w1 & ~0x7u;
    c->msi_cap = ptr;
    c->msi_vectors = (uint16_t)nvec;
    c->msi_table_bir = bir;
    c->msi_table_offset = offset;
    c->msi_addr = addr;
    c->msi_data = data;
    err = msix_apply(c);
    if (err != E82574_OK)
        return err;
    c->msix_enabled = true;
    return E82574_OK;
}

int e82574_disable_msix(struct e82574 *c)
{
    uint32_t w0;
    uint32_t msg;

    if (c == NULL)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    if (!c->msix_enabled || c->msi_cap == 0)
        return E82574_OK;
    msix_set_word(c, 0, 3, 1);
    if (c->host.cfg_read32 != NULL && c->host.cfg_write32 != NULL) {
        w0 = c->host.cfg_read32(c->host.ctx, c->msi_cap);
        if (w0 == E82574_GONE_VALUE) {
            c->gone = true;
            return E82574_ERR_NODEV;
        }
        msg = (w0 >> 16) & 0xFFFFu;
        msg &= ~0x8000u;
        c->host.cfg_write32(c->host.ctx, c->msi_cap, (w0 & 0xFFFFu) | ((msg & 0xFFFFu) << 16));
    }
    c->msix_enabled = false;
    return E82574_OK;
}

bool e82574_msix_enabled(const struct e82574 *c)
{
    return c != NULL && c->msix_enabled;
}

uint16_t e82574_msix_vectors(const struct e82574 *c)
{
    return c != NULL ? c->msi_vectors : 0;
}

uint32_t e82574_msix_table_offset(const struct e82574 *c)
{
    return c != NULL ? c->msi_table_offset : 0;
}

uint32_t e82574_msix_table_bir(const struct e82574 *c)
{
    return c != NULL ? c->msi_table_bir : 0;
}

int e82574_set_moderation(struct e82574 *c, uint16_t itr_256ns, uint16_t rdtr_1024ns)
{
    int err;

    if (c == NULL)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    c->itr = itr_256ns;
    c->rdtr = rdtr_1024ns;
    err = reg_wr(c, E82574_REG_ITR, (uint32_t)itr_256ns);
    if (err != E82574_OK)
        return err;
    return reg_wr(c, E82574_REG_RDTR, (uint32_t)rdtr_1024ns);
}

static uint32_t irq_mask_value(const struct e82574 *c)
{
    if (c->msix_enabled)
        return E82574_IRQ_MASK | E82574_ICR_MSIX_MASK;
    return E82574_IRQ_MASK;
}

int e82574_irq_enable(struct e82574 *c, bool enable)
{
    int err;

    if (c == NULL)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    c->irq_mask = enable;
    if (c->started) {
        if (enable) {
            err = reg_wr(c, E82574_REG_IMS, irq_mask_value(c));
            if (err != E82574_OK)
                return err;
            return reg_wr(c, E82574_REG_IMC, 0);
        }
        err = reg_wr(c, E82574_REG_IMC, 0xFFFFFFFFu);
        if (err != E82574_OK)
            return err;
    }
    return E82574_OK;
}

int e82574_start(struct e82574 *c, const struct e82574_config *cfg)
{
    int err;

    if (c == NULL || cfg == NULL)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    if (!cfg_valid(cfg))
        return E82574_ERR_INVAL;
    c->cfg = *cfg;
    c->promisc = false;
    c->allmulti = false;
    err = hw_reset(c);
    if (err != E82574_OK)
        return err;
    return program_rings(c);
}

int e82574_stop(struct e82574 *c)
{
    int err;

    if (c == NULL)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    err = reg_wr(c, E82574_REG_IMC, 0xFFFFFFFFu);
    if (err != E82574_OK)
        return err;
    err = reg_wr(c, E82574_REG_RCTL, 0);
    if (err != E82574_OK)
        return err;
    err = reg_wr(c, E82574_REG_TCTL, 0);
    if (err != E82574_OK)
        return err;
    c->stats.tx_dropped += c->tx_in_use;
    c->stats.tx_errors += c->tx_in_use;
    c->tx_in_use = 0;
    c->tx_pending = false;
    c->rx_busy = false;
    c->rx_held = 0;
    c->started = false;
    return E82574_OK;
}

int e82574_recover(struct e82574 *c)
{
    int err;

    if (c == NULL)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    if (!cfg_valid(&c->cfg))
        return E82574_ERR_INVAL;
    err = hw_reset(c);
    if (err != E82574_OK)
        return err;
    err = program_rings(c);
    if (err != E82574_OK) {
        c->started = false;
        return err;
    }
    c->stats.resets++;
    return E82574_OK;
}

int e82574_reset(struct e82574 *c)
{
    bool was_started;
    int err;

    if (c == NULL)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    was_started = c->started;
    err = hw_reset(c);
    if (err != E82574_OK)
        return err;
    if (was_started) {
        if (!cfg_valid(&c->cfg))
            return E82574_ERR_INVAL;
        err = program_rings(c);
        if (err != E82574_OK) {
            c->started = false;
            return err;
        }
    }
    c->stats.resets++;
    return E82574_OK;
}

uint32_t e82574_interrupt(struct e82574 *c)
{
    uint32_t icr;
    uint32_t ev = 0;
    int err;

    if (c == NULL)
        return 0;
    if (c->gone)
        return E82574_EV_GONE;
    err = reg_rd(c, E82574_REG_ICR, &icr);
    if (err == E82574_ERR_NODEV)
        return E82574_EV_GONE;
    if (err != E82574_OK || icr == 0)
        return 0;
    /* Reading ICR clears it; writing the old value back could clear an
       interrupt that arrived after the read. */
    if ((icr & (E82574_ICR_TXDW | E82574_ICR_TXQE | E82574_ICR_TXQ0 | E82574_ICR_TXQ1)) != 0)
        ev |= E82574_EV_TX;
    if ((icr & (E82574_ICR_RXT0 | E82574_ICR_RXQ0 | E82574_ICR_RXQ1)) != 0)
        ev |= E82574_EV_RX;
    if ((icr & E82574_ICR_MSIX_OTHER) != 0 && (icr & ~E82574_ICR_MSIX_MASK) == 0)
        ev |= E82574_EV_ERROR;
    if ((icr & E82574_ICR_RXO) != 0) {
        c->stats.rx_overflows++;
        ev |= E82574_EV_ERROR;
    }
    if ((icr & (E82574_ICR_RXSEQ | E82574_ICR_RXDMT0)) != 0)
        ev |= E82574_EV_ERROR;
    if ((icr & E82574_ICR_LSC) != 0) {
        if (refresh_link(c) == E82574_ERR_NODEV)
            return E82574_EV_GONE | E82574_EV_ERROR;
        ev |= E82574_EV_LINK;
    }
    if (c->gone)
        return E82574_EV_GONE;
    return ev;
}

int e82574_tx_space(const struct e82574 *c, uint32_t *free_descs)
{
    uint32_t cap;

    if (c == NULL || free_descs == NULL)
        return E82574_ERR_INVAL;
    if (c->gone) {
        *free_descs = 0;
        return E82574_ERR_NODEV;
    }
    if (!c->started || c->cfg.tx_descs < E82574_RING_DESCS_MIN) {
        *free_descs = 0;
        return E82574_OK;
    }
    cap = (uint32_t)c->cfg.tx_descs - 1u;
    if (c->tx_in_use >= cap)
        *free_descs = 0;
    else
        *free_descs = cap - c->tx_in_use;
    return E82574_OK;
}

static bool tx_desc_is_context(uint32_t lower)
{
    return (lower & ((uint32_t)E82574_TXD_CMD_DEXT << 24)) != 0 &&
           (lower & 0x00F00000u) == E82574_TXD_DTYP_C;
}

int e82574_tx_submit(struct e82574 *c, const struct e82574_tx_pkt *pkt, uint32_t *first_desc)
{
    uint32_t total = 0;
    uint32_t need;
    uint32_t free_desc;
    uint32_t tail;
    uint32_t cmd_base;
    uint32_t i;
    uint32_t l4_cse;
    bool ctx;
    int err;

    if (c == NULL || pkt == NULL || pkt->segs == NULL)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    if (!c->started)
        return E82574_ERR_INVAL;
    if (pkt->nsegs == 0 || pkt->nsegs > E82574_TX_SEGS_MAX)
        return E82574_ERR_INVAL;
    for (i = 0; i < pkt->nsegs; i++) {
        const struct e82574_tx_seg *s = &pkt->segs[i];

        if (s->len == 0 || s->len > E82574_SEG_MAX)
            return E82574_ERR_INVAL;
        if (s->paddr == 0 || s->paddr > UINT64_MAX - (uint64_t)s->len)
            return E82574_ERR_INVAL;
        if (s->len > E82574_FRAME_MAX || total > E82574_FRAME_MAX - s->len)
            return E82574_ERR_INVAL;
        total += s->len;
    }
    if (total < E82574_FRAME_MIN || total > E82574_FRAME_MAX)
        return E82574_ERR_INVAL;
    if ((pkt->flags & ~(E82574_TX_F_IPV4_CSUM | E82574_TX_F_L4_CSUM | E82574_TX_F_L4_TCP |
                        E82574_TX_F_VLAN)) != 0)
        return E82574_ERR_INVAL;
    if ((pkt->flags & E82574_TX_F_VLAN) != 0 && pkt->vlan > 4095u)
        return E82574_ERR_INVAL;
    if ((pkt->flags & E82574_TX_F_IPV4_CSUM) != 0) {
        if ((uint32_t)pkt->ip_cso + 2u > (uint32_t)pkt->ip_cse ||
            (uint32_t)pkt->ip_css > (uint32_t)pkt->ip_cso || (uint32_t)pkt->ip_cse > total)
            return E82574_ERR_INVAL;
    }
    if ((pkt->flags & E82574_TX_F_L4_CSUM) != 0) {
        l4_cse = pkt->l4_cse == 0 ? total : (uint32_t)pkt->l4_cse;
        if (l4_cse > total || (uint32_t)pkt->l4_cso + 2u > l4_cse ||
            (uint32_t)pkt->l4_css > (uint32_t)pkt->l4_cso)
            return E82574_ERR_INVAL;
    }
    ctx = (pkt->flags & (E82574_TX_F_IPV4_CSUM | E82574_TX_F_L4_CSUM)) != 0;
    need = pkt->nsegs + (ctx ? 1u : 0u);
    err = e82574_tx_space(c, &free_desc);
    if (err != E82574_OK)
        return err;
    if (need > free_desc)
        return E82574_ERR_NOSPC;

    tail = c->tx_tail;
    if (first_desc != NULL)
        *first_desc = tail;
    if (ctx) {
        uint8_t *d = tx_desc_ptr(c, tail);
        uint32_t ip_info = 0;
        uint32_t tcp_info = 0;
        uint32_t cmd_len = ((uint32_t)E82574_TXD_CMD_DEXT << 24) | (E82574_TXD_DTYP_C << 20);

        if ((pkt->flags & E82574_TX_F_IPV4_CSUM) != 0)
            ip_info = (uint32_t)pkt->ip_css | ((uint32_t)pkt->ip_cso << 8) |
                      ((uint32_t)pkt->ip_cse << 16);
        if ((pkt->flags & E82574_TX_F_L4_CSUM) != 0) {
            l4_cse = pkt->l4_cse == 0 ? total : (uint32_t)pkt->l4_cse;
            tcp_info = (uint32_t)pkt->l4_css | ((uint32_t)pkt->l4_cso << 8) | (l4_cse << 16);
        }
        put_le32(d + 0, ip_info);
        put_le32(d + 4, tcp_info);
        put_le32(d + 8, cmd_len);
        put_le32(d + 12, 0);
        tail = (tail + 1u) & ((uint32_t)c->cfg.tx_descs - 1u);
    }
    cmd_base = ctx ? E82574_TXD_CMD_DEXT : 0u;
    for (i = 0; i < pkt->nsegs; i++) {
        const struct e82574_tx_seg *s = &pkt->segs[i];
        uint8_t *d = tx_desc_ptr(c, tail);
        uint32_t cmd = cmd_base;
        uint32_t lower;
        uint32_t upper = 0;
        bool last = i + 1u == pkt->nsegs;

        if (last) {
            cmd |= E82574_TXD_CMD_EOP | E82574_TXD_CMD_IFCS | E82574_TXD_CMD_RS;
            if ((pkt->flags & E82574_TX_F_VLAN) != 0) {
                cmd |= E82574_TXD_CMD_VLE;
                upper = (uint32_t)pkt->vlan << 16;
            }
        }
        lower = (s->len & 0xFFFFu) | (cmd << 24);
        if (ctx)
            lower |= E82574_TXD_DTYP_D;
        put_le64(d, s->paddr);
        put_le32(d + 8, lower);
        put_le32(d + 12, upper);
        tail = (tail + 1u) & ((uint32_t)c->cfg.tx_descs - 1u);
    }
    dma_wmb(c);
    c->tx_tail = tail;
    c->tx_in_use += need;
    c->tx_pending = true;
    c->tx_since_ms = host_now(c);
    c->stats.tx_packets++;
    c->stats.tx_bytes += total;
    err = reg_wr(c, E82574_REG_TDT, tail);
    if (err != E82574_OK)
        return err;
    return E82574_OK;
}

int e82574_tx_clean(struct e82574 *c, uint32_t *descs_reclaimed)
{
    uint32_t total = 0;
    uint32_t mask;
    uint32_t idx;
    int err;

    if (c == NULL || descs_reclaimed == NULL)
        return E82574_ERR_INVAL;
    *descs_reclaimed = 0;
    if (c->gone)
        return E82574_ERR_NODEV;
    if (!c->started)
        return E82574_OK;
    mask = (uint32_t)c->cfg.tx_descs - 1u;
    idx = c->tx_clean;
    for (;;) {
        uint32_t scanned;
        uint32_t frame_descs = 0;
        bool found_eop = false;
        bool completed = false;
        uint32_t cur = idx;

        if (c->tx_in_use == 0)
            break;
        for (scanned = 0; scanned < c->tx_in_use && scanned < (uint32_t)c->cfg.tx_descs;
             scanned++) {
            const uint8_t *d = tx_desc_ptr(c, cur);
            uint32_t lower = get_le32(d + 8);
            uint32_t upper;
            bool is_ctx = tx_desc_is_context(lower);

            frame_descs++;
            if (!is_ctx) {
                uint8_t cmd = (uint8_t)((lower >> 24) & 0xFFu);

                if ((cmd & E82574_TXD_CMD_EOP) != 0) {
                    dma_rmb(c);
                    upper = get_le32(d + 12);
                    found_eop = true;
                    completed = (upper & E82574_TXD_STAT_DD) != 0;
                    break;
                }
            }
            cur = (cur + 1u) & mask;
        }
        if (!found_eop || !completed)
            break;
        idx = (cur + 1u) & mask;
        c->tx_clean = idx;
        c->tx_in_use -= frame_descs;
        total += frame_descs;
    }
    if (c->tx_in_use == 0)
        c->tx_pending = false;
    *descs_reclaimed = total;
    err = E82574_OK;
    return err;
}

int e82574_rx_pop(struct e82574 *c, struct e82574_rx *rx)
{
    uint32_t mask;
    uint32_t attempts;
    uint32_t max;

    if (c == NULL || rx == NULL)
        return E82574_ERR_INVAL;
    if (c->gone)
        return E82574_ERR_NODEV;
    if (!c->started)
        return E82574_ERR_AGAIN;
    if (c->rx_busy)
        return E82574_ERR_BUSY;
    mask = (uint32_t)c->cfg.rx_descs - 1u;
    max = (uint32_t)c->cfg.rx_descs;
    for (attempts = 0; attempts < max; attempts++) {
        uint8_t *d;
        uint32_t idx;
        uint32_t len;
        uint32_t status;
        uint32_t errors;
        uint32_t special;
        bool bad;

        idx = c->rx_clean & mask;
        d = rx_desc_ptr(c, idx);
        status = d[12];
        if ((status & E82574_RXD_STAT_DD) == 0)
            return E82574_ERR_AGAIN;
        dma_rmb(c);
        errors = d[13];
        len = get_le16(d + 8);
        special = get_le16(d + 14);
        bad = errors != 0 || (status & E82574_RXD_STAT_EOP) == 0 || len < E82574_FRAME_MIN ||
              len > E82574_FRAME_MAX || len > c->cfg.rx_buf_size || len > c->cfg.rx_bufs[idx].len;
        if (bad) {
            if (errors != 0)
                c->stats.rx_errors++;
            else
                c->stats.rx_length_errors++;
            c->stats.rx_dropped++;
            rx_desc_arm(c, idx);
            dma_wmb(c);
            c->rx_clean = (c->rx_clean + 1u) & mask;
            if (reg_wr(c, E82574_REG_RDT, idx) != E82574_OK)
                return E82574_ERR_NODEV;
            continue;
        }
        rx->data = c->cfg.rx_bufs[idx].vaddr;
        rx->len = len;
        rx->checksum = get_le16(d + 10);
        rx->vlan = (uint16_t)(special & 0xFFFFu);
        rx->vlan_tagged = (status & E82574_RXD_STAT_VP) != 0;
        rx->status = (uint8_t)status;
        rx->errors = (uint8_t)errors;
        rx->index = (uint16_t)idx;
        c->rx_held = idx;
        c->rx_busy = true;
        c->stats.rx_packets++;
        c->stats.rx_bytes += len;
        return E82574_OK;
    }
    return E82574_ERR_AGAIN;
}

int e82574_rx_release(struct e82574 *c, const struct e82574_rx *rx)
{
    uint32_t mask;
    uint32_t idx;

    if (c == NULL || rx == NULL)
        return E82574_ERR_INVAL;
    if (c->gone) {
        c->rx_busy = false;
        return E82574_ERR_NODEV;
    }
    if (!c->rx_busy || rx->index != (uint16_t)c->rx_held)
        return E82574_ERR_INVAL;
    mask = (uint32_t)c->cfg.rx_descs - 1u;
    idx = (uint32_t)rx->index & mask;
    rx_desc_arm(c, idx);
    dma_wmb(c);
    c->rx_clean = (idx + 1u) & mask;
    c->rx_busy = false;
    c->rx_held = 0;
    if (reg_wr(c, E82574_REG_RDT, idx) != E82574_OK)
        return E82574_ERR_NODEV;
    return E82574_OK;
}

uint32_t e82574_watchdog(struct e82574 *c)
{
    uint32_t now;

    if (c == NULL)
        return E82574_EV_ERROR;
    if (c->gone)
        return E82574_EV_GONE;
    if (!c->started)
        return 0;
    now = host_now(c);
    if (c->tx_in_use == 0) {
        c->tx_pending = false;
        return 0;
    }
    if (!c->tx_pending) {
        c->tx_pending = true;
        c->tx_since_ms = now;
        return 0;
    }
    if ((int32_t)(now - c->tx_since_ms) < (int32_t)c->tx_timeout_ms)
        return 0;
    c->stats.tx_hangs++;
    if (e82574_recover(c) != E82574_OK)
        return E82574_EV_GONE | E82574_EV_ERROR;
    return E82574_EV_HANG;
}

const struct e82574_stats *e82574_stats(const struct e82574 *c)
{
    return c != NULL ? &c->stats : NULL;
}
