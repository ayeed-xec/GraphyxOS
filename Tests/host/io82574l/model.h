/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef E82574_MODEL_H
#define E82574_MODEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "e82574.h"

#define MODEL_MAX_MAP 4096
#define MODEL_EEPROM_WORDS 64
#define MODEL_MAX_PKTS 128
#define MODEL_MAX_RXQ 64
#define MODEL_MAX_HELD 64
#define MODEL_MAX_FRAME 1600

struct model_map {
    uint64_t paddr;
    void *vaddr;
    size_t len;
    bool used;
};

struct model_tx_pkt {
    uint8_t data[MODEL_MAX_FRAME];
    uint32_t len;
    uint16_t vlan;
    bool vlan_valid;
    bool csum_ctx;
    uint32_t options; /* POPTS of the first data descriptor */
    uint32_t ip_info;
    uint32_t tcp_info;
    uint32_t context_count;
};

struct model_rx_item {
    uint8_t data[MODEL_MAX_FRAME];
    uint32_t actual;
    uint32_t claimed;
    uint8_t status;
    uint8_t errors;
    uint16_t special;
    bool hold_dd;
};

struct model_held_rx {
    uint8_t *desc;
    uint32_t slot;
};

struct model_held_tx {
    uint8_t *desc;
    uint32_t slot;
};

struct e82574_model {
    uint32_t regs[0x20000 / 4];
    uint16_t eeprom[MODEL_EEPROM_WORDS];
    uint32_t pending_icr;
    uint32_t posted_icr; /* a write on its way: PCI delivers it before the next read */
    uint32_t ims;
    uint32_t eerd;
    struct model_map maps[MODEL_MAX_MAP];
    uint32_t rx_hw;
    uint32_t tx_hw;
    bool removed;
    bool tx_hang;
    bool tx_hold_next;
    bool link_up;
    bool link_full;
    uint8_t link_speed_code;
    uint32_t irq_count;
    uint32_t tx_bad;
    uint32_t rx_bad;
    struct model_tx_pkt tx[MODEL_MAX_PKTS];
    uint32_t tx_count;
    uint8_t tx_cur[MODEL_MAX_FRAME];
    uint32_t tx_cur_len;
    uint16_t tx_cur_vlan;
    bool tx_cur_vlan_valid;
    bool tx_cur_ctx;
    uint32_t tx_cur_options;
    uint32_t tx_cur_ip;
    uint32_t tx_cur_tcp;
    uint32_t tx_cur_ctx_count;
    struct model_rx_item rxq[MODEL_MAX_RXQ];
    uint32_t rxq_head;
    uint32_t rxq_tail;
    struct model_held_rx held_rx[MODEL_MAX_HELD];
    uint32_t held_rx_n;
    struct model_held_tx held_tx[MODEL_MAX_HELD];
    uint32_t held_tx_n;
    uint32_t now_ms;
};

struct e82574_model *model_create(void);
void model_destroy(struct e82574_model *m);
void model_host(struct e82574_model *m, struct e82574_host *h);
int model_map(struct e82574_model *m, uint64_t paddr, void *vaddr, size_t len);
void model_set_removed(struct e82574_model *m, bool removed);
void model_set_eeprom_mac(struct e82574_model *m, const uint8_t mac[6], bool valid);
void model_set_eeprom_word(struct e82574_model *m, uint32_t word, uint16_t value);
void model_set_link(struct e82574_model *m, bool up, bool full, uint8_t speed_code);
void model_set_tx_hang(struct e82574_model *m, bool hang);
void model_hold_next_tx(struct e82574_model *m, bool hold);
int model_complete_held_tx(struct e82574_model *m, uint32_t index);
int model_rx_inject(struct e82574_model *m, const uint8_t *data, size_t len, uint16_t special,
                    uint8_t status_flags);
int model_rx_inject_raw(struct e82574_model *m, const uint8_t *data, uint32_t actual,
                        uint32_t claimed, uint8_t status, uint8_t errors, uint16_t special,
                        bool hold_dd);
void model_rx_pump(struct e82574_model *m);
void model_advance_ms(struct e82574_model *m, uint32_t ms);
void model_raise_interrupt(struct e82574_model *m, uint32_t icr);
int model_rx_present(struct e82574_model *m, uint32_t slot);
uint32_t model_reg(const struct e82574_model *m, uint32_t off);
uint32_t model_tx_count(const struct e82574_model *m);
const struct model_tx_pkt *model_tx_pkt(const struct e82574_model *m, uint32_t i);
uint32_t model_irq_count(const struct e82574_model *m);
uint32_t model_tx_bad(const struct e82574_model *m);
uint32_t model_rx_bad(const struct e82574_model *m);

#endif
