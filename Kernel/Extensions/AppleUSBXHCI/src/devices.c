/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "devices.h"

void xhci_devices_init(struct xhci_devices *d, struct xhci_controller *c)
{
    uint32_t found = 0;

    d->controller = c;
    for (uint32_t port = 1; port <= c->max_ports; port++) {
        found += xhci_port_protocol(c, port);
    }
    if (found == 0) {
        /* It went while it was asked. The hubs keep the ports they have, to say so with. */
        xhci_devices_forget(d);
        return;
    }
    d->roots[0] = d->roots[1] = 0;
    for (uint32_t port = 1; port <= c->max_ports; port++) {
        uint32_t major = xhci_port_protocol(c, port);
        uint32_t hub = major == 3;
        if ((major == 2 || major == 3) && d->roots[hub] < XHCI_ROOT_HUB_PORTS) {
            d->root[hub][d->roots[hub]++] = (uint8_t)port;
        }
    }
    xhci_devices_forget(d);
}

void xhci_devices_forget(struct xhci_devices *d)
{
    for (uint32_t i = 0; i < XHCI_ADDRESSES; i++) {
        d->device[i] = (struct xhci_device){0};
    }
}

uint32_t xhci_devices_slot(const struct xhci_devices *d, uint32_t address)
{
    return address < XHCI_ADDRESSES ? d->device[address].slot : 0;
}

/* Root hubs. */

uint32_t xhci_devices_root_ports(const struct xhci_devices *d, uint32_t hub)
{
    return hub == XHCI_ROOT_HUB_HIGH ? d->roots[0] : hub == XHCI_ROOT_HUB_SUPER ? d->roots[1] : 0;
}

uint32_t xhci_devices_root_port(const struct xhci_devices *d, uint32_t hub, uint32_t port)
{
    return port != 0 && port <= xhci_devices_root_ports(d, hub)
               ? d->root[hub == XHCI_ROOT_HUB_SUPER][port - 1]
               : 0;
}

/* Devices. */

/*
 * Takes a device out, and first what hangs on it. A device's parent was there before
 * it, so the tree has no circle, and it is at most XHCI_MAX_TIER deep.
 */
void xhci_devices_remove(struct xhci_devices *d, uint32_t address)
{
    uint32_t slot = xhci_devices_slot(d, address);
    if (slot == 0) {
        return;
    }
    for (uint32_t i = 0; i < XHCI_ADDRESSES && address != 0; i++) {
        if (d->device[i].slot != 0 && d->device[i].parent == address) {
            xhci_devices_remove(d, i);
        }
    }
    d->device[address] = (struct xhci_device){0}; /* no transfer finds it while it goes */
    xhci_slot_disable(d->controller, slot);
}

/* Tells the controller that a device has at least `port` ports, before one behind it comes. */
static bool be_hub(struct xhci_devices *d, struct xhci_device *hub, uint32_t port)
{
    if (hub->hub_ports >= port) {
        return true;
    }
    if (xhci_slot_set_hub(d->controller, hub->slot, (uint8_t)port, 0, false) != XHCI_CC_SUCCESS) {
        return false;
    }
    hub->hub_ports = (uint8_t)port;
    return true;
}

/* Works out where a device hangs. False for a place that cannot be. */
static bool place(struct xhci_devices *d, uint32_t hub, uint32_t port, struct xhci_device *device)
{
    bool super = device->speed == XHCI_SPEED_SUPER;
    device->parent = (uint8_t)hub;
    device->port = (uint8_t)port;
    if (hub == XHCI_ROOT_HUB_SUPER || hub == XHCI_ROOT_HUB_HIGH) {
        device->root_port = (uint8_t)xhci_devices_root_port(d, hub, port);
        return device->root_port != 0 && super == (hub == XHCI_ROOT_HUB_SUPER);
    }
    if (hub == 0 || port == 0 || port > UINT8_MAX || xhci_devices_slot(d, hub) == 0) {
        return false;
    }
    struct xhci_device *above = &d->device[hub];
    /* A hub passes on its own speed and lower ones, and SuperSpeed has a tree of its own. */
    if (above->tier >= XHCI_MAX_TIER || super != (above->speed == XHCI_SPEED_SUPER) ||
        (device->speed == XHCI_SPEED_HIGH && above->speed != XHCI_SPEED_HIGH) ||
        above->speed == XHCI_SPEED_LOW) {
        return false;
    }
    device->root_port = above->root_port;
    device->tier = (uint8_t)(above->tier + 1);
    /* Four bits a hub; a port above 15 is written as 15 (USB 3 8.9). */
    device->route = above->route | (port > 15 ? 15 : port) << (4 * above->tier);
    if (device->speed == XHCI_SPEED_LOW || device->speed == XHCI_SPEED_FULL) {
        if (above->speed == XHCI_SPEED_HIGH) {
            device->translator_slot = (uint8_t)above->slot;
            device->translator_port = (uint8_t)port;
        }
        else {
            device->translator_slot = above->translator_slot;
            device->translator_port = above->translator_port;
        }
    }
    return be_hub(d, above, port);
}

bool xhci_devices_begin(struct xhci_devices *d, uint32_t hub, uint32_t port, uint32_t speed,
                        uint32_t max_packet)
{
    /* A controller has one device at a place: the one that was there goes first. */
    xhci_devices_remove(d, 0);
    for (uint32_t i = 1; i < XHCI_ADDRESSES; i++) {
        if (d->device[i].slot != 0 && d->device[i].parent == hub && d->device[i].port == port) {
            xhci_devices_remove(d, i);
        }
    }
    if (speed < XHCI_SPEED_FULL || speed > XHCI_SPEED_SUPER || max_packet == 0 ||
        max_packet > 512) {
        return false;
    }
    struct xhci_device device = {.speed = (uint8_t)speed, .max_packet = (uint16_t)max_packet};
    if (!place(d, hub, port, &device) ||
        xhci_slot_enable(d->controller, &device.slot) != XHCI_CC_SUCCESS) {
        return false;
    }
    struct xhci_device_info info = {
        .route = device.route,
        .root_port = device.root_port,
        .speed = device.speed,
        .hub_slot = device.translator_slot,
        .hub_port = device.translator_port,
        .max_packet = device.max_packet,
    };
    if (xhci_slot_address(d->controller, device.slot, &info) != XHCI_CC_SUCCESS) {
        xhci_slot_disable(d->controller, device.slot);
        return false;
    }
    d->device[0] = device;
    return true;
}

bool xhci_devices_bind(struct xhci_devices *d, uint32_t address)
{
    if (address == 0 || address >= XHCI_ADDRESSES || d->device[address].slot != 0 ||
        d->device[0].slot == 0) {
        return false;
    }
    d->device[address] = d->device[0];
    d->device[0] = (struct xhci_device){0};
    return true;
}

bool xhci_devices_set_max_packet(struct xhci_devices *d, uint32_t address, uint32_t max_packet)
{
    uint32_t slot = xhci_devices_slot(d, address);
    if (slot == 0 || max_packet == 0 || max_packet > 512) {
        return false;
    }
    if (d->device[address].max_packet == max_packet) {
        return true;
    }
    if (xhci_slot_set_max_packet(d->controller, slot, (uint16_t)max_packet) != XHCI_CC_SUCCESS) {
        return false;
    }
    d->device[address].max_packet = (uint16_t)max_packet;
    return true;
}

bool xhci_devices_set_hub(struct xhci_devices *d, uint32_t address, uint32_t ports,
                          uint32_t think_time, bool several_translators)
{
    uint32_t slot = xhci_devices_slot(d, address);
    if (slot == 0 || address == 0 || ports == 0 || ports > UINT8_MAX || think_time > 3 ||
        d->device[address].speed != XHCI_SPEED_HIGH ||
        xhci_slot_set_hub(d->controller, slot, (uint8_t)ports, (uint8_t)think_time,
                          several_translators) != XHCI_CC_SUCCESS) {
        return false;
    }
    d->device[address].hub_ports = (uint8_t)ports;
    return true;
}

/* Endpoints. */

uint32_t xhci_endpoint_index(uint32_t number, bool in)
{
    return number == 0 ? 1 : number > 15 ? 0 : 2 * number + (in ? 1 : 0);
}

bool xhci_endpoint_describe(uint32_t speed, bool interrupt, bool in, uint32_t packet,
                            uint32_t interval, uint32_t burst, struct xhci_endpoint_info *info)
{
    /* The largest packet of each speed (USB 2 5.7.3 and 5.8.3, USB 3 9.6.6); 0: none allowed. */
    static const uint16_t largest[][2] = {
        [XHCI_SPEED_FULL] = {64, 64},
        [XHCI_SPEED_LOW] = {0, 8},
        [XHCI_SPEED_HIGH] = {512, 1024},
        [XHCI_SPEED_SUPER] = {1024, 1024},
    };
    if (speed < XHCI_SPEED_FULL || speed > XHCI_SPEED_SUPER) {
        return false;
    }
    /* A high speed interrupt endpoint has up to two more packets, said in the same word. */
    if (speed == XHCI_SPEED_HIGH && interrupt) {
        burst = packet >> 11 & 3;
    }
    else if (speed != XHCI_SPEED_SUPER) {
        burst = 0;
    }
    packet &= 0x7ff;
    if (packet == 0 || packet > largest[speed][interrupt] || burst > 15 ||
        (speed == XHCI_SPEED_HIGH && burst > 2)) {
        return false;
    }
    uint32_t exponent = 0;
    if (interrupt && speed >= XHCI_SPEED_HIGH) {
        /* 2^(bInterval-1) times 125 us. */
        exponent = interval == 0 ? 0 : interval > 16 ? 15 : interval - 1;
    }
    else if (interrupt) {
        /* Milliseconds: the power of two below it, so that no report comes late. */
        exponent = 3;
        for (uint32_t left = interval > 255 ? 255 : interval; left > 1; left >>= 1) {
            exponent++;
        }
    }
    *info = (struct xhci_endpoint_info){
        .type = interrupt ? (in ? XHCI_EP_INTERRUPT_IN : XHCI_EP_INTERRUPT_OUT)
                          : (in ? XHCI_EP_BULK_IN : XHCI_EP_BULK_OUT),
        .interval = (uint8_t)exponent,
        .max_burst = (uint8_t)burst,
        .max_packet = (uint16_t)packet,
    };
    return true;
}
