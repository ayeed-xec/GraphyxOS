/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The ports of an xHCI controller as the two hubs that the USB family wants to see:
 * what a hub says about itself and its ports, byte for byte as on the bus (USB 2
 * 11.23 and 11.24, USB 3.2 10.15 and 10.16). `super` chooses the hub.
 */
#ifndef XHCI_ROOTHUB_H
#define XHCI_ROOTHUB_H

#include "xhci.h"

/* The longest of the descriptors below. */
#define XHCI_HUB_DESCRIPTOR_BYTES 32u

/* Each writes its descriptor to `out` and returns its length. */
uint32_t xhci_hub_device(bool super, uint8_t out[XHCI_HUB_DESCRIPTOR_BYTES]);
uint32_t xhci_hub_configuration(bool super, uint32_t ports, uint8_t out[XHCI_HUB_DESCRIPTOR_BYTES]);
uint32_t xhci_hub_class(bool super, uint32_t ports, uint8_t out[XHCI_HUB_DESCRIPTOR_BYTES]);
uint32_t xhci_hub_capabilities(uint8_t out[XHCI_HUB_DESCRIPTOR_BYTES]);

/* wPortStatus, and above it wPortChange, from the port's register. */
uint32_t xhci_hub_port_status(bool super, uint32_t portsc);
/* The change bits of the register that xhci_hub_port_status has no place for. */
uint32_t xhci_hub_port_unseen(bool super, uint32_t portsc);
/* The change bits of the register that a CLEAR_FEATURE of `feature` gives back, or 0. */
uint32_t xhci_hub_port_change(uint32_t feature);

#endif
