/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef IO82574L_CONTROLLER_H
#define IO82574L_CONTROLLER_H

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOInterruptEventSource.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/network/IOEthernetController.h>
#include <IOKit/network/IOEthernetInterface.h>
#include <IOKit/network/IOGatedOutputQueue.h>
#include <IOKit/network/IOMbufMemoryCursor.h>
#include <IOKit/network/IOOutputQueue.h>
#include <IOKit/pci/IOPCIDevice.h>

extern "C" {
#include "e82574.h"
}

class IO82574LController : public IOEthernetController {
    OSDeclareDefaultStructors(IO82574LController)

        public : virtual bool init(OSDictionary *properties) APPLE_KEXT_OVERRIDE;
    virtual void free() APPLE_KEXT_OVERRIDE;
    virtual IOService *probe(IOService *provider, SInt32 *score) APPLE_KEXT_OVERRIDE;
    virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    virtual void stop(IOService *provider) APPLE_KEXT_OVERRIDE;
    virtual IOWorkLoop *getWorkLoop() const APPLE_KEXT_OVERRIDE;
    virtual bool createWorkLoop() APPLE_KEXT_OVERRIDE;
    virtual IOOutputQueue *createOutputQueue() APPLE_KEXT_OVERRIDE;

    virtual IOReturn getHardwareAddress(void *addr, UInt32 *inOutAddrBytes) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setHardwareAddress(const void *addr, UInt32 addrBytes) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getMaxPacketSize(UInt32 *maxSize) const APPLE_KEXT_OVERRIDE;
    virtual IOReturn getMinPacketSize(UInt32 *minSize) const APPLE_KEXT_OVERRIDE;
    virtual IOReturn getPacketFilters(const OSSymbol *group,
                                      UInt32 *filters) const APPLE_KEXT_OVERRIDE;
    virtual IOReturn enable(IONetworkInterface *interface) APPLE_KEXT_OVERRIDE;
    virtual IOReturn disable(IONetworkInterface *interface) APPLE_KEXT_OVERRIDE;
    virtual UInt32 outputPacket(mbuf_t m, void *param) APPLE_KEXT_OVERRIDE;
    virtual IONetworkInterface *createInterface() APPLE_KEXT_OVERRIDE;

    virtual IOReturn getHardwareAddress(IOEthernetAddress *addrP) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setMulticastMode(bool active) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setMulticastList(IOEthernetAddress *addrs, UInt32 count) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setPromiscuousMode(bool active) APPLE_KEXT_OVERRIDE;

  private:
    enum {
        kRxDescs = 128,
        kTxDescs = 128,
        kRxBufSize = E82574_RX_BUF_SIZE,
        kMaxTxSegs = 16,
        kWatchdogMs = 100,
    };

    IOWorkLoop *_workLoop;
    IOPCIDevice *_pci;
    IOMemoryMap *_bar;
    IOMemoryMap *_msixTableMap;
    volatile UInt32 *_msixTable;
    volatile UInt8 *_registers;
    IOInterruptEventSource *_interrupt;
    IOTimerEventSource *_timer;
    IONetworkInterface *_interface;
    IOMbufNaturalMemoryCursor *_cursor;
    IOBufferMemoryDescriptor *_rxRing;
    IOBufferMemoryDescriptor *_txRing;
    IOBufferMemoryDescriptor *_rxMem;
    struct e82574_buf _bufs[kRxDescs];
    struct e82574 _core;
    struct e82574_config _cfg;
    struct e82574_host _host;
    bool _started;
    bool _enabled;
    bool _msix;
    bool _linkUp;
    bool _linkFull;
    uint16_t _speed;
    UInt64 _beats;
    IOEthernetAddress _addr;
    mbuf_t _txMb[kTxDescs];
    UInt32 _txDescsUsed[kTxDescs];
    UInt32 _txHead;
    UInt32 _txTail;
    IOOutputQueue *_outQueue;

    IOReturn enableHardware();
    void disableHardware();
    void interruptOccurred();
    void timerFired();
    void updateLink(bool force);
    void receivePackets();
    void reportGone();
    UInt64 timestamp() const;
    bool allocateDma();
    void releaseDma();
    void reclaimTx();
    void releaseTxPackets();

    static uint32_t hwRead32(void *ctx, uint32_t offset);
    static void hwWrite32(void *ctx, uint32_t offset, uint32_t value);
    static uint32_t cfgRead32(void *ctx, uint32_t offset);
    static void cfgWrite32(void *ctx, uint32_t offset, uint32_t value);
    static uint32_t msixRead32(void *ctx, uint32_t entry, uint32_t word);
    static void msixWrite32(void *ctx, uint32_t entry, uint32_t word, uint32_t value);
    static uint64_t dmaAddress(void *ctx, const void *ptr, size_t len);
    static uint32_t nowMs(void *ctx);
    static void delayMs(void *ctx, uint32_t ms);
    static void dmaWmb(void *ctx);
    static void dmaRmb(void *ctx);
};

#endif
