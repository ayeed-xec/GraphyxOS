/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef ECAM_HOST_BRIDGE_H
#define ECAM_HOST_BRIDGE_H

#include <IOKit/pci/IOPCIBridge.h>
#include <IOKit/pci/IOPCIPrivate.h>

/*
 * The host bridge of a machine whose PCI configuration space is mapped in
 * memory (PCI Express Base Specification, 7.2.2) and whose loader describes it
 * with a /pcie node (Boot/loader/pci.h, ADR-201). IOPCIFamily does the rest:
 * it finds the devices, gives them their addresses and publishes them.
 */
class ECAMHostBridge : public IOPCIHostBridge {
    OSDeclareDefaultStructors(ECAMHostBridge);

    IOMemoryMap *_configMap;
    volatile uint8_t *_config;
    uint32_t _firstBus;
    uint32_t _lastBus;
    IODeviceMemory *_ioMemory;

    bool addWindow(uint32_t space, uint64_t pci, uint64_t cpu, uint64_t size);
    volatile uint8_t *registerAddress(IOPCIAddressSpace space, UInt8 offset) const;

  public:
    virtual bool configure(IOService *provider) override;
    virtual void free(void) override;

    virtual IODeviceMemory *ioDeviceMemory(void) override;
    virtual UInt8 firstBusNum(void) override;
    virtual UInt8 lastBusNum(void) override;
    virtual IOPCIAddressSpace getBridgeSpace(void) override;

    virtual UInt32 configRead32(IOPCIAddressSpace space, UInt8 offset) override;
    virtual void configWrite32(IOPCIAddressSpace space, UInt8 offset, UInt32 data) override;
    virtual UInt16 configRead16(IOPCIAddressSpace space, UInt8 offset) override;
    virtual void configWrite16(IOPCIAddressSpace space, UInt8 offset, UInt16 data) override;
    virtual UInt8 configRead8(IOPCIAddressSpace space, UInt8 offset) override;
    virtual void configWrite8(IOPCIAddressSpace space, UInt8 offset, UInt8 data) override;
};

#endif /* ECAM_HOST_BRIDGE_H */
