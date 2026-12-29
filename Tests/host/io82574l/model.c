/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "model.h"

#include <stdlib.h>
#include <string.h>

#define M_REG_CTRL 0x00000u
#define M_REG_STATUS 0x00008u
#define M_REG_EERD 0x00014u
#define M_REG_ICR 0x000C0u
#define M_REG_ICS 0x000C8u
#define M_REG_IMS 0x000D0u
#define M_REG_IMC 0x000D8u
#define M_REG_RCTL 0x00100u
#define M_REG_RDBAL 0x02800u
#define M_REG_RDBAH 0x02804u
#define M_REG_RDLEN 0x02808u
#define M_REG_RDH 0x02810u
#define M_REG_RDT 0x02818u
#define M_REG_TDBAL 0x03800u
#define M_REG_TDBAH 0x03804u
#define M_REG_TDLEN 0x03808u
#define M_REG_TDH 0x03810u
#define M_REG_TDT 0x03818u

static uint32_t m_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t m_get64(const uint8_t *p)
{
    return (uint64_t)m_get32(p) | ((uint64_t)m_get32(p + 4) << 32);
}

static void m_put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void m_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void *model_lookup(struct e82574_model *m, uint64_t paddr, size_t *avail)
{
    size_t i;

    for (i = 0; i < MODEL_MAX_MAP; i++) {
        const struct model_map *e = &m->maps[i];

        if (!e->used)
            continue;
        if (paddr >= e->paddr && paddr - e->paddr < (uint64_t)e->len) {
            size_t off = (size_t)(paddr - e->paddr);
            if (avail != NULL)
                *avail = e->len - off;
            return (uint8_t *)e->vaddr + off;
        }
    }
    return NULL;
}

int model_map(struct e82574_model *m, uint64_t paddr, void *vaddr, size_t len)
{
    size_t i;

    if (m == NULL || vaddr == NULL || len == 0)
        return -1;
    for (i = 0; i < MODEL_MAX_MAP; i++) {
        if (!m->maps[i].used) {
            m->maps[i].used = true;
            m->maps[i].paddr = paddr;
            m->maps[i].vaddr = vaddr;
            m->maps[i].len = len;
            return 0;
        }
    }
    return -1;
}

static void model_raise_irq(struct e82574_model *m)
{
    if ((m->pending_icr & m->ims) == 0)
        return;
    if (m->msix_enabled && (m->msix[0][3] & 1u) == 0) {
        m->irq_count++;
        m->irq_vector = 0;
    }
}

static void model_do_reset(struct e82574_model *m)
{
    uint32_t ral = m->regs[0x05400u / 4u];
    uint32_t rah = m->regs[0x05404u / 4u];

    memset(m->regs, 0, sizeof(m->regs));
    /* RAL/RAH hold the station address loaded from the EEPROM; a reset
     * does not erase them. */
    m->regs[0x05400u / 4u] = ral;
    m->regs[0x05404u / 4u] = rah;
    memset(m->msix, 0, sizeof(m->msix));
    m->pending_icr = 0;
    m->ims = 0;
    m->eerd = 0;
    m->rx_hw = 0;
    m->tx_hw = 0;
    m->rxq_head = 0;
    m->rxq_tail = 0;
    m->held_rx_n = 0;
    m->held_tx_n = 0;
    m->tx_cur_len = 0;
    m->tx_cur_ctx = false;
    m->tx_cur_vlan_valid = false;
    m->tx_cur_ctx_count = 0;
    m->tx_cur_ip = 0;
    m->tx_cur_tcp = 0;
    m->msix_enabled = false;
}

static uint32_t model_cfg_read(void *ctx, uint32_t offset)
{
    struct e82574_model *m = (struct e82574_model *)ctx;
    uint32_t msg;

    offset &= ~3u;
    if (offset == 0x34u)
        return 0x40u;
    if (offset == 0x40u) {
        msg = 4u | (m->msix_enabled ? 0x8000u : 0u);
        return 0x11u | (msg << 16);
    }
    if (offset == 0x44u)
        return 0x5000u;
    if (offset < sizeof(m->cfg_cap))
        return m->cfg_cap[offset / 4u];
    return 0;
}

static void model_cfg_write(void *ctx, uint32_t offset, uint32_t value)
{
    struct e82574_model *m = (struct e82574_model *)ctx;
    uint32_t msg;

    offset &= ~3u;
    if (offset == 0x40u) {
        msg = (value >> 16) & 0xFFFFu;
        m->msix_enabled = (msg & 0x8000u) != 0;
    }
    if (offset < sizeof(m->cfg_cap))
        m->cfg_cap[offset / 4u] = value;
}

static uint32_t model_msix_read(void *ctx, uint32_t entry, uint32_t word)
{
    struct e82574_model *m = (struct e82574_model *)ctx;

    if (entry >= 32 || word >= 4)
        return 0xFFFFFFFFu;
    return m->msix[entry][word];
}

static void model_msix_write(void *ctx, uint32_t entry, uint32_t word, uint32_t value)
{
    struct e82574_model *m = (struct e82574_model *)ctx;

    if (entry < 32 && word < 4)
        m->msix[entry][word] = value;
}

static uint32_t model_read32(void *ctx, uint32_t off)
{
    struct e82574_model *m = (struct e82574_model *)ctx;
    uint32_t st;

    if (m->removed)
        return 0xFFFFFFFFu;
    if ((off & 3u) != 0 || off >= 0x20000u)
        return 0xFFFFFFFFu;
    if (off == M_REG_STATUS) {
        st = (m->link_full ? 1u : 0u) | (m->link_up ? 2u : 0u) |
             (((uint32_t)m->link_speed_code & 3u) << 6);
        return st;
    }
    if (off == M_REG_CTRL)
        return m->regs[off / 4u] & ~0x04000000u;
    if (off == M_REG_ICR) {
        uint32_t v = m->pending_icr;
        m->pending_icr = 0; /* reading ICR clears it (82574 datasheet, ICR) */
        return v;
    }
    if (off == M_REG_IMS)
        return m->ims;
    if (off == M_REG_EERD)
        return m->eerd;
    if (off == M_REG_RDH)
        return m->rx_hw;
    if (off == M_REG_TDH)
        return m->tx_hw;
    return m->regs[off / 4u];
}

static void model_tx_kick(struct e82574_model *m);
void model_rx_pump(struct e82574_model *m);

static void model_write32(void *ctx, uint32_t off, uint32_t val)
{
    struct e82574_model *m = (struct e82574_model *)ctx;

    if (m->removed)
        return;
    if ((off & 3u) != 0 || off >= 0x20000u)
        return;
    if (off == M_REG_CTRL && (val & 0x04000000u) != 0) {
        model_do_reset(m);
        return;
    }
    if (off == M_REG_EERD) {
        if ((val & 1u) != 0) {
            uint32_t word = (val >> 2) & 63u;
            m->eerd = ((uint32_t)m->eeprom[word] << 16) | 2u;
        }
        return;
    }
    if (off == M_REG_ICR) {
        m->pending_icr &= ~val;
        return;
    }
    if (off == M_REG_ICS) {
        m->pending_icr |= val;
        model_raise_irq(m);
        return;
    }
    if (off == M_REG_IMS) {
        m->ims |= val;
        return;
    }
    if (off == M_REG_IMC) {
        m->ims &= ~val;
        return;
    }
    m->regs[off / 4u] = val;
    if (off == M_REG_TDT)
        model_tx_kick(m);
    else if (off == M_REG_RDT)
        model_rx_pump(m);
}

static uint64_t model_dma_address(void *ctx, const void *ptr, size_t len)
{
    struct e82574_model *m = (struct e82574_model *)ctx;
    size_t i;

    for (i = 0; i < MODEL_MAX_MAP; i++) {
        const struct model_map *e = &m->maps[i];
        const uint8_t *p = (const uint8_t *)ptr;

        if (!e->used)
            continue;
        if (p >= (const uint8_t *)e->vaddr && p < (const uint8_t *)e->vaddr + e->len) {
            size_t off = (size_t)(p - (const uint8_t *)e->vaddr);
            if (len > e->len - off)
                return 0;
            return e->paddr + (uint64_t)off;
        }
    }
    return 0;
}

static uint32_t model_now_ms(void *ctx)
{
    struct e82574_model *m = (struct e82574_model *)ctx;

    return m->now_ms;
}

void model_advance_ms(struct e82574_model *m, uint32_t ms)
{
    m->now_ms += ms;
}

static void model_delay_ms(void *ctx, uint32_t ms)
{
    (void)ctx;
    (void)ms;
}

void model_host(struct e82574_model *m, struct e82574_host *h)
{
    memset(h, 0, sizeof(*h));
    h->ctx = m;
    h->read32 = model_read32;
    h->write32 = model_write32;
    h->cfg_read32 = model_cfg_read;
    h->cfg_write32 = model_cfg_write;
    h->msix_read32 = model_msix_read;
    h->msix_write32 = model_msix_write;
    h->dma_address = model_dma_address;
    h->now_ms = model_now_ms;
    h->delay_ms = model_delay_ms;
}

struct e82574_model *model_create(void)
{
    struct e82574_model *m = calloc(1, sizeof(*m));
    uint8_t mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};

    if (m == NULL)
        return NULL;
    model_set_eeprom_mac(m, mac, true);
    m->link_up = true;
    m->link_full = true;
    m->link_speed_code = 2;
    return m;
}

void model_destroy(struct e82574_model *m)
{
    free(m);
}

void model_set_removed(struct e82574_model *m, bool removed)
{
    m->removed = removed;
}

void model_set_eeprom_mac(struct e82574_model *m, const uint8_t mac[6], bool valid)
{
    m->eeprom[0] = (uint16_t)((uint16_t)mac[0] | ((uint16_t)mac[1] << 8));
    m->eeprom[1] = (uint16_t)((uint16_t)mac[2] | ((uint16_t)mac[3] << 8));
    m->eeprom[2] = (uint16_t)((uint16_t)mac[4] | ((uint16_t)mac[5] << 8));
    m->eeprom[3] = (uint16_t)(valid ? 0x5A00u : 0x0000u);
    m->regs[M_REG_CTRL / 4u] = 0x00000040u;
    if (valid) {
        m->regs[0x05400u / 4u] = (uint32_t)mac[0] | ((uint32_t)mac[1] << 8) |
                                 ((uint32_t)mac[2] << 16) | ((uint32_t)mac[3] << 24);
        m->regs[0x05404u / 4u] = (uint32_t)mac[4] | ((uint32_t)mac[5] << 8) | 0x80000000u;
    }
}

void model_set_eeprom_word(struct e82574_model *m, uint32_t word, uint16_t value)
{
    if (word < MODEL_EEPROM_WORDS)
        m->eeprom[word] = value;
}

void model_set_link(struct e82574_model *m, bool up, bool full, uint8_t speed_code)
{
    bool changed = m->link_up != up || m->link_full != full || m->link_speed_code != speed_code;

    m->link_up = up;
    m->link_full = full;
    m->link_speed_code = speed_code;
    if (changed) {
        m->pending_icr |= 0x00000004u;
        model_raise_irq(m);
    }
}

void model_set_tx_hang(struct e82574_model *m, bool hang)
{
    m->tx_hang = hang;
}

void model_hold_next_tx(struct e82574_model *m, bool hold)
{
    m->tx_hold_next = hold;
}

int model_complete_held_tx(struct e82574_model *m, uint32_t index)
{
    uint32_t upper;

    if (index >= m->held_tx_n)
        return -1;
    upper = m_get32(m->held_tx[index].desc + 12);
    m_put32(m->held_tx[index].desc + 12, upper | 1u);
    m->pending_icr |= 0x00000001u;
    model_raise_irq(m);
    return 0;
}

static bool tx_is_context(uint32_t lower)
{
    return (lower & 0x20000000u) != 0 && (lower & 0x00F00000u) == 0;
}

static void model_tx_kick(struct e82574_model *m)
{
    uint32_t tlen = m->regs[M_REG_TDLEN / 4u];
    uint64_t base =
        (uint64_t)m->regs[M_REG_TDBAL / 4u] | ((uint64_t)m->regs[M_REG_TDBAH / 4u] << 32);
    uint32_t ndesc;
    uint32_t mask;
    uint32_t processed = 0;

    if (tlen == 0 || (tlen % 16u) != 0)
        return;
    ndesc = tlen / 16u;
    if (ndesc < 8 || ndesc > 4096 || (ndesc & (ndesc - 1u)) != 0)
        return;
    mask = ndesc - 1u;
    while ((m->tx_hw & mask) != (m->regs[M_REG_TDT / 4u] & mask) && processed < ndesc) {
        struct model_tx_pkt *pkt = NULL;
        uint8_t *d;
        uint32_t lower;
        uint32_t upper;
        uint32_t cmd;
        uint32_t len;
        uint64_t buf_paddr;
        uint8_t *src;
        size_t avail = 0;

        if (m->tx_hang)
            break;
        d = model_lookup(m, base + (uint64_t)(m->tx_hw & mask) * 16u, NULL);
        processed++;
        if (d == NULL) {
            m->tx_bad++;
            break;
        }
        lower = m_get32(d + 8);
        upper = m_get32(d + 12);
        if (tx_is_context(lower)) {
            m->tx_cur_ip = m_get32(d + 0);
            m->tx_cur_tcp = m_get32(d + 4);
            m->tx_cur_ctx = true;
            m->tx_cur_ctx_count++;
            m->tx_hw = (m->tx_hw + 1u) & mask;
            continue;
        }
        cmd = (lower >> 24) & 0xFFu;
        len = lower & 0xFFFFu;
        buf_paddr = m_get64(d);
        src = model_lookup(m, buf_paddr, &avail);
        if (src == NULL || len == 0 || len > avail) {
            m->tx_bad++;
        }
        else {
            uint32_t room = MODEL_MAX_FRAME - m->tx_cur_len;

            if (len <= room && len <= 1500u) {
                memcpy(m->tx_cur + m->tx_cur_len, src, len);
                m->tx_cur_len += len;
            }
            else {
                m->tx_bad++;
            }
        }
        if ((cmd & 0x40u) != 0) {
            m->tx_cur_vlan = (uint16_t)((upper >> 16) & 0xFFFFu);
            m->tx_cur_vlan_valid = true;
        }
        if ((cmd & 0x01u) != 0) {
            if (m->tx_count < MODEL_MAX_PKTS) {
                pkt = &m->tx[m->tx_count++];
                memset(pkt, 0, sizeof(*pkt));
                memcpy(pkt->data, m->tx_cur, m->tx_cur_len);
                pkt->len = m->tx_cur_len;
                pkt->vlan = m->tx_cur_vlan;
                pkt->vlan_valid = m->tx_cur_vlan_valid;
                pkt->csum_ctx = m->tx_cur_ctx;
                pkt->ip_info = m->tx_cur_ip;
                pkt->tcp_info = m->tx_cur_tcp;
                pkt->context_count = m->tx_cur_ctx_count;
            }
            else {
                m->tx_bad++;
            }
            m->tx_cur_len = 0;
            m->tx_cur_vlan_valid = false;
            m->tx_cur_ctx = false;
            m->tx_cur_ctx_count = 0;
            m->tx_cur_ip = 0;
            m->tx_cur_tcp = 0;
        }
        if ((cmd & 0x08u) != 0) {
            if (m->tx_hold_next) {
                if (m->held_tx_n < MODEL_MAX_HELD) {
                    m->held_tx[m->held_tx_n].desc = d;
                    m->held_tx[m->held_tx_n].slot = m->tx_hw & mask;
                    m->held_tx_n++;
                }
                m->tx_hold_next = false;
            }
            else {
                m_put32(d + 12, upper | 1u);
                m->pending_icr |= 0x00000001u;
                model_raise_irq(m);
            }
        }
        m->tx_hw = (m->tx_hw + 1u) & mask;
    }
}

static uint32_t model_rx_slot(const struct e82574_model *m, uint32_t slot)
{
    uint32_t i;

    for (i = 0; i < m->held_rx_n; i++) {
        if (m->held_rx[i].slot == slot)
            return i;
    }
    return UINT32_MAX;
}

int model_rx_present(struct e82574_model *m, uint32_t slot)
{
    uint32_t i = model_rx_slot(m, slot);

    if (i == UINT32_MAX)
        return -1;
    m->held_rx[i].desc[12] |= 0x01u;
    m->pending_icr |= 0x00000080u;
    model_raise_irq(m);
    return 0;
}

void model_raise_interrupt(struct e82574_model *m, uint32_t icr)
{
    m->pending_icr |= icr;
    model_raise_irq(m);
}

void model_rx_pump(struct e82574_model *m)
{
    uint32_t rlen;
    uint64_t base;
    uint32_t ndesc;
    uint32_t mask;
    uint32_t rdt;

    if (m->removed || (m->regs[M_REG_RCTL / 4u] & 2u) == 0)
        return;
    rlen = m->regs[M_REG_RDLEN / 4u];
    if (rlen == 0 || (rlen % 16u) != 0)
        return;
    ndesc = rlen / 16u;
    if (ndesc < 8 || ndesc > 4096 || (ndesc & (ndesc - 1u)) != 0)
        return;
    mask = ndesc - 1u;
    base = (uint64_t)m->regs[M_REG_RDBAL / 4u] | ((uint64_t)m->regs[M_REG_RDBAH / 4u] << 32);
    rdt = m->regs[M_REG_RDT / 4u] & mask;
    while (m->rxq_head < m->rxq_tail) {
        struct model_rx_item *item;
        uint8_t *d;
        uint8_t *buf;
        uint64_t buf_paddr;
        size_t avail = 0;
        uint32_t status;

        if ((m->rx_hw & mask) == rdt)
            break;
        d = model_lookup(m, base + (uint64_t)(m->rx_hw & mask) * 16u, NULL);
        if (d == NULL) {
            m->rx_bad++;
            break;
        }
        item = &m->rxq[m->rxq_head % MODEL_MAX_RXQ];
        buf_paddr = m_get64(d);
        buf = model_lookup(m, buf_paddr, &avail);
        if (buf != NULL && avail > 0) {
            uint32_t cp = item->actual;

            if ((size_t)cp > avail) {
                cp = (uint32_t)avail;
                m->rx_bad++;
            }
            if (cp > 0)
                memcpy(buf, item->data, cp);
        }
        else {
            m->rx_bad++;
        }
        status = item->status;
        if (!item->hold_dd)
            status |= 0x01u;
        m_put16(d + 8, (uint16_t)(item->claimed & 0xFFFFu));
        m_put16(d + 10, 0);
        d[12] = (uint8_t)status;
        d[13] = item->errors;
        m_put16(d + 14, item->special);
        if (item->hold_dd) {
            if (m->held_rx_n < MODEL_MAX_HELD) {
                m->held_rx[m->held_rx_n].desc = d;
                m->held_rx[m->held_rx_n].slot = m->rx_hw & mask;
                m->held_rx_n++;
            }
        }
        else {
            m->pending_icr |= 0x00000080u;
            model_raise_irq(m);
        }
        m->rx_hw = (m->rx_hw + 1u) & mask;
        m->regs[M_REG_RDH / 4u] = m->rx_hw;
        m->rxq_head++;
    }
}

static int model_rx_enqueue(struct e82574_model *m, const uint8_t *data, uint32_t actual,
                            uint32_t claimed, uint8_t status, uint8_t errors, uint16_t special,
                            bool hold_dd)
{
    struct model_rx_item *item;

    if (m == NULL)
        return -1;
    if (m->rxq_tail - m->rxq_head >= MODEL_MAX_RXQ)
        return -1;
    item = &m->rxq[m->rxq_tail % MODEL_MAX_RXQ];
    memset(item, 0, sizeof(*item));
    if (actual > MODEL_MAX_FRAME)
        actual = MODEL_MAX_FRAME;
    if (actual > 0 && data != NULL)
        memcpy(item->data, data, actual);
    item->actual = actual;
    item->claimed = claimed;
    item->status = status;
    item->errors = errors;
    item->special = special;
    item->hold_dd = hold_dd;
    m->rxq_tail++;
    return 0;
}

int model_rx_inject(struct e82574_model *m, const uint8_t *data, size_t len, uint16_t special,
                    uint8_t status_flags)
{
    if (len > MODEL_MAX_FRAME)
        return -1;
    return model_rx_enqueue(m, data, (uint32_t)len, (uint32_t)len, (uint8_t)(status_flags | 0x02u),
                            0, special, false);
}

int model_rx_inject_raw(struct e82574_model *m, const uint8_t *data, uint32_t actual,
                        uint32_t claimed, uint8_t status, uint8_t errors, uint16_t special,
                        bool hold_dd)
{
    return model_rx_enqueue(m, data, actual, claimed, status, errors, special, hold_dd);
}

uint32_t model_reg(const struct e82574_model *m, uint32_t off)
{
    if (off >= 0x20000u)
        return 0;
    if (off == M_REG_IMS)
        return m->ims;
    if (off == M_REG_ICR)
        return m->pending_icr;
    if (off == M_REG_RDH)
        return m->rx_hw;
    if (off == M_REG_TDH)
        return m->tx_hw;
    return m->regs[off / 4u];
}

uint32_t model_tx_count(const struct e82574_model *m)
{
    return m->tx_count;
}

const struct model_tx_pkt *model_tx_pkt(const struct e82574_model *m, uint32_t i)
{
    if (i >= m->tx_count)
        return NULL;
    return &m->tx[i];
}

uint32_t model_irq_count(const struct e82574_model *m)
{
    return m->irq_count;
}

uint32_t model_tx_bad(const struct e82574_model *m)
{
    return m->tx_bad;
}

uint32_t model_rx_bad(const struct e82574_model *m)
{
    return m->rx_bad;
}
