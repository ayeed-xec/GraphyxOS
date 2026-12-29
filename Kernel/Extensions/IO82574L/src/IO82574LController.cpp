/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "IO82574LController.h"

#include <IOKit/IOWorkLoop.h>
#include <kern/clock.h>
#include <sys/mbuf.h>

#define super IOEthernetController

OSDefineMetaClassAndStructors(IO82574LController, IOEthernetController)

    /* --- Host services for the hardware core --- */

    uint32_t IO82574LController::hwRead32(void *ctx, uint32_t offset)
{
    IO82574LController *self = (IO82574LController *)ctx;

    if (self->_registers == NULL || self->_bar == NULL)
        return 0xFFFFFFFFu;
    return *(const volatile uint32_t *)(self->_registers + offset);
}

void IO82574LController::hwWrite32(void *ctx, uint32_t offset, uint32_t value)
{
    IO82574LController *self = (IO82574LController *)ctx;

    if (self->_registers == NULL || self->_bar == NULL)
        return;
    *(volatile uint32_t *)(self->_registers + offset) = value;
}

uint32_t IO82574LController::cfgRead32(void *ctx, uint32_t offset)
{
    IO82574LController *self = (IO82574LController *)ctx;

    return self->_pci->configRead32((UInt8)offset);
}

void IO82574LController::cfgWrite32(void *ctx, uint32_t offset, uint32_t value)
{
    IO82574LController *self = (IO82574LController *)ctx;

    self->_pci->configWrite32((UInt8)offset, value);
}

uint32_t IO82574LController::msixRead32(void *ctx, uint32_t entry, uint32_t word)
{
    IO82574LController *self = (IO82574LController *)ctx;

    if (self->_msixTable == NULL || entry > 31 || word > 3)
        return 0;
    return self->_msixTable[entry * 4 + word];
}

void IO82574LController::msixWrite32(void *ctx, uint32_t entry, uint32_t word, uint32_t value)
{
    IO82574LController *self = (IO82574LController *)ctx;

    if (self->_msixTable == NULL || entry > 31 || word > 3)
        return;
    self->_msixTable[entry * 4 + word] = value;
}

uint64_t IO82574LController::dmaAddress(void *ctx, const void *ptr, size_t len)
{
    IO82574LController *self = (IO82574LController *)ctx;
    unsigned int i;

    (void)len;
    if (self->_rxRing != NULL) {
        const uint8_t *base = (const uint8_t *)self->_rxRing->getBytesNoCopy();

        if ((const uint8_t *)ptr >= base &&
            (const uint8_t *)ptr < base + self->_rxRing->getLength())
            return (uint64_t)self->_rxRing->getPhysicalSegment(
                (IOByteCount)((const uint8_t *)ptr - base), NULL, 0);
    }
    if (self->_txRing != NULL) {
        const uint8_t *base = (const uint8_t *)self->_txRing->getBytesNoCopy();

        if ((const uint8_t *)ptr >= base &&
            (const uint8_t *)ptr < base + self->_txRing->getLength())
            return (uint64_t)self->_txRing->getPhysicalSegment(
                (IOByteCount)((const uint8_t *)ptr - base), NULL, 0);
    }
    for (i = 0; i < kRxDescs; i++) {
        if (ptr == self->_bufs[i].vaddr)
            return self->_bufs[i].paddr;
    }
    return 0;
}

uint64_t IO82574LController::timestamp() const
{
    uint64_t now = 0;

    clock_get_uptime(&now);
    return now;
}

uint32_t IO82574LController::nowMs(void *ctx)
{
    IO82574LController *self = (IO82574LController *)ctx;
    uint64_t now = 0;
    uint64_t ns = 0;

    clock_get_uptime(&now);
    absolutetime_to_nanoseconds(now, &ns);
    return (uint32_t)(ns / 1000000ULL);
}

void IO82574LController::delayMs(void *ctx, uint32_t ms)
{
    (void)ctx;
    IOSleep(ms);
}

void IO82574LController::dmaWmb(void *ctx)
{
    (void)ctx;
    OSSynchronizeIO();
}

void IO82574LController::dmaRmb(void *ctx)
{
    (void)ctx;
    OSSynchronizeIO();
}

/* --- Lifecycle --- */

bool IO82574LController::init(OSDictionary *properties)
{
    if (!super::init(properties))
        return false;
    _workLoop = NULL;
    _pci = NULL;
    _bar = NULL;
    _msixTableMap = NULL;
    _msixTable = NULL;
    _registers = NULL;
    _interrupt = NULL;
    _timer = NULL;
    _interface = NULL;
    _cursor = NULL;
    _rxRing = NULL;
    _txRing = NULL;
    _rxMem = NULL;
    memset(_bufs, 0, sizeof(_bufs));
    memset(&_core, 0, sizeof(_core));
    memset(&_cfg, 0, sizeof(_cfg));
    memset(&_host, 0, sizeof(_host));
    _started = false;
    _enabled = false;
    _msix = false;
    _linkUp = false;
    _linkFull = false;
    _speed = 0;
    _beats = 0;
    memset(&_addr, 0, sizeof(_addr));
    memset(_txMb, 0, sizeof(_txMb));
    _txHead = 0;
    _txTail = 0;
    _outQueue = NULL;
    memset(_txDescsUsed, 0, sizeof(_txDescsUsed));
    return true;
}

void IO82574LController::free()
{
    releaseDma();
    if (_cursor != NULL) {
        _cursor->release();
        _cursor = NULL;
    }
    if (_bar != NULL) {
        _bar->release();
        _bar = NULL;
    }
    if (_pci != NULL) {
        _pci->release();
        _pci = NULL;
    }
    super::free();
}

IOService *IO82574LController::probe(IOService *provider, SInt32 *score)
{
    IOPCIDevice *pci = (IOPCIDevice *)provider;
    UInt32 id;

    if (!super::probe(provider, score))
        return NULL;
    id = pci->configRead32(0);
    if ((id & 0xFFFFu) != 0x8086u || ((id >> 16) & 0xFFFFu) != 0x10D3u)
        return NULL;
    if (score != NULL)
        *score = 1000;
    return this;
}

IOWorkLoop *IO82574LController::getWorkLoop() const
{
    return _workLoop;
}

bool IO82574LController::createWorkLoop()
{
    _workLoop = IOWorkLoop::workLoop();
    return _workLoop != NULL;
}

IOOutputQueue *IO82574LController::createOutputQueue()
{
    _outQueue = IOGatedOutputQueue::withTarget(this, getWorkLoop(), kTxDescs / 2);
    return _outQueue;
}

bool IO82574LController::allocateDma()
{
    const UInt64 page = 4096;
    const UInt64 mask = ~(page - 1);
    UInt32 i;

    _rxRing = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous | kIOMemoryMapperNone,
        (IOByteCount)(kRxDescs * 16), mask);
    _txRing = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous | kIOMemoryMapperNone,
        (IOByteCount)(kTxDescs * 16), mask);
    _rxMem = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task, kIODirectionIn | kIOMemoryPhysicallyContiguous | kIOMemoryMapperNone,
        (IOByteCount)((UInt32)kRxDescs * kRxBufSize), mask);
    if (_rxRing == NULL || _txRing == NULL || _rxMem == NULL)
        return false;
    bzero(_rxRing->getBytesNoCopy(), (size_t)_rxRing->getLength());
    bzero(_txRing->getBytesNoCopy(), (size_t)_txRing->getLength());
    bzero(_rxMem->getBytesNoCopy(), (size_t)_rxMem->getLength());
    _cfg.rx_ring.vaddr = _rxRing->getBytesNoCopy();
    _cfg.rx_ring.paddr = (uint64_t)_rxRing->getPhysicalSegment(0, NULL, 0);
    _cfg.rx_ring.bytes = (size_t)_rxRing->getLength();
    _cfg.tx_ring.vaddr = _txRing->getBytesNoCopy();
    _cfg.tx_ring.paddr = (uint64_t)_txRing->getPhysicalSegment(0, NULL, 0);
    _cfg.tx_ring.bytes = (size_t)_txRing->getLength();
    _cfg.rx_descs = kRxDescs;
    _cfg.tx_descs = kTxDescs;
    _cfg.rx_buf_size = kRxBufSize;
    _cfg.rx_bufs = _bufs;
    for (i = 0; i < (UInt32)kRxDescs; i++) {
        uint64_t paddr = (uint64_t)_rxMem->getPhysicalSegment((IOByteCount)i * kRxBufSize, NULL, 0);

        _bufs[i].vaddr = (uint8_t *)_rxMem->getBytesNoCopy() + (size_t)i * kRxBufSize;
        _bufs[i].paddr = paddr;
        _bufs[i].len = kRxBufSize;
    }
    return true;
}

void IO82574LController::releaseDma()
{
    if (_rxRing != NULL) {
        _rxRing->release();
        _rxRing = NULL;
    }
    if (_txRing != NULL) {
        _txRing->release();
        _txRing = NULL;
    }
    if (_rxMem != NULL) {
        _rxMem->release();
        _rxMem = NULL;
    }
}

IOReturn IO82574LController::enableHardware()
{
    int err;

    if (_started)
        return kIOReturnSuccess;
    err = e82574_start(&_core, &_cfg);
    if (err != E82574_OK) {
        IOLog("IO82574LController: e82574_start failed (%d)\n", err);
        return err == E82574_ERR_NODEV ? kIOReturnNoDevice : kIOReturnIOError;
    }
    _started = true;
    (void)e82574_irq_enable(&_core, true);
    (void)e82574_set_moderation(&_core, 128, 16);
    (void)e82574_read_mac(&_core, _addr.bytes);
    if (_interrupt != NULL)
        _interrupt->enable();
    if (_timer != NULL)
        _timer->setTimeoutMS(kWatchdogMs);
    updateLink(true);
    return kIOReturnSuccess;
}

void IO82574LController::disableHardware()
{
    if (_timer != NULL)
        _timer->cancelTimeout();
    if (_interrupt != NULL)
        _interrupt->disable();
    if (_started) {
        (void)e82574_stop(&_core);
        _started = false;
    }
    releaseTxPackets();
}

void IO82574LController::releaseTxPackets()
{
    while (_txHead != _txTail) {
        if (_txMb[_txHead] != NULL)
            freePacket(_txMb[_txHead]);
        _txMb[_txHead] = NULL;
        _txDescsUsed[_txHead] = 0;
        _txHead = (_txHead + 1) & (UInt32)(kTxDescs - 1);
    }
}

void IO82574LController::reclaimTx()
{
    uint32_t n = 0;
    uint32_t done = 0;

    if (e82574_tx_clean(&_core, &n) != E82574_OK)
        return;
    while (done < n && _txHead != _txTail) {
        UInt32 used = _txDescsUsed[_txHead];
        mbuf_t m = _txMb[_txHead];

        _txMb[_txHead] = NULL;
        _txDescsUsed[_txHead] = 0;
        _txHead = (_txHead + 1) & (UInt32)(kTxDescs - 1);
        done += used != 0 ? used : 1;
        if (m != NULL) {
            freePacket(m);
            _beats++;
        }
    }
    if (n > 0 && _outQueue != NULL)
        (void)_outQueue->service();
}

void IO82574LController::receivePackets()
{
    struct e82574_rx rx;

    for (;;) {
        int err = e82574_rx_pop(&_core, &rx);

        if (err == E82574_ERR_BUSY)
            return;
        if (err == E82574_ERR_AGAIN)
            return;
        if (err == E82574_ERR_NODEV) {
            reportGone();
            return;
        }
        if (err != E82574_OK)
            return;
        if (_interface != NULL) {
            mbuf_t m = allocatePacket(rx.len);

            if (m != NULL) {
                memcpy(mbuf_data(m), rx.data, rx.len);
                mbuf_setlen(m, rx.len);
                mbuf_pkthdr_setlen(m, rx.len);
                _interface->inputPacket(m, rx.len, 0);
            }
        }
        (void)e82574_rx_release(&_core, &rx);
    }
}

void IO82574LController::updateLink(bool force)
{
    struct e82574_link link;
    UInt32 status;
    UInt32 type;
    IONetworkMedium *medium;
    OSDictionary *dict;
    bool changed = force;

    if (e82574_link_read(&_core, &link) != E82574_OK)
        return;
    changed =
        force || link.up != _linkUp || link.full_duplex != _linkFull || link.speed_mbps != _speed;
    _linkUp = link.up;
    _linkFull = link.full_duplex;
    _speed = link.speed_mbps;
    if (!changed)
        return;
    status = kIONetworkLinkValid;
    if (link.up)
        status |= kIONetworkLinkActive;
    if (link.speed_mbps >= 1000)
        type = kIOMediumEthernet1000BaseT;
    else if (link.speed_mbps >= 100)
        type = kIOMediumEthernet100BaseTX;
    else
        type = kIOMediumEthernet10BaseT;
    dict = getMediumDictionary();
    medium = dict != NULL ? IONetworkMedium::getMediumWithType(dict, type) : NULL;
    (void)setLinkStatus(status, medium, (UInt64)link.speed_mbps * 1000000ULL);
    IOLog("IO82574LController: %s mac %02x:%02x:%02x:%02x:%02x:%02x link %s %u Mbps %s duplex\n",
          _interface != NULL ? _interface->getName() : "net", _addr.bytes[0], _addr.bytes[1],
          _addr.bytes[2], _addr.bytes[3], _addr.bytes[4], _addr.bytes[5], link.up ? "up" : "down",
          (unsigned int)link.speed_mbps, link.full_duplex ? "full" : "half");
}

void IO82574LController::reportGone()
{
    IOLog("IO82574LController: the 82574L is gone\n");
    if (_timer != NULL)
        _timer->cancelTimeout();
    if (_started) {
        (void)e82574_stop(&_core);
        _started = false;
    }
    (void)setLinkStatus(kIONetworkLinkValid, NULL, 0);
}

void IO82574LController::interruptOccurred()
{
    uint32_t ev = e82574_interrupt(&_core);

    if ((ev & E82574_EV_GONE) != 0) {
        reportGone();
        return;
    }
    if ((ev & E82574_EV_TX) != 0)
        reclaimTx();
    if ((ev & (E82574_EV_RX | E82574_EV_ERROR)) != 0)
        receivePackets();
    if ((ev & (E82574_EV_LINK | E82574_EV_HANG)) != 0)
        updateLink(true);
}

void IO82574LController::timerFired()
{
    uint32_t ev;

    if (!_started)
        return;
    ev = e82574_watchdog(&_core);
    if ((ev & E82574_EV_GONE) != 0) {
        reportGone();
        return;
    }
    if ((ev & E82574_EV_HANG) != 0) {
        IOLog("IO82574LController: transmit hang, ring recovered\n");
        releaseTxPackets();
    }
    reclaimTx();
    receivePackets();
    updateLink(false);
    if (_timer != NULL)
        _timer->setTimeoutMS(kWatchdogMs);
}

bool IO82574LController::start(IOService *provider)
{
    const UInt64 page = 4096;
    OSDictionary *mediums;
    IONetworkMedium *med;
    int source = 0;
    int type = 0;
    bool messaged = false;

    if (!super::start(provider))
        return false;
    _pci = (IOPCIDevice *)provider;
    _pci->retain();
    _pci->setMemoryEnable(true);
    _pci->setBusLeadEnable(true);
    _bar = _pci->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0, kIOMapInhibitCache);
    if (_bar == NULL) {
        IOLog("IO82574LController: cannot map BAR0\n");
        return false;
    }
    _registers = (volatile UInt8 *)_bar->getVirtualAddress();
    memset(&_host, 0, sizeof(_host));
    _host.ctx = this;
    _host.read32 = &IO82574LController::hwRead32;
    _host.write32 = &IO82574LController::hwWrite32;
    _host.cfg_read32 = &IO82574LController::cfgRead32;
    _host.cfg_write32 = &IO82574LController::cfgWrite32;
    _host.dma_address = &IO82574LController::dmaAddress;
    _host.now_ms = &IO82574LController::nowMs;
    _host.delay_ms = &IO82574LController::delayMs;
    _host.dma_wmb = &IO82574LController::dmaWmb;
    _host.dma_rmb = &IO82574LController::dmaRmb;
    if (e82574_init(&_core, &_host) != E82574_OK) {
        IOLog("IO82574LController: e82574_init failed\n");
        return false;
    }
    if (!allocateDma()) {
        IOLog("IO82574LController: DMA memory allocation failed\n");
        return false;
    }
    _cursor = IOMbufNaturalMemoryCursor::withSpecification(0x10000, kMaxTxSegs);
    _workLoop = getWorkLoop();
    _timer = IOTimerEventSource::timerEventSource(
        this,
        OSMemberFunctionCast(IOTimerEventSource::Action, this, &IO82574LController::timerFired));
    if (_cursor == NULL || _workLoop == NULL || _timer == NULL ||
        _workLoop->addEventSource(_timer) != kIOReturnSuccess) {
        IOLog("IO82574LController: work loop setup failed\n");
        stop(provider);
        return false;
    }
    if (_pci->configureInterrupts(kIOInterruptTypePCIMessagedX, 1, 1) == kIOReturnSuccess) {
        for (int i = 0; _pci->getInterruptType(i, &type) == kIOReturnSuccess; i++) {
            if ((type & kIOInterruptTypePCIMessaged) != 0) {
                source = i;
                messaged = true;
                break;
            }
        }
    }
    if (!messaged)
        (void)_pci->configureInterrupts(kIOInterruptTypeLevel, 1, 1);
    _msix = messaged;
    if (_msix) {
        UInt8 capOff = 0;
        UInt32 cap = _pci->findPCICapability(kIOPCIMSIXCapability, &capOff);
        UInt32 tbl = cap != 0 ? _pci->configRead32((UInt8)(capOff + 4)) : 0;
        UInt8 tableBar = kIOPCIConfigBaseAddress0 + (UInt8)((tbl & 7u) << 2);
        _msixTableMap = cap != 0 ? _pci->mapDeviceMemoryWithRegister(tableBar) : NULL;
        if (_msixTableMap != NULL) {
            _msixTable = (volatile UInt32 *)((volatile UInt8 *)_msixTableMap->getVirtualAddress() +
                                             (tbl & ~7u));
            _host.msix_read32 = &IO82574LController::msixRead32;
            _host.msix_write32 = &IO82574LController::msixWrite32;
            UInt32 d0 = _msixTable[0];
            UInt32 d1 = _msixTable[1];
            UInt32 d2 = _msixTable[2];
            uint64_t addr = (uint64_t)d0 | ((uint64_t)d1 << 32);
            if (e82574_enable_msix(&_core, addr, d2) != E82574_OK)
                _msix = false;
        }
        else {
            _msix = false;
        }
    }
    _interrupt = IOInterruptEventSource::interruptEventSource(
        this,
        OSMemberFunctionCast(IOInterruptEventSource::Action, this,
                             &IO82574LController::interruptOccurred),
        _pci, source);
    if (_interrupt == NULL || _workLoop->addEventSource(_interrupt) != kIOReturnSuccess) {
        IOLog("IO82574LController: cannot register interrupt %d\n", source);
        stop(provider);
        return false;
    }
    mediums = OSDictionary::withCapacity(3);
    if (mediums != NULL) {
        med = IONetworkMedium::medium(kIOMediumEthernet1000BaseT, 1000000000ULL);
        if (med != NULL)
            IONetworkMedium::addMedium(mediums, med);
        med = IONetworkMedium::medium(kIOMediumEthernet100BaseTX, 100000000ULL);
        if (med != NULL)
            IONetworkMedium::addMedium(mediums, med);
        med = IONetworkMedium::medium(kIOMediumEthernet10BaseT, 10000000ULL);
        if (med != NULL)
            IONetworkMedium::addMedium(mediums, med);
        publishMediumDictionary(mediums);
        mediums->release();
    }
    (void)e82574_read_mac(&_core, _addr.bytes);
    if (!attachInterface(&_interface, true)) {
        IOLog("IO82574LController: cannot attach the interface\n");
        stop(provider);
        return false;
    }
    (void)page;
    registerService();
    return true;
}

void IO82574LController::stop(IOService *provider)
{
    disableHardware();
    if (_interface != NULL) {
        detachInterface(_interface, true);
        _interface->release();
        _interface = NULL;
    }
    if (_interrupt != NULL) {
        _interrupt->disable();
        if (_workLoop != NULL)
            _workLoop->removeEventSource(_interrupt);
        _interrupt->release();
        _interrupt = NULL;
    }
    if (_timer != NULL) {
        _timer->cancelTimeout();
        if (_workLoop != NULL)
            _workLoop->removeEventSource(_timer);
        _timer->release();
        _timer = NULL;
    }
    if (_workLoop != NULL) {
        _workLoop->release();
        _workLoop = NULL;
    }
    releaseTxPackets();
    releaseDma();
    if (_bar != NULL) {
        _bar->release();
        _bar = NULL;
        _registers = NULL;
    }
    if (_msixTableMap != NULL) {
        _msixTableMap->release();
        _msixTableMap = NULL;
        _msixTable = NULL;
    }
    if (_pci != NULL) {
        _pci->setBusLeadEnable(false);
        super::stop(provider);
        _pci->release();
        _pci = NULL;
    }
    else {
        super::stop(provider);
    }
}

/* --- Interface enable/disable --- */

IOReturn IO82574LController::enable(IONetworkInterface *interface)
{
    (void)interface;
    _enabled = true;
    return enableHardware();
}

IOReturn IO82574LController::disable(IONetworkInterface *interface)
{
    (void)interface;
    _enabled = false;
    disableHardware();
    return kIOReturnSuccess;
}

/* --- Ethernet controller methods --- */

IONetworkInterface *IO82574LController::createInterface()
{
    return super::createInterface();
}

IOReturn IO82574LController::getHardwareAddress(void *addr, UInt32 *inOutAddrBytes)
{
    if (addr == NULL || inOutAddrBytes == NULL)
        return kIOReturnBadArgument;
    if (*inOutAddrBytes < 6) {
        *inOutAddrBytes = 6;
        return kIOReturnNoSpace;
    }
    e82574_read_mac(&_core, (uint8_t *)addr);
    *inOutAddrBytes = 6;
    return kIOReturnSuccess;
}

IOReturn IO82574LController::setHardwareAddress(const void *addr, UInt32 addrBytes)
{
    if (addr == NULL || addrBytes != 6)
        return kIOReturnBadArgument;
    if (e82574_set_mac(&_core, (const uint8_t *)addr) != E82574_OK)
        return kIOReturnBadArgument;
    memcpy(_addr.bytes, addr, 6);
    return kIOReturnSuccess;
}

IOReturn IO82574LController::getHardwareAddress(IOEthernetAddress *addrP)
{
    if (addrP == NULL)
        return kIOReturnBadArgument;
    *addrP = _addr;
    return kIOReturnSuccess;
}

IOReturn IO82574LController::getMaxPacketSize(UInt32 *maxSize) const
{
    if (maxSize == NULL)
        return kIOReturnBadArgument;
    *maxSize = 1518;
    return kIOReturnSuccess;
}

IOReturn IO82574LController::getMinPacketSize(UInt32 *minSize) const
{
    if (minSize == NULL)
        return kIOReturnBadArgument;
    *minSize = 60;
    return kIOReturnSuccess;
}

IOReturn IO82574LController::getPacketFilters(const OSSymbol *group, UInt32 *filters) const
{
    if (group != gIONetworkFilterGroup)
        return kIOReturnUnsupported;
    if (filters == NULL)
        return kIOReturnBadArgument;
    *filters = kIOPacketFilterUnicast | kIOPacketFilterBroadcast | kIOPacketFilterMulticast |
               kIOPacketFilterMulticastAll | kIOPacketFilterPromiscuous;
    return kIOReturnSuccess;
}

IOReturn IO82574LController::setMulticastMode(bool active)
{
    if (!_started)
        return kIOReturnSuccess;
    return e82574_set_all_multicast(&_core, active) == E82574_OK ? kIOReturnSuccess
                                                                 : kIOReturnIOError;
}

IOReturn IO82574LController::setMulticastList(IOEthernetAddress *addrs, UInt32 count)
{
    uint8_t macs[16][6];
    UInt32 i;
    UInt32 n = 0;

    if (count > 16) {
        (void)e82574_set_all_multicast(&_core, true);
        return kIOReturnSuccess;
    }
    for (i = 0; i < count; i++) {
        macs[n][0] = addrs[i].bytes[0];
        macs[n][1] = addrs[i].bytes[1];
        macs[n][2] = addrs[i].bytes[2];
        macs[n][3] = addrs[i].bytes[3];
        macs[n][4] = addrs[i].bytes[4];
        macs[n][5] = addrs[i].bytes[5];
        n++;
    }
    if (!_started)
        return kIOReturnSuccess;
    return e82574_set_multicast(&_core, macs, n) == E82574_OK ? kIOReturnSuccess : kIOReturnIOError;
}

IOReturn IO82574LController::setPromiscuousMode(bool active)
{
    if (!_started)
        return kIOReturnSuccess;
    return e82574_set_promiscuous(&_core, active) == E82574_OK ? kIOReturnSuccess
                                                               : kIOReturnIOError;
}

/* --- Transmit path --- */

UInt32 IO82574LController::outputPacket(mbuf_t m, void *param)
{
    struct IOPhysicalSegment segments[kMaxTxSegs];
    struct e82574_tx_seg segs[kMaxTxSegs];
    struct e82574_tx_pkt pkt;
    UInt32 len;
    UInt32 n;
    UInt32 i;
    UInt32 first = 0;
    int err;

    (void)param;
    if (m == NULL)
        return kIOReturnOutputDropped;
    if (!_started || _interface == NULL) {
        freePacket(m);
        return kIOReturnOutputDropped;
    }
    len = (mbuf_flags(m) & MBUF_PKTHDR) != 0 ? (UInt32)mbuf_pkthdr_len(m) : (UInt32)mbuf_len(m);
    if (len < 14 || len > 1522) {
        freePacket(m);
        return kIOReturnOutputDropped;
    }
    n = _cursor->getPhysicalSegments(m, segments, kMaxTxSegs);
    if (n == 0 || n > kMaxTxSegs) {
        freePacket(m);
        return kIOReturnOutputDropped;
    }
    for (i = 0; i < n; i++) {
        segs[i].paddr = segments[i].location;
        segs[i].len = segments[i].length;
    }
    memset(&pkt, 0, sizeof(pkt));
    pkt.segs = segs;
    pkt.nsegs = n;
    reclaimTx();
    err = e82574_tx_submit(&_core, &pkt, &first);
    if (err == E82574_ERR_NOSPC) {
        reclaimTx();
        err = e82574_tx_submit(&_core, &pkt, &first);
        if (err == E82574_ERR_NOSPC)
            return kIOReturnOutputStall;
    }
    if (err != E82574_OK) {
        freePacket(m);
        return kIOReturnOutputDropped;
    }
    _txMb[_txTail] = m;
    _txDescsUsed[_txTail] =
        n + ((pkt.flags & (E82574_TX_F_IPV4_CSUM | E82574_TX_F_L4_CSUM)) != 0 ? 1u : 0u);
    _txTail = (_txTail + 1) & (UInt32)(kTxDescs - 1);
    reclaimTx();
    return kIOReturnOutputSuccess;
}
