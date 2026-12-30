/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef IO82574L_CONTROLLER_H
#define IO82574L_CONTROLLER_H

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOCommandGate.h>
#include <IOKit/IOInterruptEventSource.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/network/IOEthernetController.h>
#include <IOKit/network/IOEthernetInterface.h>
#include <IOKit/network/IOGatedOutputQueue.h>
#include <IOKit/network/IOMbufMemoryCursor.h>
#include <IOKit/pci/IOPCIDevice.h>

extern "C" {
#include "e82574.h"
}

/*
 * The Intel 82574L on IONetworkingFamily (ADR-380). The core, e82574.c, knows the card;
 * this class gives it memory, interrupts and time, and moves packets between its rings
 * and the interface.
 *
 * Everything that touches the card after start() runs on the work loop: the interrupt,
 * the timer, the output queue and the family's commands. The link is watched from start()
 * to stop(); the rings run from enable() to disable().
 */
class IO82574LController : public IOEthernetController {
    OSDeclareDefaultStructors(IO82574LController)

        public : bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    void stop(IOService *provider) APPLE_KEXT_OVERRIDE;
    void free() APPLE_KEXT_OVERRIDE;

    bool createWorkLoop() APPLE_KEXT_OVERRIDE;
    IOWorkLoop *getWorkLoop() const APPLE_KEXT_OVERRIDE;
    IOOutputQueue *createOutputQueue() APPLE_KEXT_OVERRIDE;
    bool configureInterface(IONetworkInterface *interface) APPLE_KEXT_OVERRIDE;
    const OSString *newVendorString() const APPLE_KEXT_OVERRIDE;
    const OSString *newModelString() const APPLE_KEXT_OVERRIDE;

    IOReturn enable(IONetworkInterface *interface) APPLE_KEXT_OVERRIDE;
    IOReturn disable(IONetworkInterface *interface) APPLE_KEXT_OVERRIDE;
    UInt32 outputPacket(mbuf_t packet, void *param) APPLE_KEXT_OVERRIDE;

    IOReturn getHardwareAddress(IOEthernetAddress *address) APPLE_KEXT_OVERRIDE;
    IOReturn setHardwareAddress(const IOEthernetAddress *address) APPLE_KEXT_OVERRIDE;
    IOReturn getPacketFilters(const OSSymbol *group, UInt32 *filters) const APPLE_KEXT_OVERRIDE;
    IOReturn enablePacketFilter(const OSSymbol *group, UInt32 filter, UInt32 enabled,
                                IOOptionBits options) APPLE_KEXT_OVERRIDE;
    IOReturn disablePacketFilter(const OSSymbol *group, UInt32 filter, UInt32 enabled,
                                 IOOptionBits options) APPLE_KEXT_OVERRIDE;
    IOReturn setMulticastMode(bool active) APPLE_KEXT_OVERRIDE;
    IOReturn setMulticastList(IOEthernetAddress *addresses, UInt32 count) APPLE_KEXT_OVERRIDE;
    IOReturn setPromiscuousMode(bool active) APPLE_KEXT_OVERRIDE;

  private:
    enum {
        kRxDescs = 256,
        kTxDescs = 256, /* a power of two: _txFirst and _txNext wrap by it */
        kTxSegments = E82574_TX_SEGS_MAX,
        kQueuePackets = 1024,
        kInputBatch = 64,
        kWatchdogMs = 1000,
        kModeration = 128, /* 32 us between interrupts, in units of 256 ns */
    };

    /* A packet the card is sending, and the descriptors it took. */
    struct TxPacket {
        mbuf_t packet;
        UInt32 descs;
    };

    IOWorkLoop *_loop;
    IOPCIDevice *_pci;
    IOMemoryMap *_bar;
    volatile UInt8 *_registers;
    IOInterruptEventSource *_interrupt;
    IOTimerEventSource *_timer;
    IOEthernetInterface *_ethernet;
    IONetworkStats *_stats;
    IOMbufNaturalMemoryCursor *_cursor;
    IOBufferMemoryDescriptor *_rxRing;
    IOBufferMemoryDescriptor *_txRing;
    IOBufferMemoryDescriptor *_rxMemory;
    struct e82574 _core;
    struct e82574_config _config;
    struct e82574_buf _rxBufs[kRxDescs];
    struct e82574_stats _seen; /* the core's counts that _stats has */
    struct e82574_link _link;
    TxPacket _tx[kTxDescs];
    UInt32 _txFirst;
    UInt32 _txNext;
    bool _running;

    bool findMessageInterrupt(int *source, bool *msix);
    bool setUpCard();
    bool setUpEvents();
    bool setUpMemory();
    bool publishMedia();
    IOReturn watchLink();
    IOReturn quiesce();
    void interruptOccurred(IOInterruptEventSource *source, int count);
    void timerFired(IOTimerEventSource *source);
    void updateLink(bool report);
    void updateErrors();
    void receivePackets();
    void reclaimPackets();
    void dropPackets();
    void cardIsGone();

    static uint32_t read32(void *context, uint32_t offset);
    static void write32(void *context, uint32_t offset, uint32_t value);
    static uint32_t nowMs(void *context);
    static void delayMs(void *context, uint32_t ms);
    static void publishMemory(void *context);
    static void observeMemory(void *context);
};

#endif
