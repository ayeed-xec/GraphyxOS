/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IOLib.h>
#include <IOKit/usb/IOUSBRootHubDevice.h>
#include <IOKit/usb/USBHub.h>
#include <libkern/OSByteOrder.h>
#include <mach/kmod.h>

#include "AppleUSBXHCI.h"

#define super IOUSBControllerV3
OSDefineMetaClassAndStructors(AppleUSBXHCI, IOUSBControllerV3);

static uint64_t milliseconds(void)
{
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000;
}

static uint32_t speedOf(uint32_t familySpeed)
{
    switch (familySpeed) {
    case kUSBDeviceSpeedLow:
        return XHCI_SPEED_LOW;
    case kUSBDeviceSpeedFull:
        return XHCI_SPEED_FULL;
    case kUSBDeviceSpeedHigh:
        return XHCI_SPEED_HIGH;
    default:
        return XHCI_SPEED_SUPER;
    }
}

static IOReturn resultOf(int code)
{
    switch (code) {
    case XHCI_CC_SUCCESS:
        return kIOReturnSuccess;
    case XHCI_CC_RESOURCE:
        return kIOReturnNoResources;
    case XHCI_CC_BANDWIDTH:
        return kIOReturnNoBandwidth;
    default:
        return kIOReturnNotResponding;
    }
}

/* --- The machine, for xhci.c --- */

uint32_t AppleUSBXHCI::readRegister(void *context, uint32_t offset)
{
    return *(volatile uint32_t *)(((AppleUSBXHCI *)context)->_registers + offset);
}

void AppleUSBXHCI::writeRegister(void *context, uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(((AppleUSBXHCI *)context)->_registers + offset) = value;
}

/* Others may use the gate meanwhile: the interrupt, and who brings a transfer. */
void AppleUSBXHCI::waitMilliseconds(void *context, uint32_t ms)
{
    AppleUSBXHCI *me = (AppleUSBXHCI *)context;
    AbsoluteTime deadline;

    clock_interval_to_deadline(ms, kMillisecondScale, &deadline);
    me->_commandGate->commandSleep(&me->_xhci, deadline, THREAD_UNINT);
}

void AppleUSBXHCI::reachMemory(void *context, bool on)
{
    AppleUSBXHCI *me = (AppleUSBXHCI *)context;

    me->_device->setBusLeadEnable(on);
    /* The answer to a read comes after the writes the controller had sent before it (PCI Express
       2.4.1). */
    (void)me->_device->configRead16(kIOPCIConfigCommand);
}

void *AppleUSBXHCI::allocatePage(void *context, uint64_t *bus)
{
    AppleUSBXHCI *me = (AppleUSBXHCI *)context;
    const uint64_t reach = me->_xhci.wide ? ~0ull : 0xffffffffull;
    Page *page = (Page *)IOMalloc(sizeof(Page));

    if (!page)
        return NULL;
    page->memory = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous | kIOMemoryMapperNone, 4096,
        reach & ~0xfffull);
    if (!page->memory) {
        IOFree(page, sizeof(Page));
        return NULL;
    }
    bzero(page->memory->getBytesNoCopy(), 4096);
    *bus = page->memory->getPhysicalSegment(0, NULL, 0);
    page->next = me->_pages;
    me->_pages = page;
    return page->memory->getBytesNoCopy();
}

void AppleUSBXHCI::freePage(void *context, void *memory, uint64_t)
{
    AppleUSBXHCI *me = (AppleUSBXHCI *)context;

    for (Page **at = &me->_pages; *at; at = &(*at)->next) {
        Page *page = *at;
        if (page->memory->getBytesNoCopy() == memory) {
            *at = page->next;
            page->memory->release();
            IOFree(page, sizeof(Page));
            return;
        }
    }
}

void *AppleUSBXHCI::allocate(void *, size_t size)
{
    void *memory = IOMalloc(size);

    if (memory)
        bzero(memory, size);
    return memory;
}

void AppleUSBXHCI::release(void *, void *memory, size_t size)
{
    IOFree(memory, size);
}

void AppleUSBXHCI::transferDone(void *context, void *cookie, enum xhci_result result, uint32_t done)
{
    AppleUSBXHCI *me = (AppleUSBXHCI *)context;
    Request *request = (Request *)cookie;

    me->take(&me->_active, request);
    request->moved = done;
    switch (result) {
    case XHCI_DONE:
        request->result = kIOReturnSuccess;
        break;
    case XHCI_STALLED:
        request->result = kIOUSBPipeStalled;
        break;
    case XHCI_BABBLED:
        request->result = kIOReturnOverrun;
        break;
    case XHCI_ABORTED:
        request->result = me->_endedAs;
        break;
    case XHCI_FAILED:
        /* The family asks the hub between to drop what it still has of the device (USB 2 11.17.5).
         */
        request->result = request->split ? kIOUSBHighSpeedSplitError : kIOReturnNotResponding;
        break;
    case XHCI_LOST:
        request->result = kIOReturnNotResponding;
        break;
    }
    me->append(&me->_ended, request);
    /* The next one on the endpoint is first in line from now on. */
    for (Request *next = me->_active.first; next; next = next->next) {
        if (next->slot == request->slot && next->index == request->index) {
            next->started = milliseconds();
            break;
        }
    }
    me->signal();
}

void AppleUSBXHCI::portChanged(void *context, uint32_t)
{
    AppleUSBXHCI *me = (AppleUSBXHCI *)context;

    me->_portsChanged = true;
    me->signal();
}

/* --- Starting and stopping --- */

bool AppleUSBXHCI::init(OSDictionary *properties)
{
    if (!super::init(properties))
        return false;
    /* The family asks for two root hubs where the speed of the controller is this one. */
    _controllerSpeed = kUSBDeviceSpeedSuper;
    return true;
}

/* Has the work loop run deliver(). */
void AppleUSBXHCI::signal(void)
{
    if (_answers)
        _answers->interruptOccurred(NULL, NULL, 0);
}

/* Sleeps until `event`, and is counted: finalizeGated() lets nobody sleep on in here. */
void AppleUSBXHCI::rest(void *event)
{
    _resting++;
    _commandGate->commandSleep(event, THREAD_UNINT);
    if (--_resting == 0)
        _commandGate->commandWakeup(&_resting);
}

/* One call at a time may wait for the controller. The others wait for it here. */
void AppleUSBXHCI::enter(void)
{
    while (_entered)
        rest(&_entered);
    _entered = true;
}

void AppleUSBXHCI::leave(void)
{
    _entered = false;
    _commandGate->commandWakeup(&_entered, true);
}

/* The first source that is a message: the controller has no line to share. */
bool AppleUSBXHCI::findInterrupt(int *source)
{
    int type;

    for (int i = 0; _device->getInterruptType(i, &type) == kIOReturnSuccess; i++) {
        if (type & kIOInterruptTypePCIMessaged) {
            *source = i;
            return true;
        }
    }
    return false;
}

struct xhci_host AppleUSBXHCI::host(void)
{
    struct xhci_host host;

    host.context = this;
    host.read32 = readRegister;
    host.write32 = writeRegister;
    host.wait_ms = waitMilliseconds;
    host.reach_memory = reachMemory;
    host.page_alloc = allocatePage;
    host.page_free = freePage;
    host.alloc = allocate;
    host.free = release;
    host.transfer_done = transferDone;
    host.port_changed = portChanged;
    return host;
}

/* Who owns the gate and `_entered` starts the controller with empty tables. */
bool AppleUSBXHCI::bringUp(void)
{
    const struct xhci_host calls = host();

    _ready = xhci_init(&_xhci, &calls, (uint32_t)_map->getLength());
    /* A controller that is gone has no ports to say so with: the hubs keep those they had. */
    if (_ready)
        xhci_devices_init(&_devices, &_xhci);
    if (_ready && !xhci_start(&_xhci)) {
        xhci_stop(&_xhci);
        _ready = false;
    }
    _lastFrame = 0;
    _portsChanged = true;
    return _ready;
}

void AppleUSBXHCI::takeDown(void)
{
    if (_ready)
        xhci_stop(&_xhci);
    _ready = false;
    xhci_devices_forget(&_devices);
    _vanished[0] = _vanished[1] = 0xfffe;
}

IOReturn AppleUSBXHCI::UIMInitialize(IOService *)
{
    const struct xhci_host calls = host();
    int source;

    _device->setMemoryEnable(true);
    _map = _device->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0, kIOMapInhibitCache);
    if (!_map || _map->getLength() > UINT32_MAX) {
        IOLog("AppleUSBXHCI: no registers\n");
        return kIOReturnNoResources;
    }
    _registers = (volatile uint8_t *)_map->getVirtualAddress();
    if (!xhci_init(&_xhci, &calls, (uint32_t)_map->getLength())) {
        IOLog("AppleUSBXHCI: this controller is not supported\n");
        releaseAll();
        return kIOReturnUnsupported;
    }
    xhci_devices_init(&_devices, &_xhci);
    _answers = IOInterruptEventSource::interruptEventSource(
        this,
        OSMemberFunctionCast(IOInterruptEventSource::Action, this, &AppleUSBXHCI::answersWaiting));
    if (findInterrupt(&source)) {
        _interrupt = IOInterruptEventSource::interruptEventSource(
            this,
            OSMemberFunctionCast(IOInterruptEventSource::Action, this,
                                 &AppleUSBXHCI::interruptOccurred),
            _device, source);
    }
    if (!_answers || !_interrupt || _workLoop->addEventSource(_answers) != kIOReturnSuccess ||
        _workLoop->addEventSource(_interrupt) != kIOReturnSuccess) {
        IOLog("AppleUSBXHCI: no message interrupt\n");
        releaseAll();
        return kIOReturnNoResources;
    }
    _answers->enable();
    IOLog("AppleUSBXHCI: %u ports, %u devices, %s bit addresses\n", _xhci.max_ports,
          _xhci.max_slots, _xhci.wide ? "64" : "32");
    return kIOReturnSuccess;
}

IOReturn AppleUSBXHCI::finalizeGated(void)
{
    /* First of all, so that nobody who waits to enter before this starts it once more. */
    _gone = true;
    enter();
    if (_interrupt)
        _interrupt->disable();
    takeDown();
    leaveSettled(0, 0);
    /* The work loop may be among those who waited, and goes back into the source of the interrupt,
       which is released next. Who waits from now on is through at once: nothing starts again. */
    while (_resting != 0 && !isAnswering())
        _commandGate->commandSleep(&_resting, THREAD_UNINT);
    releaseAll();
    return kIOReturnSuccess;
}

IOReturn AppleUSBXHCI::UIMFinalize(void)
{
    _commandGate->runAction(
        OSMemberFunctionCast(IOCommandGate::Action, this, &AppleUSBXHCI::finalizeGated));
    return kIOReturnSuccess;
}

void AppleUSBXHCI::releaseAll(void)
{
    /* Also of a controller that was never started here, and that the firmware left running. */
    if (_map)
        reachMemory(this, false);
    if (_workLoop) {
        if (_interrupt)
            _workLoop->removeEventSource(_interrupt);
        if (_answers)
            _workLoop->removeEventSource(_answers);
    }
    OSSafeReleaseNULL(_interrupt);
    OSSafeReleaseNULL(_answers);
    while (_free) {
        Request *request = _free;
        _free = request->next;
        IOFree(request, sizeof(Request));
    }
    _registers = NULL;
    OSSafeReleaseNULL(_map);
}

void AppleUSBXHCI::free(void)
{
    releaseAll();
    super::free();
}

/* The family calls these two also from outside of the gate. */
IOReturn AppleUSBXHCI::ResetControllerState(void)
{
    return _commandGate->runAction(
        OSMemberFunctionCast(IOCommandGate::Action, this, &AppleUSBXHCI::resetGated));
}

IOReturn AppleUSBXHCI::resetGated(void)
{
    enter();
    takeDown();
    leaveSettled(0, 0);
    return kIOReturnSuccess;
}

IOReturn AppleUSBXHCI::RestartControllerFromReset(void)
{
    return _commandGate->runAction(
        OSMemberFunctionCast(IOCommandGate::Action, this, &AppleUSBXHCI::restartGated));
}

IOReturn AppleUSBXHCI::restartGated(void)
{
    enter();
    bool up = !_gone && bringUp();
    leave();
    if (!up && !_gone)
        IOLog("AppleUSBXHCI: the controller does not start\n");
    return up ? kIOReturnSuccess : kIOReturnNotResponding;
}

/*
 * The registers do not outlive a sleep that takes the power, and no sleep here keeps
 * it (_controllerCanSleep). The devices are found again.
 */
IOReturn AppleUSBXHCI::SaveControllerStateForSleep(void)
{
    return ResetControllerState();
}

IOReturn AppleUSBXHCI::RestoreControllerStateFromSleep(void)
{
    return RestartControllerFromReset();
}

IOReturn AppleUSBXHCI::DozeController(void)
{
    return kIOReturnSuccess;
}

IOReturn AppleUSBXHCI::WakeControllerFromDoze(void)
{
    return kIOReturnSuccess;
}

IOReturn AppleUSBXHCI::UIMEnableAddressEndpoints(USBDeviceAddress, bool)
{
    return kIOReturnSuccess;
}

IOReturn AppleUSBXHCI::UIMEnableAllEndpoints(bool)
{
    return kIOReturnSuccess;
}

IOReturn AppleUSBXHCI::EnableInterruptsFromController(bool enable)
{
    if (!_interrupt || (enable && _gone))
        return kIOReturnNotReady;
    if (enable)
        _interrupt->enable();
    else
        _interrupt->disable();
    return kIOReturnSuccess;
}

/* The family switches it on before it starts the controller. It stays off until the controller has
   had its reset and knows nothing of memory that it was given before (reachMemory). */
IOReturn AppleUSBXHCI::EnableBusMastering(bool enable)
{
    return enable ? kIOReturnSuccess : super::EnableBusMastering(false);
}

/* A controller that failed is started anew, and its devices are found again. */
void AppleUSBXHCI::recover(void)
{
    enter();
    if (_ready && xhci_failed(&_xhci)) {
        uint64_t now = milliseconds();

        takeDown();
        if (_restarts == 0 || now - _firstRestart > kRestartSpan * 1000) {
            _firstRestart = now;
            _restarts = 0;
        }
        bool again = !_gone && _restarts++ < kRestarts;
        bool up = again && bringUp();
        IOLog("AppleUSBXHCI: the controller failed%s\n", up ? " and was started again" : "");
        _portsChanged = true;
    }
    leave();
}

void AppleUSBXHCI::interruptOccurred(IOInterruptEventSource *, int)
{
    if (_ready) {
        xhci_poll(&_xhci);
        if (xhci_failed(&_xhci))
            recover();
    }
    deliver();
}

void AppleUSBXHCI::answersWaiting(IOInterruptEventSource *, int)
{
    deliver();
}

void AppleUSBXHCI::PollInterrupts(IOUSBCompletionAction safeAction)
{
    if (_ready)
        xhci_poll(&_xhci);
    /* Who polls for one answer alone may not be given the others. */
    if (!safeAction)
        deliver();
}

/* Once a second. It is also how a controller that is gone is noticed while nothing moves. */
void AppleUSBXHCI::UIMCheckForTimeouts(void)
{
    if (!_ready)
        return;
    (void)GetFrameNumber();
    xhci_poll(&_xhci);
    if (xhci_failed(&_xhci))
        recover();
    enter();
    while (_ready && !xhci_failed(&_xhci)) {
        const uint64_t now = milliseconds();
        Request *late = NULL;

        for (Request *request = _active.first; request && !late; request = request->next) {
            bool first = true;
            for (Request *before = _active.first; before != request; before = before->next)
                first = first && (before->slot != request->slot || before->index != request->index);
            if (first && request->limit != 0 && now - request->started >= request->limit)
                late = request;
        }
        if (!late)
            break;
        _endedAs = kIOUSBTransactionTimeout;
        (void)xhci_endpoint_expire(&_xhci, late->slot, late->index, late);
        /* One that is there still, whatever the reason, is not to keep the others waiting. */
        for (Request *request = _active.first; request; request = request->next) {
            if (request == late)
                request->started = now;
        }
    }
    leave();
    if (_ready && xhci_failed(&_xhci))
        recover();
    deliver();
}

/* Nobody here reserves any: only isochronous transfers, which are not supported, would ask. */
UInt32 AppleUSBXHCI::GetBandwidthAvailable(void)
{
    return 0;
}

/* The controller counts 2048 frames (5.5.1); once a second is often enough to miss none. */
IOReturn AppleUSBXHCI::frameGated(UInt64 *now)
{
    if (_ready) {
        uint32_t index = readRegister(this, _xhci.runtime);
        uint32_t frame = index >> 3 & 0x7ff;
        if (index != UINT32_MAX) {
            _frame += (frame - _lastFrame) & 0x7ff;
            _lastFrame = frame;
        }
    }
    *now = _frame;
    return kIOReturnSuccess;
}

/* Programs ask for it from outside of the gate. */
UInt64 AppleUSBXHCI::GetFrameNumber(void)
{
    UInt64 now = _frame;

    _commandGate->runAction(
        OSMemberFunctionCast(IOCommandGate::Action, this, &AppleUSBXHCI::frameGated), &now);
    return now;
}

UInt32 AppleUSBXHCI::GetFrameNumber32(void)
{
    return (UInt32)GetFrameNumber();
}

IODMACommand *AppleUSBXHCI::GetNewDMACommand(void)
{
    return IODMACommand::withSpecification(kIODMACommandOutputHost64, _xhci.wide ? 64 : 32, 0,
                                           IODMACommand::kMapped);
}

/* --- Devices --- */

IOReturn AppleUSBXHCI::beginDeviceGated(UInt32 *speed, UInt32 *packet, UInt32 *hub, UInt32 *port)
{
    enter();
    _endedAs = kIOReturnAborted;
    bool begun = _ready && xhci_devices_begin(&_devices, *hub, *port, *speed, *packet);
    leave();
    deliver();
    return begun ? kIOReturnSuccess : kIOReturnNotResponding;
}

IOReturn AppleUSBXHCI::ConfigureDeviceZero(UInt8 maxPacketSize, UInt8 speed, USBDeviceAddress hub,
                                           int port)
{
    UInt32 controllerSpeed = speedOf(speed);
    /* The descriptor of a SuperSpeed device gives an exponent (USB 3.2 9.6.1). */
    UInt32 packet = speed == kUSBDeviceSpeedSuper ? 512 : maxPacketSize;
    UInt32 above = hub, place = (UInt32)port;
    IOReturn result = _commandGate->runAction(
        OSMemberFunctionCast(IOCommandGate::Action, this, &AppleUSBXHCI::beginDeviceGated),
        &controllerSpeed, &packet, &above, &place);

    return result == kIOReturnSuccess ? super::ConfigureDeviceZero(maxPacketSize, speed, hub, port)
                                      : result;
}

IOReturn AppleUSBXHCI::UIMHubMaintenance(USBDeviceAddress highSpeedHub, UInt32, UInt32 command,
                                         UInt32 flags)
{
    if (command != kUSBHSHubCommandAddHub || highSpeedHub >= XHCI_ADDRESSES)
        return kIOReturnSuccess; /* a hub that goes takes its slot with it */
    enter();
    bool set = xhci_devices_set_hub(
        &_devices, highSpeedHub, flags >> kUSBHSHubFlagsNumPortsShift & 0xff,
        (flags & kUSBHSHubFlagsTTThinkTimeMask) >> kUSBHSHubFlagsTTThinkTimeShift,
        (flags & kUSBHSHubFlagsMultiTTMask) != 0);
    leave();
    return set ? kIOReturnSuccess : kIOReturnNotResponding;
}

/* A device that is reset gets a new slot: its endpoints are to be opened again. */
IOReturn AppleUSBXHCI::UIMDeviceToBeReset(short)
{
    return kIOReturnSuccess;
}

USBDeviceAddress AppleUSBXHCI::UIMGetActualDeviceAddress(USBDeviceAddress current)
{
    return current;
}

/* --- Endpoints --- */

IOReturn AppleUSBXHCI::UIMCreateControlEndpoint(UInt8 address, UInt8 endpoint, UInt16 maxPacketSize,
                                                UInt8 speed)
{
    if (address >= XHCI_ROOT_HUB_SUPER)
        return kIOReturnSuccess;
    if (endpoint != 0)
        return kIOReturnUnsupported;
    enter();
    bool set = xhci_devices_set_max_packet(&_devices, address,
                                           speed == kUSBDeviceSpeedSuper ? 512 : maxPacketSize);
    leave();
    return set ? kIOReturnSuccess : kIOReturnNotResponding;
}

IOReturn AppleUSBXHCI::UIMCreateControlEndpoint(UInt8 address, UInt8 endpoint, UInt16 maxPacketSize,
                                                UInt8 speed, USBDeviceAddress, int)
{
    return UIMCreateControlEndpoint(address, endpoint, maxPacketSize, speed);
}

IOReturn AppleUSBXHCI::openEndpoint(uint32_t address, uint32_t endpoint, uint32_t direction,
                                    bool interrupt, uint32_t packet, uint32_t interval,
                                    uint32_t burst)
{
    const bool in = direction == kUSBIn;
    const uint32_t index = xhci_endpoint_index(endpoint, in);
    struct xhci_endpoint_info info;

    if (address >= XHCI_ROOT_HUB_SUPER)
        return kIOReturnSuccess;
    if (endpoint == 0 || index == 0)
        return kIOReturnBadArgument;
    enter();
    uint32_t slot = xhci_devices_slot(&_devices, address);
    IOReturn result = kIOReturnNoDevice;
    if (slot != 0) {
        _endedAs = kIOReturnAborted;
        if (!xhci_endpoint_describe(_devices.device[address].speed, interrupt, in, packet, interval,
                                    burst, &info)) {
            result = kIOReturnBadArgument;
        }
        else {
            /* One that is open already is opened as it is described now. */
            (void)xhci_endpoint_close(&_xhci, slot, index);
            result = resultOf(xhci_endpoint_open(&_xhci, slot, index, &info));
        }
    }
    leave();
    return result;
}

IOReturn AppleUSBXHCI::UIMCreateBulkEndpoint(UInt8 address, UInt8 endpoint, UInt8 direction, UInt8,
                                             UInt8 maxPacketSize)
{
    return openEndpoint(address, endpoint, direction, false, maxPacketSize, 0, 0);
}

IOReturn AppleUSBXHCI::UIMCreateBulkEndpoint(UInt8 address, UInt8 endpoint, UInt8 direction, UInt8,
                                             UInt16 maxPacketSize, USBDeviceAddress, int)
{
    return openEndpoint(address, endpoint, direction, false, maxPacketSize, 0, 0);
}

IOReturn AppleUSBXHCI::UIMCreateSSBulkEndpoint(UInt8 address, UInt8 endpoint, UInt8 direction,
                                               UInt8, UInt16 maxPacketSize, UInt32 maxStream,
                                               UInt32 maxBurst)
{
    if (maxStream != 0)
        return kIOUSBStreamsNotSupported;
    return openEndpoint(address, endpoint, direction, false, maxPacketSize, 0, maxBurst);
}

IOReturn AppleUSBXHCI::UIMCreateInterruptEndpoint(short address, short endpoint, UInt8 direction,
                                                  short, UInt16 maxPacketSize, short pollingRate)
{
    return openEndpoint((uint32_t)address, (uint32_t)endpoint, direction, true, maxPacketSize,
                        (uint32_t)pollingRate, 0);
}

IOReturn AppleUSBXHCI::UIMCreateInterruptEndpoint(short address, short endpoint, UInt8 direction,
                                                  short speed, UInt16 maxPacketSize,
                                                  short pollingRate, USBDeviceAddress, int)
{
    return UIMCreateInterruptEndpoint(address, endpoint, direction, speed, maxPacketSize,
                                      pollingRate);
}

IOReturn AppleUSBXHCI::UIMCreateSSInterruptEndpoint(short address, short endpoint, UInt8 direction,
                                                    short, UInt16 maxPacketSize, short pollingRate,
                                                    UInt32 maxBurst)
{
    return openEndpoint((uint32_t)address, (uint32_t)endpoint, direction, true, maxPacketSize,
                        (uint32_t)pollingRate, maxBurst);
}

IOReturn AppleUSBXHCI::UIMCreateIsochEndpoint(short, short, UInt32, UInt8)
{
    return kIOReturnUnsupported;
}

IOReturn AppleUSBXHCI::UIMCreateIsochEndpoint(short, short, UInt32, UInt8, USBDeviceAddress, int)
{
    return kIOReturnUnsupported;
}

IOReturn AppleUSBXHCI::UIMAbortEndpoint(short address, short endpoint, short direction)
{
    const uint32_t device = (uint32_t)address & 0xff;

    if (device >= XHCI_ROOT_HUB_SUPER) {
        /* Of this hub alone: the other one goes on waiting. */
        if (endpoint == 1)
            RHAbortTransaction(device == XHCI_ROOT_HUB_SUPER
                                   ? _v3ExpansionData->_outstandingSSRHTrans
                                   : _outstandingRHTrans);
        return kIOReturnSuccess;
    }
    const uint32_t index = endpoint == 0
                               ? kControlIndex
                               : xhci_endpoint_index((uint32_t)endpoint, direction == kUSBIn);
    enter();
    uint32_t slot = xhci_devices_slot(&_devices, device);
    if (slot != 0 && index != 0) {
        _endedAs = kIOReturnAborted;
        (void)xhci_endpoint_abort(&_xhci, slot, index);
    }
    leaveSettled(slot, index);
    return kIOReturnSuccess; /* nothing of it is under way, whatever was there */
}

IOReturn AppleUSBXHCI::UIMDeleteEndpoint(short address, short endpoint, short direction)
{
    const uint32_t device = (uint32_t)address & 0xff;

    if (device >= XHCI_ROOT_HUB_SUPER)
        return UIMAbortEndpoint(address, endpoint, direction);
    enter();
    _endedAs = kIOReturnAborted;
    uint32_t slot = xhci_devices_slot(&_devices, device), index = 0;
    if (slot != 0 && endpoint == 0) {
        /* What hangs behind a hub goes with it, so this waits for the answers of all. */
        xhci_devices_remove(&_devices, device);
        slot = 0;
    }
    else if (slot != 0) {
        index = xhci_endpoint_index((uint32_t)endpoint, direction == kUSBIn);
        if (index != 0)
            (void)xhci_endpoint_close(&_xhci, slot, index);
    }
    leaveSettled(slot, index);
    return kIOReturnSuccess;
}

IOReturn AppleUSBXHCI::UIMClearEndpointStall(short address, short endpoint, short direction)
{
    const uint32_t device = (uint32_t)address & 0xff;

    if (device >= XHCI_ROOT_HUB_SUPER)
        return kIOReturnSuccess;
    enter();
    uint32_t slot = xhci_devices_slot(&_devices, device);
    uint32_t index = kControlIndex;
    if (slot != 0 && endpoint == 0) {
        /* The family calls this for each stage of a request that failed: the first call does it. */
        (void)xhci_endpoint_reset(&_xhci, slot, kControlIndex);
    }
    else if (slot != 0) {
        index = xhci_endpoint_index((uint32_t)endpoint, direction == kUSBIn);
        _endedAs = kIOUSBTransactionReturned;
        if (index != 0)
            (void)xhci_endpoint_clear(&_xhci, slot, index);
    }
    leaveSettled(slot, index);
    return slot != 0 ? kIOReturnSuccess : kIOReturnNoDevice;
}

/* --- Transfers --- */

AppleUSBXHCI::Request *AppleUSBXHCI::takeRequest(void)
{
    Request *request = _free;

    if (request)
        _free = request->next;
    else
        request = (Request *)IOMalloc(sizeof(Request));
    if (request)
        bzero(request, sizeof(Request));
    return request;
}

void AppleUSBXHCI::append(List *list, Request *request)
{
    request->next = NULL;
    if (list->last)
        list->last->next = request;
    else
        list->first = request;
    list->last = request;
}

bool AppleUSBXHCI::take(List *list, Request *request)
{
    Request *before = NULL;

    for (Request *at = list->first; at; before = at, at = at->next) {
        if (at != request)
            continue;
        if (before)
            before->next = at->next;
        else
            list->first = at->next;
        if (list->last == at)
            list->last = before;
        return true;
    }
    return false;
}

/* Where the data is, as the controller sees it. False for memory in too many pieces. */
bool AppleUSBXHCI::describe(IOUSBCommand *command, IOMemoryDescriptor *buffer, uint32_t length,
                            struct xhci_range *ranges, uint32_t *count)
{
    IODMACommand *dma = command->GetDMACommand();
    UInt64 offset = 0;

    *count = 0;
    if (length == 0)
        return true;
    if (!dma || !buffer || dma->getMemoryDescriptor() != buffer)
        return false;
    while (offset < length) {
        IODMACommand::Segment64 segment;
        UInt32 segments = 1;

        if (*count == kRanges ||
            dma->gen64IOVMSegments(&offset, &segment, &segments) != kIOReturnSuccess ||
            segments != 1 || segment.fLength == 0)
            return false;
        UInt64 before = offset - segment.fLength;
        UInt64 wanted = before + segment.fLength > length ? length - before : segment.fLength;
        ranges[*count].bus = segment.fIOVMAddr;
        ranges[*count].length = (uint32_t)wanted;
        (*count)++;
    }
    return true;
}

/* Notes a transfer before the controller has it: its answer may not come first. */
void AppleUSBXHCI::begin(Request *request)
{
    UInt32 quiet = request->command->GetNoDataTimeout();
    UInt32 whole = request->command->GetCompletionTimeout();

    /* How much of a transfer has moved is not known until it ends: both count from its start. */
    request->limit = quiet == 0 || (whole != 0 && whole < quiet) ? whole : quiet;
    request->started = milliseconds();
    append(&_active, request);
}

IOReturn AppleUSBXHCI::start(IOUSBCommand *command)
{
    struct xhci_range ranges[kRanges];
    const uint32_t address = command->GetAddress();
    const uint32_t index =
        xhci_endpoint_index(command->GetEndpoint(), command->GetDirection() == kUSBIn);
    const uint32_t slot = xhci_devices_slot(&_devices, address);
    const uint64_t length = command->GetReqCount();
    uint32_t count;

    if (!_ready || slot == 0)
        return kIOReturnNoDevice;
    if (command->GetEndpoint() == 0 || index == 0 || length > XHCI_MAX_TRANSFER)
        return kIOReturnBadArgument;
    if (!describe(command, command->GetBuffer(), (uint32_t)length, ranges, &count))
        return kIOReturnNoResources;
    Request *request = takeRequest();
    if (!request)
        return kIOReturnNoMemory;
    request->command = command;
    request->slot = slot;
    request->index = index;
    request->asked = (uint32_t)length;
    request->split = _devices.device[address].translator_slot != 0;
    begin(request);
    if (!xhci_transfer(&_xhci, slot, index, ranges, count, request)) {
        take(&_active, request);
        request->next = _free;
        _free = request;
        /* Or it has all it can hold, or is being closed. */
        return xhci_endpoint_halted(&_xhci, slot, index) ? kIOUSBPipeStalled : kIOReturnNoResources;
    }
    return kIOReturnSuccess;
}

IOReturn AppleUSBXHCI::UIMCreateBulkTransfer(IOUSBCommand *command)
{
    return start(command);
}

IOReturn AppleUSBXHCI::UIMCreateInterruptTransfer(IOUSBCommand *command)
{
    const uint32_t address = command->GetAddress();

    if (address < XHCI_ROOT_HUB_SUPER)
        return start(command);
    IOMemoryDescriptor *buffer = command->GetBuffer();
    if (!buffer || command->GetEndpoint() != 1)
        return kIOReturnBadArgument;
    /* This is how the family learns which of the two hubs is asked. */
    buffer->setTag(address << kUSBAddress_Shift |
                   (address == XHCI_ROOT_HUB_SUPER ? kUSBDeviceSpeedSuper : kUSBDeviceSpeedHigh)
                       << kUSBSpeed_Shift);
    return RootHubQueueInterruptRead(buffer, (UInt32)command->GetReqCount(),
                                     command->GetUSLCompletion());
}

/*
 * The setup stage, then the data stage if there is one, then the status stage. Only
 * the first may be refused: once it was taken the family waits for an answer to each
 * stage, so what goes wrong later is answered.
 */
IOReturn AppleUSBXHCI::UIMCreateControlTransfer(short address, short endpoint,
                                                IOUSBCommand *command, IOMemoryDescriptor *buffer,
                                                bool, UInt32 bufferSize, short direction)
{
    if (direction == kUSBNone) {
        const uint32_t device = (uint32_t)address & 0xff;

        bzero(&_control, sizeof(_control));
        _control.address = device;
        _control.slot = xhci_devices_slot(&_devices, device);
        if (!_ready || _control.slot == 0)
            return kIOReturnNoDevice;
        if (endpoint != 0)
            return kIOReturnUnsupported;
        if (!buffer || buffer->readBytes(0, _control.setup, 8) != 8)
            return kIOReturnBadArgument;
        /* Here, as later there is no way to say that there is no memory. */
        _control.request = takeRequest();
        if (!_control.request)
            return kIOReturnNoMemory;
        _control.command = command;
        return kIOReturnSuccess;
    }
    if (!_control.command)
        return kIOReturnInternalError;
    if (_control.command != command) {
        _control.asked = bufferSize;
        _control.in = direction == kUSBIn;
        _control.broken = !describe(command, buffer, bufferSize, _control.ranges, &_control.count);
        return kIOReturnSuccess;
    }
    startControl();
    return kIOReturnSuccess;
}

void AppleUSBXHCI::startControl(void)
{
    Request *request = _control.request;
    const Control *control = &_control;
    const uint32_t address = control->setup[2];

    request->command = control->command;
    request->control = true;
    request->data = control->asked != 0;
    request->slot = control->slot;
    request->index = kControlIndex;
    request->asked = control->asked;
    request->split = _devices.device[control->address].translator_slot != 0;
    request->result = kIOReturnNotResponding;
    _control.command = NULL;
    _control.request = NULL;
    begin(request);
    if (control->address == 0 && control->setup[0] == 0 && control->setup[1] == kUSBRqSetAddress) {
        /* The controller gave the device its address already: this one is the family's name for it.
         */
        take(&_active, request);
        request->result =
            xhci_devices_bind(&_devices, address) ? kIOReturnSuccess : kIOReturnNotResponding;
        append(&_ended, request);
        signal();
    }
    else if (control->broken ||
             !xhci_control(&_xhci, control->slot, control->setup, control->ranges, control->count,
                           control->in, request)) {
        take(&_active, request);
        append(&_ended, request);
        signal();
    }
}

/*
 * Answers what has ended, in that order, and tells the hubs of their ports. Only on the
 * work loop: the family refuses a request that waits for its answer there, and only
 * there, so an answer that asked for one on another thread would wait for itself.
 */
void AppleUSBXHCI::deliver(void)
{
    if (!_workLoop->onThread()) {
        signal();
        return;
    }
    /* An answer may end others, which comes here again: the first call goes on with them. */
    if (_delivering)
        return;
    _delivering = true;
    for (;;) {
        Request *request = _ended.first;
        if (request) {
            take(&_ended, request);
            answer(request);
        }
        else if (_portsChanged) {
            _portsChanged = false;
            CheckForRootHubChanges();
        }
        else {
            break;
        }
    }
    _delivering = false;
}

/* Whether another request of the same endpoint is being answered. */
bool AppleUSBXHCI::isAnswered(const Request *request)
{
    for (Answer *at = _answering; at; at = at->next) {
        if (at->slot == request->slot && at->index == request->index)
            return true;
    }
    return false;
}

/* Whether this thread is inside an answer. */
bool AppleUSBXHCI::isAnswering(void)
{
    for (Answer *at = _answering; at; at = at->next) {
        if (at->thread == current_thread())
            return true;
    }
    return false;
}

/*
 * For who ended transfers and will take their memory away on return: answers the ones of
 * an endpoint that ended, or all of them for slot 0, and waits for those that another
 * thread is answering just now. A call from inside an answer cannot wait for that: what
 * it ended is answered after it.
 */
void AppleUSBXHCI::settle(uint32_t slot, uint32_t index)
{
    if (isAnswering())
        return;
    for (;;) {
        Answer *other = _answering;
        Request *request = _ended.first;

        /* Its own work first: who answers the others may wait for this thread. */
        while (request && ((slot != 0 && (request->slot != slot || request->index != index)) ||
                           isAnswered(request)))
            request = request->next;
        if (request) {
            take(&_ended, request);
            answer(request);
            continue;
        }
        while (other && slot != 0 && (other->slot != slot || other->index != index))
            other = other->next;
        if (!other)
            return;
        rest(&_answering);
    }
}

/* The end of a call that ended transfers. A controller that did not let go of them is stopped. */
void AppleUSBXHCI::leaveSettled(uint32_t slot, uint32_t index)
{
    leave();
    if (_ready && xhci_failed(&_xhci))
        recover();
    settle(slot, index);
}

void AppleUSBXHCI::answer(Request *request)
{
    Answer mine = {_answering, current_thread(), request->slot, request->index};

    _answering = &mine;
    complete(request);
    for (Answer **at = &_answering; *at; at = &(*at)->next) {
        if (*at == &mine) {
            *at = mine.next;
            break;
        }
    }
    _commandGate->commandWakeup(&_answering);
}

void AppleUSBXHCI::complete(Request *request)
{
    const Request ended = *request;
    const IOUSBCompletion completion = ended.command->GetUSLCompletion();
    const UInt32 left = ended.asked - (ended.moved < ended.asked ? ended.moved : ended.asked);

    request->next = _free;
    _free = request;
    if (!ended.control) {
        if (ended.command->GetUseTimeStamp()) {
            AbsoluteTime now;
            clock_get_uptime(&now);
            ended.command->SetTimeStamp(now);
        }
        Complete(completion, ended.result, left);
        return;
    }
    /* A device that stalls has taken the setup stage. The command is the family's after the last.
     */
    Complete(completion, ended.result == kIOUSBPipeStalled ? kIOReturnSuccess : ended.result, 0);
    if (ended.data)
        Complete(completion, ended.result, left);
    Complete(completion, ended.result, 0);
}

IOReturn AppleUSBXHCI::UIMCreateControlTransfer(short, short, IOUSBCompletion, void *, bool, UInt32,
                                                short)
{
    return kIOReturnUnsupported;
}

IOReturn AppleUSBXHCI::UIMCreateControlTransfer(short, short, IOUSBCompletion, IOMemoryDescriptor *,
                                                bool, UInt32, short)
{
    return kIOReturnUnsupported;
}

IOReturn AppleUSBXHCI::UIMCreateControlTransfer(short, short, IOUSBCommand *, void *, bool, UInt32,
                                                short)
{
    return kIOReturnUnsupported;
}

IOReturn AppleUSBXHCI::UIMCreateBulkTransfer(short, short, IOUSBCompletion, IOMemoryDescriptor *,
                                             bool, UInt32, short)
{
    return kIOReturnUnsupported;
}

IOReturn AppleUSBXHCI::UIMCreateInterruptTransfer(short, short, IOUSBCompletion,
                                                  IOMemoryDescriptor *, bool, UInt32, short)
{
    return kIOReturnUnsupported;
}

IOReturn AppleUSBXHCI::UIMCreateIsochTransfer(short, short, IOUSBIsocCompletion, UInt8, UInt64,
                                              IOMemoryDescriptor *, UInt32, IOUSBIsocFrame *)
{
    return kIOReturnUnsupported;
}

IOReturn AppleUSBXHCI::UIMCreateIsochTransfer(IOUSBIsocCommand *)
{
    return kIOReturnUnsupported;
}

/* --- The ports, as two hubs --- */

/* The family says which hub it means by the speed, in the low bits of a word. */
uint32_t AppleUSBXHCI::hubOf(uint32_t hint)
{
    return (hint & kUSBSpeed_Mask) >> kUSBSpeed_Shift == kUSBDeviceSpeedSuper ? XHCI_ROOT_HUB_SUPER
                                                                              : XHCI_ROOT_HUB_HIGH;
}

/* A bit for each port with something to tell, from bit 1. */
uint32_t AppleUSBXHCI::changesOf(uint32_t hub)
{
    const bool fast = hub == XHCI_ROOT_HUB_SUPER;
    uint32_t changes = 0;

    for (uint32_t port = 1; port <= xhci_devices_root_ports(&_devices, hub); port++) {
        uint32_t place = xhci_devices_root_port(&_devices, hub, port);
        uint32_t raw = _ready ? xhci_port_status(&_xhci, place) : 0;
        /* The controller is silent about a port until all its changes were given back. */
        uint32_t unseen = xhci_hub_port_unseen(fast, raw);
        if (unseen != 0)
            xhci_port_acknowledge(&_xhci, place, unseen);
        if (xhci_hub_port_status(fast, raw) >> 16 != 0 || (_vanished[fast] >> port & 1) != 0)
            changes |= 1u << port;
    }
    return changes;
}

IOReturn AppleUSBXHCI::CheckForRootHubChanges(void)
{
    static const uint32_t hubs[2] = {XHCI_ROOT_HUB_HIGH, XHCI_ROOT_HUB_SUPER};

    if (!_controllerAvailable)
        return kIOReturnSuccess;
    for (uint32_t i = 0; i < 2; i++) {
        IOUSBRootHubDevice *device = i == 1 ? _rootHubDeviceSS : _rootHubDevice;
        IOUSBRootHubInterruptTransaction *waiting =
            i == 1 ? _v3ExpansionData->_outstandingSSRHTrans : _outstandingRHTrans;
        uint32_t changes = changesOf(hubs[i]);

        if (changes == 0)
            continue;
        if (device && device->GetPolicyMaker())
            device->GetPolicyMaker()->EnsureUsability();
        _rootHubNumPorts = (UInt8)xhci_devices_root_ports(&_devices, hubs[i]);
        _rootHubStatusChangedBitmap = (UInt16)changes;
        RHCompleteTransaction(waiting);
    }
    /* An answer to one hub stops the clock that the other one still needs. */
    if (_outstandingRHTrans[0].completion.action ||
        _v3ExpansionData->_outstandingSSRHTrans[0].completion.action)
        RootHubStartTimer32(kUSBRootHubPollingRate);
    return kIOReturnSuccess;
}

void AppleUSBXHCI::UIMRootHubStatusChange(void) {}

void AppleUSBXHCI::UIMRootHubStatusChange(bool) {}

IOReturn AppleUSBXHCI::GetRootHubDeviceDescriptor(IOUSBDeviceDescriptor *desc)
{
    uint8_t bytes[XHCI_HUB_DESCRIPTOR_BYTES];
    UInt32 hint;

    bcopy(desc, &hint, sizeof(hint));
    xhci_hub_device(hubOf(hint) == XHCI_ROOT_HUB_SUPER, bytes);
    bcopy(bytes, desc, sizeof(*desc));
    return kIOReturnSuccess;
}

IOReturn AppleUSBXHCI::GetRootHubDescriptor(IOUSBHubDescriptor *desc)
{
    uint8_t bytes[XHCI_HUB_DESCRIPTOR_BYTES];
    uint32_t length =
        xhci_hub_class(false, xhci_devices_root_ports(&_devices, XHCI_ROOT_HUB_HIGH), bytes);

    bzero(desc, sizeof(*desc));
    bcopy(bytes, desc, length < sizeof(*desc) ? length : sizeof(*desc));
    return kIOReturnSuccess;
}

IOReturn AppleUSBXHCI::GetRootHub3Descriptor(IOUSB3HubDescriptor *desc)
{
    uint8_t bytes[XHCI_HUB_DESCRIPTOR_BYTES];
    uint32_t length =
        xhci_hub_class(true, xhci_devices_root_ports(&_devices, XHCI_ROOT_HUB_SUPER), bytes);

    bzero(desc, sizeof(*desc));
    bcopy(bytes, desc, length < sizeof(*desc) ? length : sizeof(*desc));
    return kIOReturnSuccess;
}

IOReturn AppleUSBXHCI::SetRootHubDescriptor(OSData *)
{
    return kIOReturnUnsupported;
}

/* The word in front says which hub is meant, and stays there. */
IOReturn AppleUSBXHCI::GetRootHubConfDescriptor(OSData *desc)
{
    uint8_t bytes[XHCI_HUB_DESCRIPTOR_BYTES];
    UInt32 hint;

    if (desc->getLength() < sizeof(hint))
        return kIOReturnBadArgument;
    bcopy(desc->getBytesNoCopy(), &hint, sizeof(hint));
    uint32_t hub = hubOf(hint);
    uint32_t length = xhci_hub_configuration(hub == XHCI_ROOT_HUB_SUPER,
                                             xhci_devices_root_ports(&_devices, hub), bytes);
    return desc->appendBytes(bytes, length) ? kIOReturnSuccess : kIOReturnNoMemory;
}

IOReturn AppleUSBXHCI::GetRootHubBOSDescriptor(OSData *desc)
{
    uint8_t bytes[XHCI_HUB_DESCRIPTOR_BYTES];
    uint32_t length = xhci_hub_capabilities(bytes);

    return desc->appendBytes(bytes, length) ? kIOReturnSuccess : kIOReturnNoMemory;
}

IOReturn AppleUSBXHCI::GetRootHubStringDescriptor(UInt8 index, OSData *desc)
{
    static const uint8_t languages[] = {4, kUSBStringDesc, 0x09, 0x04}; /* English (US) */
    UInt32 hint;

    if (index == 0)
        return desc->appendBytes(languages, sizeof(languages)) ? kIOReturnSuccess
                                                               : kIOReturnNoMemory;
    if (index != 1 || desc->getLength() < sizeof(hint))
        return kIOReturnBadArgument;
    bcopy(desc->getBytesNoCopy(), &hint, sizeof(hint));
    const char *name = hubOf(hint) == XHCI_ROOT_HUB_SUPER ? "XHCI Root Hub SS Simulation"
                                                          : "XHCI Root Hub USB 2.0 Simulation";
    uint8_t bytes[2 + 2 * 40];
    uint8_t length = 2;
    for (const char *at = name; *at != '\0' && length < sizeof(bytes); at++) {
        bytes[length++] = (uint8_t)*at;
        bytes[length++] = 0;
    }
    bytes[0] = length;
    bytes[1] = kUSBStringDesc;
    return desc->appendBytes(bytes, length) ? kIOReturnSuccess : kIOReturnNoMemory;
}

IOReturn AppleUSBXHCI::GetRootHubStatus(IOUSBHubStatus *status)
{
    bzero(status,
          sizeof(*status)); /* it has its power, and every port reports its own overcurrent */
    return kIOReturnSuccess;
}

/* The descriptor says that the hub can wake the machine, and its ports always may. */
IOReturn AppleUSBXHCI::SetRootHubFeature(UInt16 wValue)
{
    return wValue == kUSBFeatureDeviceRemoteWakeup ? kIOReturnSuccess : kIOReturnUnsupported;
}

/* That one, and the changes of a hub's own status, of which there are none here. */
IOReturn AppleUSBXHCI::ClearRootHubFeature(UInt16)
{
    return kIOReturnSuccess;
}

IOReturn AppleUSBXHCI::GetRootHubPortStatus(IOUSBHubPortStatus *status, UInt16 port)
{
    UInt32 hint, bits = 0;

    bcopy(status, &hint, sizeof(hint));
    const uint32_t hub = hubOf(hint), place = xhci_devices_root_port(&_devices, hub, port);
    const bool fast = hub == XHCI_ROOT_HUB_SUPER;

    if (place == 0)
        return kIOReturnBadArgument;
    if (_ready)
        bits = xhci_hub_port_status(fast, xhci_port_status(&_xhci, place));
    /* Its device went with the controller. It is shown as unplugged once, whatever is there now. */
    if ((_vanished[fast] >> port & 1) != 0)
        bits = 1u << 16 | (fast ? XHCI_PORT_POWER : 1u << 8);
    status->statusFlags = HostToUSBWord((UInt16)bits);
    status->changeFlags = HostToUSBWord((UInt16)(bits >> 16));
    return kIOReturnSuccess;
}

IOReturn AppleUSBXHCI::SetRootHubPortFeature(UInt16 wValue, UInt16 port)
{
    const uint32_t place = xhci_devices_root_port(&_devices, hubOf(wValue), port & 0xff);

    if (place == 0)
        return kIOReturnBadArgument;
    if (!_ready)
        return kIOReturnNotResponding;
    switch (wValue >> 8) {
    case kUSBHubPortResetFeature:
        xhci_port_reset(&_xhci, place, false);
        return kIOReturnSuccess;
    case kUSBHubPortBHPortResetFeature:
        xhci_port_reset(&_xhci, place, true);
        return kIOReturnSuccess;
    case kUSBHubPortPowerFeature:
        xhci_port_power(&_xhci, place, true);
        return kIOReturnSuccess;
    default:
        return kIOReturnUnsupported; /* suspend, and the links' own ways to save power */
    }
}

IOReturn AppleUSBXHCI::ClearRootHubPortFeature(UInt16 wValue, UInt16 port)
{
    port &= 0xff; /* the high byte of wIndex is a selector, as in SetRootHubPortFeature */
    const uint32_t hub = hubOf(wValue), feature = wValue >> 8;
    const uint32_t place = xhci_devices_root_port(&_devices, hub, port);
    const uint32_t change = xhci_hub_port_change(feature);

    if (place == 0)
        return kIOReturnBadArgument;
    if (change == XHCI_PORT_CONNECT_CHANGE && (_vanished[hub == XHCI_ROOT_HUB_SUPER] >> port & 1)) {
        /* Seen. What the port itself has to tell comes next. */
        _vanished[hub == XHCI_ROOT_HUB_SUPER] &= (UInt16) ~(1u << port);
        _portsChanged = true;
        signal();
        return kIOReturnSuccess;
    }
    if (!_ready)
        return kIOReturnNotResponding;
    if (change != 0) {
        xhci_port_acknowledge(&_xhci, place, change);
        return kIOReturnSuccess;
    }
    switch (feature) {
    case kUSBHubPortEnableFeature:
        xhci_port_disable(&_xhci, place);
        return kIOReturnSuccess;
    case kUSBHubPortPowerFeature:
        xhci_port_power(&_xhci, place, false);
        return kIOReturnSuccess;
    default:
        return kIOReturnUnsupported;
    }
}

IOReturn AppleUSBXHCI::GetRootHubPortState(UInt8 *, UInt16)
{
    return kIOReturnUnsupported;
}

IOReturn AppleUSBXHCI::SetHubAddress(UInt16)
{
    return kIOReturnSuccess;
}

/* kext.sh names these in the kmod_info: nothing to do at load beyond the classes. */
extern "C" kern_return_t AppleUSBXHCI_start(struct kmod_info *, void *);
extern "C" kern_return_t AppleUSBXHCI_stop(struct kmod_info *, void *);

extern "C" kern_return_t AppleUSBXHCI_start(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}

extern "C" kern_return_t AppleUSBXHCI_stop(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}
