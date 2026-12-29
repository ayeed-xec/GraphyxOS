/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef E82574_H
#define E82574_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Intel 82574L Gigabit Ethernet controller, hardware core (ADR-380).
 *
 * This file knows the card only: registers, descriptor rings, MSI-X, filters,
 * offloads and the state machine that recovers from a hang or a removed device.
 * It does not know the kernel. The driver passes the host callbacks below; the
 * host suite passes a model of the card.
 *
 * All lengths, descriptor indices, status bits and addresses coming from the
 * card or from a caller are checked before use.
 */

#define E82574_VENDOR_ID 0x8086u
#define E82574_DEVICE_ID 0x10D3u

/* Result codes match the BSD errno numbers so the kext can map them directly. */
enum {
    E82574_OK = 0,
    E82574_ERR_IO = -5,
    E82574_ERR_AGAIN = -11,
    E82574_ERR_BUSY = -16,
    E82574_ERR_NODEV = -19,
    E82574_ERR_INVAL = -22,
    E82574_ERR_NOSPC = -28,
    E82574_ERR_NOSYS = -38,
    E82574_ERR_TIMEOUT = -110,
};

/* Register offsets in BAR0 (Intel 82574L datasheet, register summary). */
#define E82574_REG_CTRL 0x00000u
#define E82574_REG_STATUS 0x00008u
#define E82574_REG_EERD 0x00014u
#define E82574_REG_CTRL_EXT 0x00018u
#define E82574_REG_ICR 0x000C0u
#define E82574_REG_ITR 0x000C4u
#define E82574_REG_ICS 0x000C8u
#define E82574_REG_IMS 0x000D0u
#define E82574_REG_IMC 0x000D8u
#define E82574_REG_IVAR 0x000E4u
#define E82574_REG_RCTL 0x00100u
#define E82574_REG_TCTL 0x00400u
#define E82574_REG_TIPG 0x00410u
#define E82574_REG_RDBAL 0x02800u
#define E82574_REG_RDBAH 0x02804u
#define E82574_REG_RDLEN 0x02808u
#define E82574_REG_RDH 0x02810u
#define E82574_REG_RDT 0x02818u
#define E82574_REG_RDTR 0x02820u
#define E82574_REG_TDBAL 0x03800u
#define E82574_REG_TDBAH 0x03804u
#define E82574_REG_TDLEN 0x03808u
#define E82574_REG_TDH 0x03810u
#define E82574_REG_TDT 0x03818u
#define E82574_REG_MTA 0x05200u
#define E82574_REG_RAL 0x05400u
#define E82574_REG_RAH 0x05404u
#define E82574_REG_VFTA 0x05600u

/* CTRL */
#define E82574_CTRL_FD 0x00000001u
#define E82574_CTRL_SLU 0x00000040u
#define E82574_CTRL_FRCSPD 0x00000800u /* speed is forced, not negotiated */
#define E82574_CTRL_FRCDPX 0x00001000u /* duplex is forced, not negotiated */
#define E82574_CTRL_RST 0x04000000u
#define E82574_CTRL_VME 0x40000000u

/* STATUS */
#define E82574_STATUS_FD 0x00000001u
#define E82574_STATUS_LU 0x00000002u
#define E82574_STATUS_SPEED_MASK 0x000000C0u
#define E82574_STATUS_SPEED_SHIFT 6

/* EERD */
#define E82574_EERD_START 0x00000001u
#define E82574_EERD_DONE 0x00000002u
#define E82574_EERD_ADDR_SHIFT 2
#define E82574_EERD_DATA_SHIFT 16

/* ICR and interrupt masks */
#define E82574_ICR_TXDW 0x00000001u
#define E82574_ICR_TXQE 0x00000002u
#define E82574_ICR_LSC 0x00000004u
#define E82574_ICR_RXSEQ 0x00000008u
#define E82574_ICR_RXDMT0 0x00000010u
#define E82574_ICR_RXO 0x00000040u
#define E82574_ICR_RXT0 0x00000080u
#define E82574_ICR_RXQ0 0x00100000u
#define E82574_ICR_RXQ1 0x00200000u
#define E82574_ICR_TXQ0 0x00400000u
#define E82574_ICR_TXQ1 0x00800000u
#define E82574_ICR_MSIX_OTHER 0x01000000u
#define E82574_ICR_MSIX_MASK 0x01F00000u
#define E82574_ICR_OTHER 0x80000000u
#define E82574_IRQ_MASK                                                                            \
    (E82574_ICR_TXDW | E82574_ICR_TXQE | E82574_ICR_LSC | E82574_ICR_RXSEQ | E82574_ICR_RXDMT0 |   \
     E82574_ICR_RXO | E82574_ICR_RXT0)

/* RCTL */
#define E82574_RCTL_EN 0x00000002u
#define E82574_RCTL_SBP 0x00000004u
#define E82574_RCTL_UPE 0x00000008u
#define E82574_RCTL_MPE 0x00000010u
#define E82574_RCTL_LPE 0x00000020u
#define E82574_RCTL_BAM 0x00008000u
#define E82574_RCTL_BSIZE_MASK 0x00030000u
#define E82574_RCTL_BSIZE_2048 0x00000000u
#define E82574_RCTL_VFE 0x00040000u
#define E82574_RCTL_SECRC 0x04000000u
#define E82574_RCTL_MO_MASK 0x00003000u /* RCTL.MO[1:0], bits 13:12 */
#define E82574_RCTL_MO_SHIFT 12

/* TCTL */
#define E82574_TCTL_EN 0x00000002u
#define E82574_TCTL_PSP 0x00000008u
#define E82574_TCTL_CT_SHIFT 4
#define E82574_TCTL_COLD_SHIFT 12

/* Receive descriptor status and error bits. */
#define E82574_RXD_STAT_DD 0x01u
#define E82574_RXD_STAT_EOP 0x02u
#define E82574_RXD_STAT_IXSM 0x04u
#define E82574_RXD_STAT_VP 0x08u
#define E82574_RXD_STAT_UDPCS 0x10u
#define E82574_RXD_STAT_TCPCS 0x20u
#define E82574_RXD_STAT_IPCS 0x40u
#define E82574_RXD_STAT_PIF 0x80u

#define E82574_RXD_ERR_CE 0x01u
#define E82574_RXD_ERR_SE 0x02u
#define E82574_RXD_ERR_SEQ 0x04u
#define E82574_RXD_ERR_CXE 0x10u
#define E82574_RXD_ERR_TCPE 0x20u
#define E82574_RXD_ERR_IPE 0x40u
#define E82574_RXD_ERR_RXE 0x80u
/* The frame itself is damaged. A wrong checksum in it (TCPE, IPE) is not that: the
   stack checks it, and a capture has to see it. */
#define E82574_RXD_ERR_FRAME                                                                       \
    (E82574_RXD_ERR_CE | E82574_RXD_ERR_SE | E82574_RXD_ERR_SEQ | E82574_RXD_ERR_CXE |             \
     E82574_RXD_ERR_RXE)

/* Transmit descriptor command bits and descriptor types. */
#define E82574_TXD_CMD_EOP 0x01u
#define E82574_TXD_CMD_IFCS 0x02u
#define E82574_TXD_CMD_IC 0x04u
#define E82574_TXD_CMD_RS 0x08u
#define E82574_TXD_CMD_RPS 0x10u
#define E82574_TXD_CMD_DEXT 0x20u
#define E82574_TXD_CMD_VLE 0x40u
#define E82574_TXD_CMD_IDE 0x80u
#define E82574_TXD_STAT_DD 0x01u
#define E82574_TXD_POPTS_IXSM 0x00000100u /* insert the IPv4 checksum */
#define E82574_TXD_POPTS_TXSM 0x00000200u /* insert the TCP or UDP checksum */
#define E82574_TXD_TUCMD_TCP 0x01000000u
#define E82574_TXD_TUCMD_IPV4 0x02000000u
#define E82574_TXD_DTYP_D 0x00100000u
#define E82574_TXD_DTYP_C 0x00000000u

/* Framing limits. Buffers are 2048 bytes (RCTL.BSIZE = 00). */
#define E82574_RX_BUF_SIZE 2048u
#define E82574_FRAME_MIN 14u
#define E82574_FRAME_MAX 1522u
#define E82574_SEG_MAX 65535u
#define E82574_TX_SEGS_MAX 16u
#define E82574_RING_DESCS_MIN 8u
#define E82574_RING_DESCS_MAX 4096u

/* Transmit packet flags for e82574_tx_pkt.flags. */
#define E82574_TX_F_IPV4_CSUM 0x01u
#define E82574_TX_F_L4_CSUM 0x02u
#define E82574_TX_F_L4_TCP 0x04u
#define E82574_TX_F_VLAN 0x08u

/* Interrupt event bits returned by e82574_interrupt and e82574_watchdog. */
#define E82574_EV_RX 0x0001u
#define E82574_EV_TX 0x0002u
#define E82574_EV_LINK 0x0004u
#define E82574_EV_ERROR 0x0008u
#define E82574_EV_HANG 0x0010u
#define E82574_EV_GONE 0x0020u

/*
 * Host interface. Every callback not marked optional is required. Offsets are
 * byte offsets in BAR0.
 */
struct e82574_host {
    void *ctx;
    uint32_t (*read32)(void *ctx, uint32_t offset);
    void (*write32)(void *ctx, uint32_t offset, uint32_t value);
    uint32_t (*now_ms)(void *ctx);
    void (*delay_ms)(void *ctx, uint32_t ms); /* optional */
    void (*dma_wmb)(void *ctx);               /* optional */
    void (*dma_rmb)(void *ctx);               /* optional */
};

struct e82574_buf {
    void *vaddr;
    uint64_t paddr;
    uint32_t len;
};

struct e82574_ring_mem {
    void *vaddr;
    uint64_t paddr;
    size_t bytes;
};

struct e82574_config {
    struct e82574_ring_mem rx_ring;
    struct e82574_ring_mem tx_ring;
    uint16_t rx_descs;
    uint16_t tx_descs;
    uint32_t rx_buf_size;             /* E82574_RX_BUF_SIZE */
    const struct e82574_buf *rx_bufs; /* rx_descs entries */
    uint8_t mac[6];                   /* all zero: use the MAC from EEPROM/RAL */
};

struct e82574_link {
    bool up;
    bool full_duplex;
    uint16_t speed_mbps;
};

struct e82574_tx_seg {
    uint64_t paddr;
    uint32_t len;
};

struct e82574_tx_pkt {
    const struct e82574_tx_seg *segs;
    uint32_t nsegs;
    uint32_t flags;
    uint16_t vlan; /* 0..4095 when E82574_TX_F_VLAN is set */
    /* Checksum context, used when E82574_TX_F_IPV4_CSUM / L4_CSUM is set. */
    uint8_t ip_css;
    uint8_t ip_cso;
    uint16_t ip_cse; /* the first byte after the header */
    uint8_t l4_css;
    uint8_t l4_cso;
    uint16_t l4_cse; /* the first byte after the data, 0 for the end of the frame */
};

struct e82574_rx {
    const void *data; /* rx_bufs[index].vaddr, valid until rx_release */
    uint32_t len;
    uint16_t checksum;
    uint16_t vlan;
    uint16_t index;
    uint8_t status;
    uint8_t errors;
    bool vlan_tagged;
};

struct e82574_stats {
    uint64_t rx_packets;
    uint64_t rx_bytes;
    uint64_t rx_dropped;
    uint64_t rx_errors;
    uint64_t rx_length_errors;
    uint64_t rx_overflows;
    uint64_t tx_packets;
    uint64_t tx_bytes;
    uint64_t tx_errors;
    uint64_t tx_dropped;
    uint64_t tx_hangs;
    uint64_t resets;
    uint64_t link_changes;
};

struct e82574 {
    struct e82574_host host;
    struct e82574_config cfg;
    uint8_t mac[6];
    uint32_t mta[128];
    uint32_t vfta[128];
    uint8_t mc_offset; /* RCTL.MO: 12-bit slice of the destination address */
    uint32_t rx_clean; /* next descriptor to inspect */
    uint32_t rx_held;  /* descriptor of the frame not yet released */
    uint32_t tx_clean;
    uint32_t tx_tail;
    uint32_t tx_in_use;
    uint32_t tx_timeout_ms;
    uint32_t tx_since_ms;
    uint32_t last_link; /* bit0 up, bit1 full, bits 8.. speed */
    uint16_t itr;
    uint16_t rdtr;
    bool started;
    bool gone;
    bool failed;
    bool rx_busy;
    bool tx_pending;
    bool promisc;
    bool allmulti;
    bool vlan_enabled;
    bool msix;        /* causes go to message vector 0 (IVAR) */
    bool irq_enabled; /* causes may interrupt */
    struct e82574_stats stats;
};

int e82574_init(struct e82574 *c, const struct e82574_host *host);
void e82574_fini(struct e82574 *c);
int e82574_reset(struct e82574 *c);
/* Bring the link up without the rings: a link change is reported, and nothing is
   received or sent. e82574_start and e82574_stop come on top of it. */
int e82574_link_start(struct e82574 *c);
int e82574_start(struct e82574 *c, const struct e82574_config *cfg);
int e82574_stop(struct e82574 *c);
int e82574_recover(struct e82574 *c);
bool e82574_gone(const struct e82574 *c);
void e82574_read_mac(const struct e82574 *c, uint8_t mac[6]);
int e82574_set_mac(struct e82574 *c, const uint8_t mac[6]);
int e82574_link_read(struct e82574 *c, struct e82574_link *out);
int e82574_set_promiscuous(struct e82574 *c, bool promisc);
int e82574_set_all_multicast(struct e82574 *c, bool allmulti);
int e82574_set_multicast(struct e82574 *c, const uint8_t (*macs)[6], size_t count);
int e82574_set_multicast_offset(struct e82574 *c, uint8_t mo);
int e82574_set_vlan(struct e82574 *c, bool enable, const uint16_t *vids, size_t nvids);
/* Whether the host gave the card an MSI-X vector. The capability and the vector table
   are the host's PCI code's; the core routes every cause to vector 0. */
int e82574_set_msix(struct e82574 *c, bool msix);
int e82574_set_moderation(struct e82574 *c, uint16_t itr_256ns, uint16_t rdtr_1024ns);
int e82574_irq_enable(struct e82574 *c, bool enable);
uint32_t e82574_interrupt(struct e82574 *c);
int e82574_tx_submit(struct e82574 *c, const struct e82574_tx_pkt *pkt, uint32_t *first_desc);
int e82574_tx_clean(struct e82574 *c, uint32_t *descs_reclaimed);
int e82574_tx_space(const struct e82574 *c, uint32_t *free_descs);
int e82574_rx_pop(struct e82574 *c, struct e82574_rx *rx);
int e82574_rx_release(struct e82574 *c, const struct e82574_rx *rx);
uint32_t e82574_watchdog(struct e82574 *c);
const struct e82574_stats *e82574_stats(const struct e82574 *c);

#endif
