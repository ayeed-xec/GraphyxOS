/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
#ifndef XHCI_H
#define XHCI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The xHCI side of the driver: registers, rings, contexts, commands and
 * transfers, from the eXtensible Host Controller Interface specification,
 * revision 1.2. It knows nothing of IOKit, so Tests/host/xhci runs it against
 * a model of a controller that lies. Everything the controller writes (an
 * event, a register, a context) is input: it is checked before it is used as
 * an index, a pointer or a length. Isochronous endpoints and streams are not
 * here.
 */

#define XHCI_PAGE 4096u
#define XHCI_SEGMENT_TRBS 256u /* a page; the last one of a producer's segment is its link */
#define XHCI_MAX_SEGMENTS 4u
#define XHCI_MAX_TDS 32u   /* transfers one endpoint has under way */
#define XHCI_ENDPOINTS 32u /* device context indices 1..31 */
#define XHCI_MAX_TRB_BYTES 65536u
#define XHCI_MAX_TRANSFER 0xffffffu /* what an event can count */

/* Capability registers (5.3). */
#define XHCI_CAPLENGTH 0x00
#define XHCI_HCSPARAMS1 0x04
#define XHCI_HCSPARAMS2 0x08
#define XHCI_HCCPARAMS1 0x10
#define XHCI_DBOFF 0x14
#define XHCI_RTSOFF 0x18
#define XHCI_HCC_AC64 (1u << 0)
#define XHCI_HCC_CSZ (1u << 2)

/* Operational registers, from CAPLENGTH (5.4). */
#define XHCI_USBCMD 0x00
#define XHCI_USBSTS 0x04
#define XHCI_PAGESIZE 0x08
#define XHCI_CRCR 0x18
#define XHCI_DCBAAP 0x30
#define XHCI_CONFIG 0x38
#define XHCI_PORTSC(port) (0x400u + 0x10u * ((port) - 1u))
#define XHCI_CMD_RUN (1u << 0)
#define XHCI_CMD_RESET (1u << 1)
#define XHCI_CMD_INTE (1u << 2)
#define XHCI_STS_HALTED (1u << 0)
#define XHCI_STS_HSE (1u << 2)
#define XHCI_STS_EINT (1u << 3)
#define XHCI_STS_PCD (1u << 4)
#define XHCI_STS_CNR (1u << 11)
#define XHCI_STS_HCE (1u << 12)
#define XHCI_CRCR_RCS (1u << 0)
#define XHCI_CRCR_ABORT (1u << 2)
#define XHCI_CRCR_RUNNING (1u << 3)

/* PORTSC (5.4.8). A write gives back 1 to a bit only where that is meant. */
#define XHCI_PORT_CONNECTED (1u << 0)
#define XHCI_PORT_ENABLED (1u << 1) /* written as 1 it disables the port */
#define XHCI_PORT_OVERCURRENT (1u << 3)
#define XHCI_PORT_RESET (1u << 4)
#define XHCI_PORT_LINK(v) (((v) >> 5) & 0xfu)
#define XHCI_PORT_POWER (1u << 9)
#define XHCI_PORT_SPEED(v) (((v) >> 10) & 0xfu)
#define XHCI_PORT_CHANGES (0x7fu << 17)
#define XHCI_PORT_CONNECT_CHANGE (1u << 17)
#define XHCI_PORT_ENABLE_CHANGE (1u << 18)
#define XHCI_PORT_WARM_RESET_CHANGE (1u << 19)
#define XHCI_PORT_OVERCURRENT_CHANGE (1u << 20)
#define XHCI_PORT_RESET_CHANGE (1u << 21)
#define XHCI_PORT_LINK_CHANGE (1u << 22)
#define XHCI_PORT_CONFIG_CHANGE (1u << 23)
#define XHCI_PORT_KEEP ((1u << 9) | (3u << 14) | (7u << 25)) /* power, indicator, wake */
#define XHCI_PORT_WARM_RESET (1u << 31)

/* Runtime registers, from RTSOFF; interrupter 0 (5.5). */
#define XHCI_IMAN 0x20
#define XHCI_IMOD 0x24
#define XHCI_ERSTSZ 0x28
#define XHCI_ERSTBA 0x30
#define XHCI_ERDP 0x38
#define XHCI_IMAN_PENDING (1u << 0)
#define XHCI_IMAN_ENABLE (1u << 1)
#define XHCI_ERDP_BUSY (1u << 3)

/* The first word of a slot context (6.2.2). */
#define XHCI_SLOT_MTT (1u << 25)
#define XHCI_SLOT_HUB (1u << 26)

/* Port speeds of the default protocol speed IDs (7.2.2.1.1). */
enum { XHCI_SPEED_FULL = 1, XHCI_SPEED_LOW = 2, XHCI_SPEED_HIGH = 3, XHCI_SPEED_SUPER = 4 };

struct xhci_trb {
    uint32_t parameter_lo;
    uint32_t parameter_hi;
    uint32_t status;
    uint32_t control;
};
_Static_assert(sizeof(struct xhci_trb) == 16, "a transfer request block");

#define XHCI_TRB_CYCLE (1u << 0)
#define XHCI_TRB_TOGGLE (1u << 1) /* of a link */
#define XHCI_TRB_ENT (1u << 1)    /* evaluate the next block with this one */
#define XHCI_TRB_ISP (1u << 2)
#define XHCI_TRB_EVENT_DATA (1u << 2) /* of a transfer event */
#define XHCI_TRB_CHAIN (1u << 4)
#define XHCI_TRB_IOC (1u << 5)
#define XHCI_TRB_IDT (1u << 6)
#define XHCI_TRB_LENGTH 0x1ffffu /* of a status word */
#define XHCI_TRB_BSR (1u << 9)
#define XHCI_TRB_DECONFIGURE (1u << 9)
#define XHCI_TRB_IN (1u << 16)
#define XHCI_TRB_TYPE(t) ((uint32_t)(t) << 10)
#define XHCI_TRB_TYPE_OF(control) (((control) >> 10) & 0x3fu)
#define XHCI_TRB_SLOT(control) (((control) >> 24) & 0xffu)
#define XHCI_TRB_ENDPOINT(control) (((control) >> 16) & 0x1fu)
#define XHCI_EVENT_CODE(status) (((status) >> 24) & 0xffu)
#define XHCI_EVENT_LENGTH(status) ((status) & 0xffffffu)

enum {
    XHCI_TRB_NORMAL = 1,
    XHCI_TRB_SETUP = 2,
    XHCI_TRB_DATA = 3,
    XHCI_TRB_STATUS = 4,
    XHCI_TRB_LINK = 6,
    XHCI_TRB_EVENT_DATA_TRB = 7,
    XHCI_TRB_ENABLE_SLOT = 9,
    XHCI_TRB_DISABLE_SLOT = 10,
    XHCI_TRB_ADDRESS_DEVICE = 11,
    XHCI_TRB_CONFIGURE_ENDPOINT = 12,
    XHCI_TRB_EVALUATE_CONTEXT = 13,
    XHCI_TRB_RESET_ENDPOINT = 14,
    XHCI_TRB_STOP_ENDPOINT = 15,
    XHCI_TRB_SET_DEQUEUE = 16,
    XHCI_TRB_RESET_DEVICE = 17,
    XHCI_TRB_NOOP_COMMAND = 23,
    XHCI_TRB_TRANSFER_EVENT = 32,
    XHCI_TRB_COMMAND_EVENT = 33,
    XHCI_TRB_PORT_EVENT = 34,
    XHCI_TRB_CONTROLLER_EVENT = 37,
    XHCI_TRB_WRAP_EVENT = 39,
};

/* Completion codes (6.4.5). */
enum {
    XHCI_CC_SUCCESS = 1,
    XHCI_CC_DATA_BUFFER = 2,
    XHCI_CC_BABBLE = 3,
    XHCI_CC_TRANSACTION = 4,
    XHCI_CC_TRB = 5,
    XHCI_CC_STALL = 6,
    XHCI_CC_RESOURCE = 7,
    XHCI_CC_BANDWIDTH = 8,
    XHCI_CC_SLOT_NOT_ENABLED = 11,
    XHCI_CC_ENDPOINT_NOT_ENABLED = 12,
    XHCI_CC_SHORT_PACKET = 13,
    XHCI_CC_CONTEXT_STATE = 19,
    XHCI_CC_EVENT_RING_FULL = 21,
    XHCI_CC_COMMAND_RING_STOPPED = 24,
    XHCI_CC_COMMAND_ABORTED = 25,
    XHCI_CC_STOPPED = 26,
    XHCI_CC_STOPPED_LENGTH_INVALID = 27,
    XHCI_CC_STOPPED_SHORT_PACKET = 28,
    XHCI_CC_SPLIT_TRANSACTION = 36,
};

/* Endpoint types of an endpoint context (6.2.3). */
enum {
    XHCI_EP_BULK_OUT = 2,
    XHCI_EP_INTERRUPT_OUT = 3,
    XHCI_EP_CONTROL = 4,
    XHCI_EP_BULK_IN = 6,
    XHCI_EP_INTERRUPT_IN = 7,
};

/* How a transfer ended, for its owner. */
enum xhci_result {
    XHCI_DONE,    /* all of it, or less where the device sent less */
    XHCI_STALLED, /* the endpoint is halted until xhci_endpoint_reset */
    XHCI_BABBLED, /* halted too: the device sent more than it may */
    XHCI_FAILED,  /* halted too: three transactions in error */
    XHCI_ABORTED, /* taken back by xhci_endpoint_abort or with its slot */
    XHCI_LOST,    /* the controller failed or is gone */
};

/* How the core reaches the machine. Every call is made with the caller's lock held. */
struct xhci_host {
    void *context;
    uint32_t (*read32)(void *context, uint32_t offset);
    void (*write32)(void *context, uint32_t offset, uint32_t value);
    /*
     * Lets up to `ms` pass while a command is under way. The kernel sleeps on
     * its gate here and the interrupt calls xhci_poll meanwhile.
     */
    void (*wait_ms)(void *context, uint32_t ms);
    /*
     * Lets the controller read and write memory, or not. Once this returned for
     * `false`, nothing the controller does may reach memory any more.
     */
    void (*reach_memory)(void *context, bool on);
    /* A page of zeroes the controller can reach at `*bus`, or NULL. */
    void *(*page_alloc)(void *context, uint64_t *bus);
    void (*page_free)(void *context, void *page, uint64_t bus);
    /* Memory of the driver's own, zeroed, or NULL. */
    void *(*alloc)(void *context, size_t size);
    void (*free)(void *context, void *memory, size_t size);
    /*
     * A transfer ended: `done` bytes of its data moved. Called from xhci_poll
     * and from the calls that end transfers. It may start transfers. A call
     * that needs a command is refused from here while another command waits,
     * and so is one for an endpoint or a slot that is being taken away;
     * xhci_stop is not for here.
     */
    void (*transfer_done)(void *context, void *cookie, enum xhci_result result, uint32_t done);
    /* A root hub port has a change bit set. Called from xhci_poll. */
    void (*port_changed)(void *context, uint32_t port);
};

struct xhci_segment {
    struct xhci_trb *trbs;
    uint64_t bus;
};

/* A transfer descriptor under way: the blocks it has in its ring. */
struct xhci_td {
    void *cookie;
    uint64_t serial;   /* what its event data block carries */
    uint32_t number;   /* the how manieth of its ring */
    uint32_t first;    /* position of its first block */
    uint32_t blocks;   /* how many, links between them not counted */
    uint32_t length;   /* bytes of data asked for */
    uint32_t short_by; /* what a short data stage left, until the status stage */
    uint8_t cycle;     /* the cycle its first block was written with */
    bool control;      /* setup, data and status stages, and no event data block */
};

/*
 * A ring the driver fills and the controller empties: the command ring and
 * every endpoint's transfer ring. A position counts blocks over all segments,
 * links included.
 */
struct xhci_ring {
    struct xhci_segment segment[XHCI_MAX_SEGMENTS];
    uint32_t segments;
    uint32_t enqueue;
    uint32_t used;  /* blocks of transfers under way */
    uint32_t taken; /* transfers there ever were */
    uint8_t cycle;
    struct xhci_td td[XHCI_MAX_TDS];
    uint32_t td_head;
    uint32_t td_count;
};

enum xhci_endpoint_state {
    XHCI_ENDPOINT_NONE,
    XHCI_ENDPOINT_RUNNING,
    XHCI_ENDPOINT_HALTED,   /* after a stall, a babble or an error */
    XHCI_ENDPOINT_STOPPING, /* a call below is at work; new transfers begin after it */
    XHCI_ENDPOINT_CLOSING,  /* it goes, and takes no transfer */
};

/* What an endpoint context is made from. */
struct xhci_endpoint_info {
    uint8_t type;     /* XHCI_EP_... */
    uint8_t interval; /* the context's exponent: 125 us * 2^interval */
    uint8_t max_burst;
    uint16_t max_packet;
};

struct xhci_endpoint {
    struct xhci_ring ring;
    enum xhci_endpoint_state state;
    uint32_t max_packet;
    struct xhci_endpoint_info info;
};

struct xhci_slot {
    void *device_context; /* the controller's; only read */
    uint64_t device_bus;
    void *input_context;
    uint64_t input_bus;
    struct xhci_endpoint *endpoint[XHCI_ENDPOINTS];
    uint32_t context[3]; /* what we told the controller of the slot; its copy is not trusted */
    bool enabled;
    bool closing; /* xhci_slot_disable is at work */
};

/* Ports of one protocol, from the supported protocol capabilities (7.2). */
struct xhci_protocol {
    uint8_t major; /* 2 or 3 */
    uint8_t first; /* port numbers from 1 */
    uint8_t count;
};

struct xhci_controller {
    struct xhci_host host;
    uint32_t mmio_size;
    uint32_t op; /* offsets of the register blocks */
    uint32_t runtime;
    uint32_t doorbell;
    uint32_t extended;
    uint32_t max_slots;
    uint32_t max_ports;
    uint32_t context_size; /* 32 or 64 */
    uint32_t scratchpads;
    bool wide; /* 64-bit addresses */
    bool running;
    bool failed;

    uint64_t *dcbaa;
    uint64_t dcbaa_bus;
    uint64_t *scratchpad_array;
    uint64_t scratchpad_array_bus;
    struct xhci_segment *scratchpad; /* the pages, for giving them back */

    struct xhci_ring command;
    bool command_done;
    uint32_t command_code;
    uint32_t command_slot;

    struct xhci_trb *events; /* the controller writes these */
    uint64_t events_bus;
    uint64_t *event_table;
    uint64_t event_table_bus;
    uint32_t event_dequeue;
    uint8_t event_cycle;

    struct xhci_slot *slots; /* max_slots + 1; slot 0 is never used */
    uint64_t serial;
    uint64_t strays; /* events that fitted nothing and were left alone */
    struct xhci_protocol protocol[8];
    uint32_t protocols;
};

/* Where a device hangs, for its slot context. */
struct xhci_device_info {
    uint32_t route; /* the route string through hubs (USB 3 8.9) */
    uint8_t root_port;
    uint8_t speed;       /* XHCI_SPEED_... */
    uint8_t hub_slot;    /* for a low or full speed device behind a high speed hub: */
    uint8_t hub_port;    /*   the hub's slot and the port on it, else 0 */
    uint16_t max_packet; /* of endpoint 0 */
};

/* A piece of a transfer's data as the controller sees it. */
struct xhci_range {
    uint64_t bus;
    uint32_t length;
};

/*
 * Reads what the controller is. False for one this driver cannot run, or one
 * whose registers do not fit in `mmio_size` bytes.
 */
bool xhci_init(struct xhci_controller *c, const struct xhci_host *host, uint32_t mmio_size);
/* Takes the controller from the firmware, resets it, gives it its tables and runs it. */
bool xhci_start(struct xhci_controller *c);
/*
 * Halts the controller and gives back everything: every transfer under way
 * ends as XHCI_LOST first. Safe after a failed xhci_start, and twice.
 */
void xhci_stop(struct xhci_controller *c);
/* True once the controller has failed, hangs or is gone; only xhci_stop helps then. */
bool xhci_failed(const struct xhci_controller *c);

/* Works off the events there are. The interrupt calls this, and so does a waiting command. */
void xhci_poll(struct xhci_controller *c);

/* Root hub ports, numbered from 1. A port that is not there reads as 0. */
uint32_t xhci_port_status(struct xhci_controller *c, uint32_t port);
/* Gives back the change bits named in `changes` and nothing else. */
void xhci_port_acknowledge(struct xhci_controller *c, uint32_t port, uint32_t changes);
/* A warm reset is for a SuperSpeed port whose link does not come up (USB 3 7.4.2). */
void xhci_port_reset(struct xhci_controller *c, uint32_t port, bool warm);
void xhci_port_disable(struct xhci_controller *c, uint32_t port);
void xhci_port_power(struct xhci_controller *c, uint32_t port, bool on);
/* 2 or 3 for the protocol of a port, 0 for a port no protocol names. */
uint32_t xhci_port_protocol(const struct xhci_controller *c, uint32_t port);

/*
 * Devices. Each call is a command and waits for its answer. They return the
 * completion code (XHCI_CC_SUCCESS is 1), or -1 where nothing was sent or no
 * answer came.
 */
int xhci_slot_enable(struct xhci_controller *c, uint32_t *slot);
/* Gives the device its address and opens endpoint 0. */
int xhci_slot_address(struct xhci_controller *c, uint32_t slot,
                      const struct xhci_device_info *info);
/* Endpoint 0 of a full speed device may turn out to have another packet size. */
int xhci_slot_set_max_packet(struct xhci_controller *c, uint32_t slot, uint16_t max_packet);
/*
 * Says that the device is a hub with that many ports, before anything behind it gets
 * a slot. Think time and translators are those of a high speed hub (USB 2 11.23.2.1).
 */
int xhci_slot_set_hub(struct xhci_controller *c, uint32_t slot, uint8_t ports, uint8_t think_time,
                      bool several_translators);
/* Opens an endpoint: `index` is its device context index, 2 to 31. */
int xhci_endpoint_open(struct xhci_controller *c, uint32_t slot, uint32_t index,
                       const struct xhci_endpoint_info *info);
int xhci_endpoint_close(struct xhci_controller *c, uint32_t slot, uint32_t index);
/*
 * Ends every transfer the endpoint had when this was called as XHCI_ABORTED and leaves
 * it running. When the controller does not confirm that it let go of them, it has
 * failed (xhci_failed), and they end with xhci_stop.
 */
int xhci_endpoint_abort(struct xhci_controller *c, uint32_t slot, uint32_t index);
/* The same, for after the device was told ClearFeature(ENDPOINT_HALT): packets count from DATA0. */
int xhci_endpoint_clear(struct xhci_controller *c, uint32_t slot, uint32_t index);
/* True after a stall or an error, until the endpoint is reset or cleared. */
bool xhci_endpoint_halted(struct xhci_controller *c, uint32_t slot, uint32_t index);
/*
 * Ends the oldest transfer of the endpoint as XHCI_ABORTED, when it is the one with
 * that cookie; the ones behind it go on.
 */
int xhci_endpoint_expire(struct xhci_controller *c, uint32_t slot, uint32_t index, void *cookie);
/* Takes a halted endpoint back into use; its other transfers stay queued. */
int xhci_endpoint_reset(struct xhci_controller *c, uint32_t slot, uint32_t index);
/* Ends the device's transfers as XHCI_ABORTED and gives the slot back. */
int xhci_slot_disable(struct xhci_controller *c, uint32_t slot);

/*
 * Transfers. True when the transfer is taken: transfer_done is called for it exactly
 * once, later. False when it is not, and then never. While a call above has the
 * endpoint stopped a transfer is taken and begins afterwards; so does a control request
 * on an endpoint 0 that is halted.
 */
bool xhci_control(struct xhci_controller *c, uint32_t slot, const uint8_t setup[8],
                  const struct xhci_range *data, uint32_t count, bool in, void *cookie);
bool xhci_transfer(struct xhci_controller *c, uint32_t slot, uint32_t index,
                   const struct xhci_range *ranges, uint32_t count, void *cookie);

#endif
