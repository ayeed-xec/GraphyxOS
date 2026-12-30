/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "IO82574LController.h"

#include <kern/clock.h>
#include <sys/mbuf.h>

#define super IOEthernetController

OSDefineMetaClassAndStructors(IO82574LController, IOEthernetController)

    static const struct {
    IOMediumType type;
    UInt16 mbps;
    bool full;
} kMedia[] = {
    {kIOMediumEthernetAuto, 0, false},
    {kIOMediumEthernet10BaseT | kIOMediumOptionHalfDuplex, 10, false},
    {kIOMediumEthernet10BaseT | kIOMediumOptionFullDuplex, 10, true},
    {kIOMediumEthernet100BaseTX | kIOMediumOptionHalfDuplex, 100, false},
    {kIOMediumEthernet100BaseTX | kIOMediumOptionFullDuplex, 100, true},
    {kIOMediumEthernet1000BaseT | kIOMediumOptionFullDuplex, 1000, true},
};

/* What the core asks of its host. */

uint32_t IO82574LController::read32(void *context, uint32_t offset)
{
    IO82574LController *self = (IO82574LController *)context;

    return *(volatile uint32_t *)(self->_registers + offset);
}

void IO82574LController::write32(void *context, uint32_t offset, uint32_t value)
{
    IO82574LController *self = (IO82574LController *)context;

    *(volatile uint32_t *)(self->_registers + offset) = value;
}

uint32_t IO82574LController::nowMs(void *)
{
    uint64_t now, ns;

    clock_get_uptime(&now);
    absolutetime_to_nanoseconds(now, &ns);
    return (uint32_t)(ns / NSEC_PER_MSEC);
}

void IO82574LController::delayMs(void *, uint32_t ms)
{
    IOSleep(ms);
}

/*
 * What the CPU wrote is there for the card before it hears of it, and what the CPU
 * read of a buffer was read before the card gets the buffer back.
 */
void IO82574LController::publishMemory(void *)
{
#if defined(__arm64__)
    __asm__ volatile("dmb osh" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_RELEASE);
#endif
}

/* What a descriptor says is read after its done bit. */
void IO82574LController::observeMemory(void *)
{
#if defined(__arm64__)
    __asm__ volatile("dmb oshld" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
#endif
}

/* Start and stop. */

bool IO82574LController::createWorkLoop()
{
    _loop = IOWorkLoop::workLoop();
    return _loop != NULL;
}

IOWorkLoop *IO82574LController::getWorkLoop() const
{
    return _loop;
}

IOOutputQueue *IO82574LController::createOutputQueue()
{
    return IOGatedOutputQueue::withTarget(this, _loop, kQueuePackets);
}

/* The PCI family made the message interrupts and owns their table (ADR-201). */
bool IO82574LController::findMessageInterrupt(int *source, bool *msix)
{
    int type;

    for (int i = 0; _pci->getInterruptType(i, &type) == kIOReturnSuccess; i++) {
        if (type & kIOInterruptTypePCIMessaged) {
            *source = i;
            *msix = (type & kIOInterruptTypePCIMessagedX) != 0;
            return true;
        }
    }
    return false;
}

bool IO82574LController::setUpMemory()
{
    static const IOOptionBits options =
        kIODirectionInOut | kIOMemoryPhysicallyContiguous | kIOMemoryMapperNone;
    /* The card reaches 64 bits. Rings and buffers start on a page. */
    const mach_vm_address_t mask = ~(mach_vm_address_t)PAGE_MASK;

    _rxRing =
        IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, options, kRxDescs * 16, mask);
    _txRing =
        IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, options, kTxDescs * 16, mask);
    _rxMemory = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task, options, kRxDescs * E82574_RX_BUF_SIZE, mask);
    _cursor = IOMbufNaturalMemoryCursor::withSpecification(E82574_FRAME_MAX, kTxSegments);
    if (!_rxRing || !_txRing || !_rxMemory || !_cursor)
        return false;

    _config.rx_ring.vaddr = _rxRing->getBytesNoCopy();
    _config.rx_ring.paddr = _rxRing->getPhysicalSegment(0, NULL, 0);
    _config.rx_ring.bytes = _rxRing->getLength();
    _config.tx_ring.vaddr = _txRing->getBytesNoCopy();
    _config.tx_ring.paddr = _txRing->getPhysicalSegment(0, NULL, 0);
    _config.tx_ring.bytes = _txRing->getLength();
    _config.rx_descs = kRxDescs;
    _config.tx_descs = kTxDescs;
    _config.rx_buf_size = E82574_RX_BUF_SIZE;
    _config.rx_bufs = _rxBufs;
    for (UInt32 i = 0; i < kRxDescs; i++) {
        IOByteCount offset = i * E82574_RX_BUF_SIZE;

        _rxBufs[i].vaddr = (UInt8 *)_rxMemory->getBytesNoCopy() + offset;
        _rxBufs[i].paddr = _rxMemory->getPhysicalSegment(offset, NULL, 0);
        _rxBufs[i].len = E82574_RX_BUF_SIZE;
    }
    return true;
}

bool IO82574LController::setUpCard()
{
    struct e82574_host host = {};
    int error;

    _pci->setMemoryEnable(true);
    _pci->setBusLeadEnable(true);
    _bar = _pci->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0, kIOMapInhibitCache);
    if (!_bar) {
        IOLog("IO82574LController: cannot map the registers\n");
        return false;
    }
    _registers = (volatile UInt8 *)_bar->getVirtualAddress();
    host.ctx = this;
    host.read32 = read32;
    host.write32 = write32;
    host.now_ms = nowMs;
    host.delay_ms = delayMs;
    host.dma_wmb = publishMemory;
    host.dma_rmb = observeMemory;
    error = e82574_init(&_core, &host);
    if (error == E82574_OK)
        error = e82574_reset(&_core);
    if (error != E82574_OK) {
        IOLog("IO82574LController: the card does not reset (%d)\n", error);
        return false;
    }
    return true;
}

bool IO82574LController::setUpEvents()
{
    bool msix = false;
    int source = 0;

    if (!findMessageInterrupt(&source, &msix)) {
        IOLog("IO82574LController: no message interrupts\n");
        return false;
    }
    _interrupt = IOInterruptEventSource::interruptEventSource(
        this,
        OSMemberFunctionCast(IOInterruptEventSource::Action, this,
                             &IO82574LController::interruptOccurred),
        _pci, source);
    if (!_interrupt || _loop->addEventSource(_interrupt) != kIOReturnSuccess) {
        IOLog("IO82574LController: cannot register interrupt %d\n", source);
        return false;
    }
    _timer = IOTimerEventSource::timerEventSource(
        this,
        OSMemberFunctionCast(IOTimerEventSource::Action, this, &IO82574LController::timerFired));
    if (!_timer || _loop->addEventSource(_timer) != kIOReturnSuccess)
        return false;
    return e82574_set_msix(&_core, msix) == E82574_OK &&
           e82574_set_moderation(&_core, kModeration, 0) == E82574_OK;
}

bool IO82574LController::publishMedia()
{
    OSDictionary *media = OSDictionary::withCapacity(sizeof(kMedia) / sizeof(kMedia[0]));
    bool ok = media != NULL;

    for (size_t i = 0; ok && i < sizeof(kMedia) / sizeof(kMedia[0]); i++) {
        IONetworkMedium *medium =
            IONetworkMedium::medium(kMedia[i].type, kMedia[i].mbps * 1000000ULL);

        ok = medium && IONetworkMedium::addMedium(media, medium);
        OSSafeReleaseNULL(medium);
    }
    /* The card always negotiates. */
    ok = ok && publishMediumDictionary(media) &&
         setSelectedMedium(IONetworkMedium::getMediumWithType(media, kIOMediumEthernetAuto));
    OSSafeReleaseNULL(media);
    return ok;
}

bool IO82574LController::start(IOService *provider)
{
    IONetworkInterface *interface = NULL;

    if (!super::start(provider))
        return false;
    _pci = OSDynamicCast(IOPCIDevice, provider);
    if (!_pci) {
        super::stop(provider);
        return false;
    }
    _pci->retain();
    if (!setUpCard() || !setUpMemory() || !setUpEvents() || !publishMedia() ||
        !attachInterface(&interface, false)) {
        IOLog("IO82574LController: the driver does not start\n");
        stop(provider);
        return false;
    }
    _ethernet = OSDynamicCast(IOEthernetInterface, interface);
    if (!_ethernet) {
        OSSafeReleaseNULL(interface);
        stop(provider);
        return false;
    }
    _interrupt->enable();
    if (getCommandGate()->runAction(OSMemberFunctionCast(
            IOCommandGate::Action, this, &IO82574LController::watchLink)) != kIOReturnSuccess) {
        IOLog("IO82574LController: the link does not start\n");
        stop(provider);
        return false;
    }
    _ethernet->registerService();
    registerService();
    return true;
}

IOReturn IO82574LController::watchLink()
{
    if (e82574_irq_enable(&_core, true) != E82574_OK || e82574_link_start(&_core) != E82574_OK)
        return kIOReturnIOError;
    updateLink(true);
    return kIOReturnSuccess;
}

/* The card is silent and leaves memory alone after this. */
IOReturn IO82574LController::quiesce()
{
    (void)e82574_irq_enable(&_core, false);
    (void)e82574_stop(&_core);
    (void)e82574_reset(&_core);
    return kIOReturnSuccess;
}

void IO82574LController::stop(IOService *provider)
{
    if (_ethernet) {
        /* This closes the interface, and so calls disable(). */
        detachInterface(_ethernet, true);
        OSSafeReleaseNULL(_ethernet);
    }
    _stats = NULL;
    if (_timer) {
        _timer->cancelTimeout();
        _loop->removeEventSource(_timer);
        OSSafeReleaseNULL(_timer);
    }
    if (_registers) {
        getCommandGate()->runAction(
            OSMemberFunctionCast(IOCommandGate::Action, this, &IO82574LController::quiesce));
    }
    if (_interrupt) {
        _interrupt->disable();
        _loop->removeEventSource(_interrupt);
        OSSafeReleaseNULL(_interrupt);
    }
    if (_pci)
        _pci->setBusLeadEnable(false);
    super::stop(provider);
}

void IO82574LController::free()
{
    OSSafeReleaseNULL(_cursor);
    OSSafeReleaseNULL(_rxRing);
    OSSafeReleaseNULL(_txRing);
    OSSafeReleaseNULL(_rxMemory);
    OSSafeReleaseNULL(_bar);
    OSSafeReleaseNULL(_pci);
    OSSafeReleaseNULL(_loop);
    super::free();
}

/* The interface. */

bool IO82574LController::configureInterface(IONetworkInterface *interface)
{
    IONetworkData *data;

    if (!super::configureInterface(interface))
        return false;
    data = interface->getParameter(kIONetworkStatsKey);
    _stats = data ? (IONetworkStats *)data->getBuffer() : NULL;
    return _stats != NULL;
}

const OSString *IO82574LController::newVendorString() const
{
    return OSString::withCString("Intel");
}

const OSString *IO82574LController::newModelString() const
{
    return OSString::withCString("82574L");
}

IOReturn IO82574LController::enable(IONetworkInterface *)
{
    int error;

    if (_running)
        return kIOReturnSuccess;
    error = e82574_start(&_core, &_config);
    if (error != E82574_OK) {
        IOLog("IO82574LController: the rings do not start (%d)\n", error);
        return error == E82574_ERR_NODEV ? kIOReturnNoDevice : kIOReturnIOError;
    }
    _running = true;
    updateLink(false);
    _timer->setTimeoutMS(kWatchdogMs);
    getOutputQueue()->setCapacity(kQueuePackets);
    getOutputQueue()->start();
    return kIOReturnSuccess;
}

IOReturn IO82574LController::disable(IONetworkInterface *)
{
    if (!_running)
        return kIOReturnSuccess;
    getOutputQueue()->stop();
    getOutputQueue()->setCapacity(0);
    getOutputQueue()->flush();
    _timer->cancelTimeout();
    _running = false;
    (void)e82574_stop(&_core);
    /* Only a reset is sure to end what the card does in memory. */
    if (e82574_reset(&_core) == E82574_OK)
        (void)e82574_link_start(&_core);
    dropPackets();
    updateErrors();
    updateLink(false);
    return kIOReturnSuccess;
}

IOReturn IO82574LController::getHardwareAddress(IOEthernetAddress *address)
{
    e82574_read_mac(&_core, address->bytes);
    return kIOReturnSuccess;
}

IOReturn IO82574LController::setHardwareAddress(const IOEthernetAddress *address)
{
    int error = e82574_set_mac(&_core, address->bytes);

    if (error == E82574_OK)
        memcpy(_config.mac, address->bytes, sizeof(_config.mac));
    return error == E82574_OK          ? kIOReturnSuccess
           : error == E82574_ERR_INVAL ? kIOReturnBadArgument
                                       : kIOReturnNoDevice;
}

/* The core keeps the filters, also while the rings do not run. */

IOReturn IO82574LController::getPacketFilters(const OSSymbol *group, UInt32 *filters) const
{
    IOReturn result = super::getPacketFilters(group, filters);

    if (result == kIOReturnSuccess && group == gIONetworkFilterGroup)
        *filters |= kIOPacketFilterMulticastAll;
    return result;
}

IOReturn IO82574LController::enablePacketFilter(const OSSymbol *group, UInt32 filter,
                                                UInt32 enabled, IOOptionBits options)
{
    if (group == gIONetworkFilterGroup && filter == kIOPacketFilterMulticastAll)
        return e82574_set_all_multicast(&_core, true) == E82574_OK ? kIOReturnSuccess
                                                                   : kIOReturnNoDevice;
    return super::enablePacketFilter(group, filter, enabled, options);
}

IOReturn IO82574LController::disablePacketFilter(const OSSymbol *group, UInt32 filter,
                                                 UInt32 enabled, IOOptionBits options)
{
    if (group == gIONetworkFilterGroup && filter == kIOPacketFilterMulticastAll)
        return e82574_set_all_multicast(&_core, false) == E82574_OK ? kIOReturnSuccess
                                                                    : kIOReturnNoDevice;
    return super::disablePacketFilter(group, filter, enabled, options);
}

/* The list says what is received; with the mode off it is empty. */
IOReturn IO82574LController::setMulticastMode(bool active)
{
    return active ? kIOReturnSuccess : setMulticastList(NULL, 0);
}

IOReturn IO82574LController::setMulticastList(IOEthernetAddress *addresses, UInt32 count)
{
    int error = e82574_set_multicast(&_core, (const uint8_t(*)[6])addresses, count);

    return error == E82574_OK          ? kIOReturnSuccess
           : error == E82574_ERR_INVAL ? kIOReturnNoResources
                                       : kIOReturnNoDevice;
}

IOReturn IO82574LController::setPromiscuousMode(bool active)
{
    return e82574_set_promiscuous(&_core, active) == E82574_OK ? kIOReturnSuccess
                                                               : kIOReturnNoDevice;
}

/* Events, on the work loop. */

void IO82574LController::interruptOccurred(IOInterruptEventSource *, int)
{
    uint32_t events = e82574_interrupt(&_core);

    if (events & E82574_EV_GONE) {
        cardIsGone();
        return;
    }
    if (_running) {
        if (events & (E82574_EV_RX | E82574_EV_ERROR))
            receivePackets();
        if (events & E82574_EV_TX)
            reclaimPackets();
    }
    if (events & E82574_EV_LINK)
        updateLink(true);
    if (events & E82574_EV_ERROR)
        updateErrors();
}

void IO82574LController::timerFired(IOTimerEventSource *)
{
    uint32_t events;

    if (!_running)
        return;
    reclaimPackets();
    events = e82574_watchdog(&_core);
    if (events & E82574_EV_GONE) {
        cardIsGone();
        return;
    }
    if (events & E82574_EV_HANG) {
        IOLog("IO82574LController: sending hung, the card was reset\n");
        dropPackets();
        getOutputQueue()->service();
    }
    updateErrors();
    _timer->setTimeoutMS(kWatchdogMs);
}

void IO82574LController::updateLink(bool report)
{
    struct e82574_link link;
    IONetworkMedium *medium = NULL;
    UInt32 status = kIONetworkLinkValid;

    if (e82574_link_read(&_core, &link) != E82574_OK)
        return;
    if (!report && link.up == _link.up && link.full_duplex == _link.full_duplex &&
        link.speed_mbps == _link.speed_mbps)
        return;
    _link = link;
    if (link.up) {
        status |= kIONetworkLinkActive;
        for (size_t i = 1; i < sizeof(kMedia) / sizeof(kMedia[0]); i++) {
            if (kMedia[i].mbps == link.speed_mbps && kMedia[i].full == link.full_duplex)
                medium = IONetworkMedium::getMediumWithType(getMediumDictionary(), kMedia[i].type);
        }
    }
    setLinkStatus(status, medium, link.up ? link.speed_mbps * 1000000ULL : 0);
    if (link.up)
        IOLog("IO82574LController: %02x:%02x:%02x:%02x:%02x:%02x: link up, %u Mbps, %s duplex\n",
              _core.mac[0], _core.mac[1], _core.mac[2], _core.mac[3], _core.mac[4], _core.mac[5],
              link.speed_mbps, link.full_duplex ? "full" : "half");
    else
        IOLog("IO82574LController: %02x:%02x:%02x:%02x:%02x:%02x: link down\n", _core.mac[0],
              _core.mac[1], _core.mac[2], _core.mac[3], _core.mac[4], _core.mac[5]);
}

void IO82574LController::updateErrors()
{
    const struct e82574_stats *now = e82574_stats(&_core);

    if (_stats) {
        _stats->inputErrors += (UInt32)((now->rx_dropped - _seen.rx_dropped) +
                                        (now->rx_overflows - _seen.rx_overflows));
    }
    _seen = *now;
}

void IO82574LController::cardIsGone()
{
    IOLog("IO82574LController: the card is gone\n");
    _timer->cancelTimeout();
    getOutputQueue()->stop();
    dropPackets();
    setLinkStatus(kIONetworkLinkValid);
}

/* Packets. */

void IO82574LController::receivePackets()
{
    struct e82574_rx frame;
    UInt32 queued = 0;

    while (e82574_rx_pop(&_core, &frame) == E82574_OK) {
        /* Two bytes more, so that what follows the Ethernet header is aligned. */
        mbuf_t packet = allocatePacket(frame.len + 2);

        if (packet && mbuf_setdata(packet, (UInt8 *)mbuf_data(packet) + 2, frame.len) == 0) {
            memcpy(mbuf_data(packet), frame.data, frame.len);
            _ethernet->inputPacket(packet, frame.len, IONetworkInterface::kInputOptionQueuePacket);
            _stats->inputPackets++;
            queued++;
        }
        else {
            if (packet)
                freePacket(packet);
            _stats->inputErrors++;
        }
        (void)e82574_rx_release(&_core, &frame);
        if (queued == kInputBatch) {
            _ethernet->flushInputQueue();
            queued = 0;
        }
    }
    if (queued)
        _ethernet->flushInputQueue();
}

UInt32 IO82574LController::outputPacket(mbuf_t packet, void *)
{
    struct IOPhysicalSegment segments[kTxSegments];
    struct e82574_tx_seg parts[kTxSegments];
    struct e82574_tx_pkt frame = {};
    uint32_t space = 0;
    UInt32 count;
    int error;

    /* Nothing is mapped, so nothing is undone, for a packet that has to wait. */
    if (e82574_tx_space(&_core, &space) == E82574_OK && _running && space < kTxSegments) {
        reclaimPackets();
        (void)e82574_tx_space(&_core, &space);
        if (space < kTxSegments)
            return kIOReturnOutputStall;
    }
    count = _running ? _cursor->getPhysicalSegmentsWithCoalesce(packet, segments) : 0;
    for (UInt32 i = 0; i < count; i++) {
        parts[i].paddr = segments[i].location;
        parts[i].len = (uint32_t)segments[i].length;
    }
    frame.segs = parts;
    frame.nsegs = count;
    error = count ? e82574_tx_submit(&_core, &frame, NULL) : E82574_ERR_INVAL;
    if (error != E82574_OK) {
        if (_stats)
            _stats->outputErrors++;
        freePacket(packet);
        return kIOReturnOutputDropped;
    }
    _tx[_txNext].packet = packet;
    _tx[_txNext].descs = count;
    _txNext = (_txNext + 1) & (kTxDescs - 1);
    return kIOReturnOutputSuccess;
}

void IO82574LController::reclaimPackets()
{
    uint32_t descs = 0;

    /* The core counts whole packets. */
    if (e82574_tx_clean(&_core, &descs) != E82574_OK || descs == 0)
        return;
    while (descs != 0 && _txFirst != _txNext) {
        TxPacket *done = &_tx[_txFirst];

        descs -= done->descs;
        freePacket(done->packet);
        done->packet = NULL;
        _txFirst = (_txFirst + 1) & (kTxDescs - 1);
        _stats->outputPackets++;
    }
    getOutputQueue()->service(IOBasicOutputQueue::kServiceAsync);
}

/* The packets of a ring that was reset. */
void IO82574LController::dropPackets()
{
    while (_txFirst != _txNext) {
        freePacket(_tx[_txFirst].packet);
        _tx[_txFirst].packet = NULL;
        _txFirst = (_txFirst + 1) & (kTxDescs - 1);
        if (_stats)
            _stats->outputErrors++;
    }
}

extern "C" kern_return_t IO82574L_start(struct kmod_info *, void *);
extern "C" kern_return_t IO82574L_stop(struct kmod_info *, void *);

extern "C" kern_return_t IO82574L_start(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}

extern "C" kern_return_t IO82574L_stop(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}
