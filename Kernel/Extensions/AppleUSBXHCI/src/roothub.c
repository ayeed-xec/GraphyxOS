/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "roothub.h"

static uint32_t give(uint8_t *out, const uint8_t *bytes, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        out[i] = bytes[i];
    }
    return count;
}

uint32_t xhci_hub_device(bool super, uint8_t out[XHCI_HUB_DESCRIPTOR_BYTES])
{
    /*
     * Self-made numbers would be somebody's: the vendor and the products are those
     * that the family's own header gives the root hubs (USBHub.h). Protocol 0: a
     * root hub has no transaction translator that anybody could ask.
     */
    const uint8_t bytes[] = {
        18,
        1, /* a device */
        0x00,
        super ? 0x03 : 0x02, /* USB 3.0 or 2.0 */
        9,
        0,              /* a hub */
        super ? 3 : 0,  /* its protocol */
        super ? 9 : 64, /* 2^9 or 64 bytes at endpoint 0 */
        0xac,
        0x05, /* vendor */
        super ? 0x07 : 0x06,
        0x80, /* product */
        0x00,
        0x01, /* release */
        0,
        1, /* no vendor string, a product string */
        0,
        1, /* no serial number, one configuration */
    };
    return give(out, bytes, sizeof(bytes));
}

uint32_t xhci_hub_configuration(bool super, uint32_t ports, uint8_t out[XHCI_HUB_DESCRIPTOR_BYTES])
{
    uint8_t total = super ? 31 : 25;
    const uint8_t bytes[] = {
        9,
        2,
        total,
        0,
        1,
        1,
        0,
        0x60,
        0, /* one interface, self powered, can wake */
        9,
        4,
        0,
        0,
        1,
        9,
        0,
        0,
        0, /* a hub with one endpoint */
        7,
        5,
        0x81,
        3,
        (uint8_t)(ports / 8 + 1),
        0,
        super ? 8 : 12, /* its changes */
        6,
        0x30,
        0,
        0,
        2,
        0, /* SuperSpeed only: two bytes an interval */
    };
    return give(out, bytes, total);
}

uint32_t xhci_hub_class(bool super, uint32_t ports, uint8_t out[XHCI_HUB_DESCRIPTOR_BYTES])
{
    /* Each port is powered by itself and reports its own overcurrent; 20 ms until power is good. */
    uint32_t bitmap = ports / 8 + 1;
    uint32_t length = 0;
    if (super) {
        const uint8_t bytes[] = {12, 0x2a, (uint8_t)ports, 0x09, 0, 10, 0, 0, 0, 0, 0, 0};
        return give(out, bytes, sizeof(bytes));
    }
    const uint8_t bytes[] = {(uint8_t)(7 + 2 * bitmap), 0x29, (uint8_t)ports, 0x09, 0, 10, 0};
    length = give(out, bytes, sizeof(bytes));
    for (uint32_t i = 0; i < bitmap; i++) {
        out[length + i] = 0;             /* every port can be unplugged */
        out[length + bitmap + i] = 0xff; /* all ones, as USB 2 wants it */
    }
    return length + 2 * bitmap;
}

uint32_t xhci_hub_capabilities(uint8_t out[XHCI_HUB_DESCRIPTOR_BYTES])
{
    const uint8_t bytes[] = {
        5,  15,   22, 0, 2,                /* two capabilities */
        7,  0x10, 2,  0, 0, 0, 0,          /* the USB 2 extension: no link power management */
        10, 0x10, 3,  0, 8, 0, 3, 0, 0, 0, /* SuperSpeed, all it does at 5 Gbit/s */
    };
    return give(out, bytes, sizeof(bytes));
}

uint32_t xhci_hub_port_status(bool super, uint32_t portsc)
{
    /* These have the same places in both: connected, enabled, overcurrent, in reset. */
    uint32_t status = portsc & (XHCI_PORT_CONNECTED | XHCI_PORT_ENABLED | XHCI_PORT_OVERCURRENT |
                                XHCI_PORT_RESET);
    uint32_t change = (portsc & XHCI_PORT_CONNECT_CHANGE ? 1u << 0 : 0) |
                      (portsc & XHCI_PORT_OVERCURRENT_CHANGE ? 1u << 3 : 0) |
                      (portsc & XHCI_PORT_RESET_CHANGE ? 1u << 4 : 0);
    if (super) {
        status |= XHCI_PORT_LINK(portsc) << 5;
        status |= portsc & XHCI_PORT_POWER; /* bit 9 here too; speed 0 is 5 Gbit/s */
        change |= (portsc & XHCI_PORT_WARM_RESET_CHANGE ? 1u << 5 : 0) |
                  (portsc & XHCI_PORT_CONFIG_CHANGE ? 1u << 7 : 0);
    }
    else {
        status |= portsc & XHCI_PORT_POWER ? 1u << 8 : 0;
        /* A port in suspend has its link in U3. */
        status |= portsc & XHCI_PORT_ENABLED && XHCI_PORT_LINK(portsc) == 3 ? 1u << 2 : 0;
        /* The speed means something while the port is enabled or about to be (4.19.3). */
        if (portsc & XHCI_PORT_CONNECTED) {
            status |= XHCI_PORT_SPEED(portsc) == XHCI_SPEED_LOW ? 1u << 9 : 0;
            status |= XHCI_PORT_SPEED(portsc) == XHCI_SPEED_HIGH ? 1u << 10 : 0;
        }
        change |= portsc & XHCI_PORT_ENABLE_CHANGE ? 1u << 1 : 0;
    }
    return status | change << 16;
}

uint32_t xhci_hub_port_unseen(bool super, uint32_t portsc)
{
    return portsc & (XHCI_PORT_LINK_CHANGE |
                     (super ? XHCI_PORT_ENABLE_CHANGE
                            : XHCI_PORT_WARM_RESET_CHANGE | XHCI_PORT_CONFIG_CHANGE));
}

uint32_t xhci_hub_port_change(uint32_t feature)
{
    switch (feature) {
    case 16:
        return XHCI_PORT_CONNECT_CHANGE;
    case 17:
        return XHCI_PORT_ENABLE_CHANGE;
    case 18: /* of suspend, and of the link: one bit of the register */
    case 25:
        return XHCI_PORT_LINK_CHANGE;
    case 19:
        return XHCI_PORT_OVERCURRENT_CHANGE;
    case 20:
        return XHCI_PORT_RESET_CHANGE;
    case 26:
        return XHCI_PORT_CONFIG_CHANGE;
    case 29:
        return XHCI_PORT_WARM_RESET_CHANGE;
    default:
        return 0;
    }
}
