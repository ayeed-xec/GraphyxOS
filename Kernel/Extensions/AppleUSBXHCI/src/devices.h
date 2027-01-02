/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Which slot of the controller a USB device has. The USB family names a device by
 * an address from 1 to 127 that it picks, and meets a new device at address 0. An
 * xHCI controller picks the addresses itself and names a device by its slot. This
 * table stands between the two, and it knows where every device hangs, which the
 * controller wants to be told (ADR-633).
 *
 * Like the core below it, it knows no kernel. The calls that change the table wait
 * for the controller: their caller makes sure that one of them runs at a time.
 * xhci_devices_slot may be called while another one waits.
 */
#ifndef XHCI_DEVICES_H
#define XHCI_DEVICES_H

#include "xhci.h"

#define XHCI_ADDRESSES 128u
/* The two hubs every xHCI controller is, by the addresses the family gives them. */
#define XHCI_ROOT_HUB_SUPER 128u
#define XHCI_ROOT_HUB_HIGH 129u
#define XHCI_ROOT_HUB_PORTS 15u /* the family counts the ports of a root hub in 16 bits */
#define XHCI_MAX_TIER 5u        /* hubs between a device and its root hub; a route has no more */

struct xhci_device {
    uint32_t slot; /* 0: nobody has this address */
    uint32_t route;
    uint8_t root_port;
    uint8_t speed;           /* XHCI_SPEED_... */
    uint8_t tier;            /* hubs between it and the root hub */
    uint8_t parent;          /* the address of the hub it hangs on */
    uint8_t port;            /* and the port there, from 1 */
    uint8_t translator_slot; /* the high speed hub that speaks to it, when it is slower */
    uint8_t translator_port;
    uint8_t hub_ports; /* how many ports the controller was told it has */
    uint16_t max_packet;
};

struct xhci_devices {
    struct xhci_controller *controller;
    /* The controller's port behind each port of a root hub: USB 2 and USB 3. The hubs
       keep their ports when the controller is gone, to say that the devices are too. */
    uint8_t root[2][XHCI_ROOT_HUB_PORTS];
    uint32_t roots[2];
    struct xhci_device device[XHCI_ADDRESSES]; /* [0] is the one without an address yet */
};

void xhci_devices_init(struct xhci_devices *d, struct xhci_controller *c);

/* The slot of an address, or 0. */
uint32_t xhci_devices_slot(const struct xhci_devices *d, uint32_t address);

/* How many ports a root hub has, and which port of the controller one of them is, or 0. */
uint32_t xhci_devices_root_ports(const struct xhci_devices *d, uint32_t hub);
uint32_t xhci_devices_root_port(const struct xhci_devices *d, uint32_t hub, uint32_t port);

/*
 * A device that was just reset answers at `port` of `hub`. It gets a slot and is
 * address 0 from now on. What was at that place before, or at address 0, is gone,
 * with everything behind it.
 */
bool xhci_devices_begin(struct xhci_devices *d, uint32_t hub, uint32_t port, uint32_t speed,
                        uint32_t max_packet);
/* The device at address 0 is `address` from now on. */
bool xhci_devices_bind(struct xhci_devices *d, uint32_t address);
/* The packet size of endpoint 0, once the device has said it. */
bool xhci_devices_set_max_packet(struct xhci_devices *d, uint32_t address, uint32_t max_packet);
/* The device is a high speed hub and has described itself. */
bool xhci_devices_set_hub(struct xhci_devices *d, uint32_t address, uint32_t ports,
                          uint32_t think_time, bool several_translators);
/* The device is gone, and so is everything behind it. */
void xhci_devices_remove(struct xhci_devices *d, uint32_t address);
/* All of them: the controller was stopped, and its slots with it. */
void xhci_devices_forget(struct xhci_devices *d);

/* The index of an endpoint in its slot, or 0 for one that cannot be. */
uint32_t xhci_endpoint_index(uint32_t number, bool in);
/*
 * What the controller is told of a bulk or interrupt endpoint, from what the
 * device's descriptor says: `packet` is its wMaxPacketSize, `interval` its
 * bInterval, `burst` the bMaxBurst of a SuperSpeed companion. False for an
 * endpoint that the specification does not allow.
 */
bool xhci_endpoint_describe(uint32_t speed, bool interrupt, bool in, uint32_t packet,
                            uint32_t interval, uint32_t burst, struct xhci_endpoint_info *info);

#endif
