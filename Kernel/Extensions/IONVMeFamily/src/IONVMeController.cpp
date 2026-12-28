/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IOLib.h>
#include <mach/kmod.h>

#include "IONVMeBlockStorageDevice.h"
#include "IONVMeController.h"

#define super IOService
OSDefineMetaClassAndStructors(IONVMeController, IOService);

enum { kAdminSQ, kAdminCQ, kQueueSQ, kQueueCQ, kIdentify, kLists };

/* --- The machine, for nvme.c --- */

uint32_t IONVMeController::readRegister(void *context, uint32_t offset)
{
    return *(volatile uint32_t *)(((IONVMeController *)context)->_registers + offset);
}

void IONVMeController::writeRegister(void *context, uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(((IONVMeController *)context)->_registers + offset) = value;
}

void IONVMeController::sleepMilliseconds(void *, uint32_t ms)
{
    IOSleep(ms);
}

static uint64_t physical(IOBufferMemoryDescriptor *memory, IOByteCount offset = 0)
{
    return memory->getPhysicalSegment(offset, NULL, 0);
}

/* What a status means to who asked (Base 4.2.3). */
static IOReturn resultOf(uint32_t status)
{
    switch (NVME_STATUS_CODE(status)) {
    case NVME_SC_SUCCESS:
        return kIOReturnSuccess;
    case NVME_SC_LBA_RANGE:
    case NVME_SC_INVALID_NAMESPACE:
        return kIOReturnBadArgument;
    case NVME_SC_CAPACITY:
        return kIOReturnNoSpace;
    case NVME_SC_NOT_READY:
        return kIOReturnNotReady;
    case NVME_SC_READ_ONLY:
        return kIOReturnNotWritable;
    case NVME_SC_ACCESS_DENIED:
        return kIOReturnNotPrivileged;
    case NVME_SC_ABORTED:
        return kIOReturnAborted;
    default:
        return kIOReturnIOError;
    }
}

/* --- Starting and stopping --- */

bool IONVMeController::allocate(void)
{
    uint32_t page = 1u << _nvme.page_shift;
    const IOByteCount sizes[] = {page,
                                 page,
                                 _depth * sizeof(struct nvme_command),
                                 _depth * sizeof(struct nvme_completion),
                                 NVME_IDENTIFY_SIZE,
                                 kRequests * kListSize};

    for (uint32_t i = 0; i < 6; i++) {
        _memory[i] = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
            kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous | kIOMemoryMapperNone,
            round_page(sizes[i]), ~(uint64_t)(page - 1));
        if (!_memory[i])
            return false;
        bzero(_memory[i]->getBytesNoCopy(), _memory[i]->getLength());
    }
    for (uint32_t i = 0; i < kRequests; i++) {
        Request *request = &_requests[i];

        request->cid = (uint16_t)i;
        request->list =
            (uint64_t *)((uint8_t *)_memory[kLists]->getBytesNoCopy() + i * (size_t)kListSize);
        request->listBus = physical(_memory[kLists], i * (IOByteCount)kListSize);
        request->dma = IODMACommand::withSpecification(kIODMACommandOutputHost64, 64, 0,
                                                       IODMACommand::kMapped);
        if (!request->dma)
            return false;
        request->next = _free;
        _free = request;
        _freeCount++;
    }
    return true;
}

/* Starts the controller with empty queues, the first time or again. */
bool IONVMeController::bringUp(void)
{
    uint32_t granted = 0;

    if (!nvme_controller_start(&_nvme, (struct nvme_command *)_memory[kAdminSQ]->getBytesNoCopy(),
                               physical(_memory[kAdminSQ]),
                               (struct nvme_completion *)_memory[kAdminCQ]->getBytesNoCopy(),
                               physical(_memory[kAdminCQ])))
        return false;
    /* One queue of each kind: counts are less one. */
    if (nvme_set_feature(&_nvme, NVME_FEATURE_QUEUES, 0, &granted) != 0)
        return false;
    return nvme_create_queue(&_nvme, &_queue, 1, _depth,
                             (struct nvme_command *)_memory[kQueueSQ]->getBytesNoCopy(),
                             physical(_memory[kQueueSQ]),
                             (struct nvme_completion *)_memory[kQueueCQ]->getBytesNoCopy(),
                             physical(_memory[kQueueCQ]), 0) == 0;
}

/* The first source that is a message: the controller has no line to share. */
bool IONVMeController::findInterrupt(int *source)
{
    int type;

    for (int i = 0; _pci->getInterruptType(i, &type) == kIOReturnSuccess; i++) {
        if (type & kIOInterruptTypePCIMessaged) {
            *source = i;
            return true;
        }
    }
    return false;
}

bool IONVMeController::start(IOService *provider)
{
    static IOPMPowerState states[2] = {{kIOPMPowerStateVersion1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
                                       {kIOPMPowerStateVersion1, kIOPMDeviceUsable, kIOPMPowerOn,
                                        kIOPMPowerOn, 0, 0, 0, 0, 0, 0, 0, 0}};
    const struct nvme_host host = {this, readRegister, writeRegister, sleepMilliseconds};
    int source;

    if (!super::start(provider))
        return false;
    _pci = OSDynamicCast(IOPCIDevice, provider);
    if (!_pci)
        return false;
    _pci->retain();
    _pci->setMemoryEnable(true);
    _pci->setBusLeadEnable(true);
    _map = _pci->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0, kIOMapInhibitCache);
    if (!_map || _map->getLength() < NVME_DOORBELLS + 4096) {
        IOLog("IONVMeController: no registers (BAR 0x%x%08x, %llu bytes)\n",
              _pci->configRead32(kIOPCIConfigBaseAddress1),
              _pci->configRead32(kIOPCIConfigBaseAddress0), _map ? _map->getLength() : 0);
        return false;
    }
    _registers = (volatile uint8_t *)_map->getVirtualAddress();
    if (!nvme_controller_init(&_nvme, &host, PAGE_SHIFT)) {
        IOLog("IONVMeController: capabilities 0x%llx are not supported\n", _nvme.cap);
        return false;
    }
    /* The doorbells of queue 1 are the furthest there are. */
    if (_map->getLength() < NVME_DOORBELLS + 4 * (4ull << (_nvme.cap >> 32 & 0xf))) {
        IOLog("IONVMeController: the doorbells are out of reach\n");
        return false;
    }
    /* One entry stays empty, so a queue has room for one less than its depth. */
    _depth = (uint16_t)IOMin(_nvme.max_depth, kRequests + 1);
    if (_depth < kRequests + 1) {
        IOLog("IONVMeController: a queue of %u entries is too short\n", _depth);
        return false;
    }

    _workLoop = IOWorkLoop::workLoop();
    _gate = IOCommandGate::commandGate(this);
    _timer = IOTimerEventSource::timerEventSource(
        this,
        OSMemberFunctionCast(IOTimerEventSource::Action, this, &IONVMeController::timerFired));
    if (!_workLoop || !_gate || !_timer || _workLoop->addEventSource(_gate) != kIOReturnSuccess ||
        _workLoop->addEventSource(_timer) != kIOReturnSuccess || !allocate())
        return false;
    if (!findInterrupt(&source)) {
        IOLog("IONVMeController: no message interrupts\n");
        return false;
    }
    _interrupt = IOInterruptEventSource::interruptEventSource(
        this,
        OSMemberFunctionCast(IOInterruptEventSource::Action, this,
                             &IONVMeController::interruptOccurred),
        _pci, source);
    if (!_interrupt || _workLoop->addEventSource(_interrupt) != kIOReturnSuccess) {
        IOLog("IONVMeController: cannot register interrupt %d\n", source);
        return false;
    }
    if (!bringUp() ||
        nvme_identify(&_nvme, NVME_IDENTIFY_CONTROLLER, 0, physical(_memory[kIdentify])) != 0) {
        IOLog("IONVMeController: the controller does not start\n");
        return false;
    }
    /* Only now is there a queue that an interrupt can speak of. */
    _interrupt->enable();
    nvme_parse_controller(&_nvme, (const uint8_t *)_memory[kIdentify]->getBytesNoCopy(), &_info);
    _writeCache = _info.write_cache;
    _maxTransfer = kMaxTransfer;
    if (_info.max_transfer != 0 && _info.max_transfer < _maxTransfer)
        _maxTransfer = (uint32_t)_info.max_transfer;
    setProperty("Model Number", _info.model);
    setProperty("Serial Number", _info.serial);
    setProperty("Firmware Revision", _info.firmware);
    IOLog("IONVMeController: %s, firmware %s, NVMe %u.%u, %u KiB a transfer\n", _info.model,
          _info.firmware, _nvme.version >> 16, _nvme.version >> 8 & 0xff, _maxTransfer / 1024);

    PMinit();
    provider->joinPMtree(this);
    registerPowerDriver(this, states, 2);
    if (!addNamespaces())
        IOLog("IONVMeController: no namespace to use\n");
    registerService();
    return true;
}

bool IONVMeController::addNamespaces(void)
{
    const uint32_t *page = (const uint32_t *)_memory[kIdentify]->getBytesNoCopy();
    uint32_t list[64];
    uint32_t count = 0;

    /* The list of those in use came with NVMe 1.1; before, they are 1 to NN. */
    if (nvme_identify(&_nvme, NVME_IDENTIFY_NAMESPACE_LIST, 0, physical(_memory[kIdentify])) == 0) {
        while (count < 64 && page[count] != 0) {
            list[count] = page[count];
            count++;
        }
    }
    else {
        for (; count < 64 && count < _info.namespaces; count++)
            list[count] = count + 1;
    }
    for (uint32_t i = 0; i < count; i++) {
        if (addNamespace(list[i]))
            _namespaces++;
    }
    return _namespaces != 0;
}

bool IONVMeController::addNamespace(uint32_t nsid)
{
    struct nvme_namespace_info info;
    IONVMeBlockStorageDevice *device;
    bool started = false;

    if (nvme_identify(&_nvme, NVME_IDENTIFY_NAMESPACE, nsid, physical(_memory[kIdentify])) != 0)
        return false;
    nvme_parse_namespace((const uint8_t *)_memory[kIdentify]->getBytesNoCopy(), &info);
    if (!info.usable) {
        if (info.blocks != 0)
            IOLog("IONVMeController: namespace %u has a format that is not supported\n", nsid);
        return false;
    }
    device = IONVMeBlockStorageDevice::withNamespace(this, nsid, &info);
    if (device && device->attach(this)) {
        started = device->start(this);
        if (started)
            device->registerService();
        else
            device->detach(this);
    }
    OSSafeReleaseNULL(device);
    return started;
}

void IONVMeController::stop(IOService *provider)
{
    bool on = false;

    if (_gate)
        _gate->runAction(
            OSMemberFunctionCast(IOCommandGate::Action, this, &IONVMeController::powerGated), &on);
    if (_interrupt)
        _interrupt->disable();
    PMstop();
    super::stop(provider);
}

void IONVMeController::free(void)
{
    if (_workLoop) {
        if (_interrupt)
            _workLoop->removeEventSource(_interrupt);
        if (_timer) {
            _timer->cancelTimeout();
            _workLoop->removeEventSource(_timer);
        }
        if (_gate)
            _workLoop->removeEventSource(_gate);
    }
    OSSafeReleaseNULL(_interrupt);
    OSSafeReleaseNULL(_timer);
    OSSafeReleaseNULL(_gate);
    OSSafeReleaseNULL(_workLoop);
    /* A device that still runs must not write to memory that is given back. */
    if (_registers) {
        (void)nvme_controller_stop(&_nvme);
        _pci->setBusLeadEnable(false);
    }
    for (uint32_t i = 0; i < kRequests; i++)
        OSSafeReleaseNULL(_requests[i].dma);
    for (uint32_t i = 0; i < 6; i++)
        OSSafeReleaseNULL(_memory[i]);
    _registers = NULL;
    OSSafeReleaseNULL(_map);
    OSSafeReleaseNULL(_pci);
    super::free();
}

IOWorkLoop *IONVMeController::getWorkLoop(void) const
{
    return _workLoop;
}

/* --- Power --- */

IOReturn IONVMeController::powerGated(bool *on)
{
    if (*on) {
        if (_asleep && !_offline) {
            _asleep = false;
            recover();
        }
        return kIOReturnSuccess;
    }
    if (_asleep || _offline)
        return kIOReturnSuccess;
    /* What is in flight ends first; what comes later waits for power. */
    for (uint32_t waited = 0; _active != 0 && waited < kLimitSeconds * 1000; waited++) {
        drain();
        if (_active != 0)
            IOSleep(1);
    }
    _asleep = true;
    if (!nvme_controller_shutdown(&_nvme, kLimitSeconds * 1000))
        IOLog("IONVMeController: the controller did not confirm its shutdown\n");
    return kIOReturnSuccess;
}

IOReturn IONVMeController::setPowerState(unsigned long state, IOService *)
{
    bool on = state != 0;

    _gate->runAction(
        OSMemberFunctionCast(IOCommandGate::Action, this, &IONVMeController::powerGated), &on);
    return kIOPMAckImplied;
}

void IONVMeController::systemWillShutdown(IOOptionBits specifier)
{
    bool on = false;

    if (specifier == kIOMessageSystemWillPowerOff || specifier == kIOMessageSystemWillRestart)
        _gate->runAction(
            OSMemberFunctionCast(IOCommandGate::Action, this, &IONVMeController::powerGated), &on);
    super::systemWillShutdown(specifier);
}

/* --- Requests --- */

/*
 * The next request that is free. Threads wait for one; the work loop cannot,
 * for it is what frees them, and has a few kept for it.
 */
IOReturn IONVMeController::takeGated(Request **out)
{
    bool here = _workLoop->onThread();

    while (!_offline && (!_free || (!here && _freeCount <= kReserved))) {
        if (here)
            return kIOReturnNoResources;
        _gate->commandSleep(&_free, THREAD_UNINT);
    }
    if (_offline)
        return kIOReturnOffline;
    *out = _free;
    _free = _free->next;
    _freeCount--;
    return kIOReturnSuccess;
}

IONVMeController::Request *IONVMeController::takeRequest(void)
{
    Request *request = NULL;

    if (_gate->runAction(
            OSMemberFunctionCast(IOCommandGate::Action, this, &IONVMeController::takeGated),
            &request) != kIOReturnSuccess)
        return NULL;
    request->active = false;
    request->waited = false;
    request->done = false;
    request->tries = 0;
    request->bounced = NULL;
    request->bytes = 0;
    request->completion = (IOStorageCompletion){NULL, NULL, NULL};
    return request;
}

/* In the gate. The memory of the request is let go too. */
void IONVMeController::giveBack(Request *request)
{
    request->dma->clearMemoryDescriptor();
    OSSafeReleaseNULL(request->bounce);
    request->next = _free;
    _free = request;
    _freeCount++;
}

/* Puts the addresses of `memory` into the command. */
IOReturn IONVMeController::describe(Request *request, IOMemoryDescriptor *memory)
{
    struct nvme_prps prps;
    UInt64 offset = 0;
    IOReturn result = request->dma->setMemoryDescriptor(memory);

    if (result != kIOReturnSuccess)
        return result;
    nvme_prps_begin(&prps, request->list, request->listBus, kListSize / sizeof(uint64_t),
                    _nvme.page_shift);
    while (offset < request->bytes) {
        IODMACommand::Segment64 segments[16];
        UInt32 count = 16;

        result = request->dma->gen64IOVMSegments(&offset, segments, &count);
        if (result != kIOReturnSuccess || count == 0)
            return result != kIOReturnSuccess ? result : kIOReturnUnderrun;
        for (UInt32 i = 0; i < count; i++) {
            if (!nvme_prps_add(&prps, segments[i].fIOVMAddr, segments[i].fLength))
                return kIOReturnNotAligned;
        }
    }
    nvme_prps_end(&prps, &request->command);
    return kIOReturnSuccess;
}

IOReturn IONVMeController::readWrite(uint32_t nsid, uint32_t blockShift, IOMemoryDescriptor *buffer,
                                     uint64_t block, uint64_t blocks,
                                     IOStorageAttributes *attributes,
                                     IOStorageCompletion *completion)
{
    bool write = buffer->getDirection() == kIODirectionOut;
    bool force = attributes && (attributes->options & kIOStorageOptionForceUnitAccess) != 0;
    Request *request;
    IOReturn result;

    if (blocks == 0 || blocks > _maxTransfer >> blockShift ||
        buffer->getLength() < blocks << blockShift)
        return kIOReturnBadArgument;
    request = takeRequest();
    if (!request)
        return _offline ? kIOReturnOffline : kIOReturnNoResources;
    request->bytes = blocks << blockShift;
    request->completion = *completion;
    nvme_command_rw(&request->command, write, nsid, block, (uint32_t)blocks, force);

    result = describe(request, buffer);
    if (result == kIOReturnNotAligned) {
        /* Memory in pieces that PRPs cannot name goes through one that they can. */
        request->dma->clearMemoryDescriptor();
        request->bounce = IOBufferMemoryDescriptor::inTaskWithOptions(
            kernel_task, buffer->getDirection(), request->bytes, PAGE_SIZE);
        if (!request->bounce)
            result = kIOReturnNoMemory;
        else if (write && buffer->readBytes(0, request->bounce->getBytesNoCopy(), request->bytes) !=
                              request->bytes)
            result = kIOReturnVMError;
        else
            result = describe(request, request->bounce);
        if (!write)
            request->bounced = buffer;
    }
    if (result != kIOReturnSuccess) {
        /* The caller hears of it from here, not from the completion. */
        request->completion.action = NULL;
        request->bounced = NULL;
        request->result = result;
        request->bytes = 0;
        _gate->runAction(
            OSMemberFunctionCast(IOCommandGate::Action, this, &IONVMeController::submitGated),
            request);
        return result;
    }
    request->result = kIOReturnSuccess;
    return _gate->runAction(
        OSMemberFunctionCast(IOCommandGate::Action, this, &IONVMeController::submitGated), request);
}

/* A request that already failed only goes back. */
IOReturn IONVMeController::submitGated(Request *request)
{
    if (request->result != kIOReturnSuccess)
        finish(request, request->result);
    else if (_offline)
        finish(request, kIOReturnOffline);
    else
        submit(request);
    return kIOReturnSuccess;
}

void IONVMeController::submit(Request *request)
{
    clock_interval_to_deadline(kLimitSeconds, kSecondScale, &request->deadline);
    request->active = true;
    _active++;
    /* Without power it waits; powerGated's recovery hands it over. */
    if (!_asleep)
        nvme_queue_submit(&_queue, &request->command, request->cid);
    if (!_timing) {
        _timing = true;
        _timer->setTimeoutMS(1000);
    }
}

void IONVMeController::finish(Request *request, IOReturn result)
{
    IOStorageCompletion completion = request->completion;
    uint64_t bytes = result == kIOReturnSuccess ? request->bytes : 0;

    if (request->active) {
        request->active = false;
        _active--;
    }
    if (request->bounced && result == kIOReturnSuccess &&
        request->bounced->writeBytes(0, request->bounce->getBytesNoCopy(), request->bytes) !=
            request->bytes) {
        result = kIOReturnVMError;
        bytes = 0;
    }
    if (request->waited) {
        request->result = result;
        request->done = true;
        _gate->commandWakeup(request);
        return;
    }
    giveBack(request);
    /* The completion may ask for more, and finds the request just given back. */
    if (completion.action)
        IOStorage::complete(&completion, result, bytes);
    if (_freeCount > kReserved)
        _gate->commandWakeup(&_free, true);
}

/* A command whose caller waits for it: flushes, and blocks given back. */
IOReturn IONVMeController::waitGated(Request *request)
{
    IOReturn result;

    if (_offline) {
        giveBack(request);
        return kIOReturnOffline;
    }
    request->waited = true;
    submit(request);
    while (!request->done)
        _gate->commandSleep(request, THREAD_UNINT);
    result = request->result;
    giveBack(request);
    if (_freeCount > kReserved)
        _gate->commandWakeup(&_free, true);
    return result;
}

IOReturn IONVMeController::perform(Request *request)
{
    return _gate->runAction(
        OSMemberFunctionCast(IOCommandGate::Action, this, &IONVMeController::waitGated), request);
}

IOReturn IONVMeController::flush(uint32_t nsid)
{
    Request *request;

    if (!_info.write_cache)
        return _offline ? kIOReturnOffline : kIOReturnSuccess;
    request = takeRequest();
    if (!request)
        return kIOReturnOffline;
    request->command = (struct nvme_command){};
    request->command.cdw0 = NVME_IO_FLUSH;
    request->command.nsid = nsid;
    return perform(request);
}

IOReturn IONVMeController::deallocate(uint32_t nsid, uint64_t blocks,
                                      const IOBlockStorageDeviceExtent *extents, uint32_t count)
{
    uint64_t done = 0; /* of the extent at hand */

    for (uint32_t i = 0; i < count; i++) {
        if (extents[i].blockStart > blocks ||
            extents[i].blockCount > blocks - extents[i].blockStart)
            return kIOReturnBadArgument;
    }
    for (uint32_t i = 0; i < count;) {
        Request *request = takeRequest();
        struct nvme_dsm_range *ranges;
        uint32_t used = 0;
        IOReturn result;

        if (!request)
            return kIOReturnOffline;
        ranges = (struct nvme_dsm_range *)request->list;
        while (i < count && used < NVME_DSM_MAX_RANGES) {
            uint64_t left = extents[i].blockCount - done;
            uint32_t part = (uint32_t)IOMin(left, 0xffffffffull);

            if (part != 0)
                ranges[used++] = (struct nvme_dsm_range){0, part, extents[i].blockStart + done};
            done += part;
            if (done == extents[i].blockCount) {
                done = 0;
                i++;
            }
        }
        request->command = (struct nvme_command){};
        request->command.cdw0 = NVME_IO_DATASET_MANAGEMENT;
        request->command.nsid = nsid;
        request->command.prp1 = request->listBus;
        request->command.cdw10 = used - 1;
        request->command.cdw11 = 1u << 2; /* deallocate */
        if (used == 0) {
            request->command.cdw0 = NVME_IO_FLUSH;
            request->command.prp1 = 0;
            request->command.cdw10 = request->command.cdw11 = 0;
        }
        result = perform(request);
        if (result != kIOReturnSuccess)
            return result;
    }
    return kIOReturnSuccess;
}

IOReturn IONVMeController::writeCacheGated(bool *enabled)
{
    if (_offline || _asleep)
        return kIOReturnNotReady;
    if (nvme_set_feature(&_nvme, NVME_FEATURE_WRITE_CACHE, *enabled ? 1 : 0, NULL) != 0)
        return kIOReturnIOError;
    _writeCache = *enabled;
    return kIOReturnSuccess;
}

IOReturn IONVMeController::setWriteCache(bool enabled)
{
    if (!_info.write_cache)
        return kIOReturnUnsupported;
    return _gate->runAction(
        OSMemberFunctionCast(IOCommandGate::Action, this, &IONVMeController::writeCacheGated),
        &enabled);
}

/* --- Answers --- */

void IONVMeController::answered(const struct nvme_completion *completion)
{
    Request *request = completion->cid < kRequests ? &_requests[completion->cid] : NULL;

    if (!request || !request->active) {
        IOLog("IONVMeController: an answer to no command (%u)\n", completion->cid);
        return;
    }
    if (NVME_STATUS_CODE(completion->status) != 0) {
        bool again = !(completion->status & NVME_STATUS_DNR) && ++request->tries < kTries;

        IOLog("IONVMeController: command 0x%x at block 0x%llx: status 0x%x%s\n",
              request->command.cdw0 & 0xff,
              (uint64_t)request->command.cdw11 << 32 | request->command.cdw10, completion->status,
              again ? ", trying again" : "");
        if (again) {
            _active--;
            submit(request);
            return;
        }
    }
    finish(request, resultOf(completion->status));
}

/*
 * Takes what the controller has answered. The doorbell comes before the
 * completions are passed on: those may submit as many commands again, and the
 * completion queue has to have room for all of their answers.
 */
void IONVMeController::drain(void)
{
    struct nvme_completion answers[32];
    uint32_t count;

    do {
        count = 0;
        while (count < 32 && nvme_queue_reap(&_queue, &answers[count]))
            count++;
        if (count != 0)
            nvme_queue_reaped(&_queue);
        for (uint32_t i = 0; i < count; i++)
            answered(&answers[i]);
    } while (count == 32);
}

void IONVMeController::interruptOccurred(IOInterruptEventSource *, int)
{
    if (!_asleep && !_offline)
        drain();
}

void IONVMeController::timerFired(IOTimerEventSource *)
{
    bool late = false;

    _timing = false;
    if (_active == 0)
        return;
    if (!_asleep) {
        uint64_t now = mach_absolute_time();

        for (uint32_t i = 0; i < kRequests; i++)
            late |= _requests[i].active && now > _requests[i].deadline;
        if (late) {
            uint32_t before = _active;

            /* An interrupt that got lost is not a controller that hangs. */
            drain();
            if (_active < before)
                IOLog("IONVMeController: %u answer(s) without an interrupt\n", before - _active);
            now = mach_absolute_time();
            late = false;
            for (uint32_t i = 0; i < kRequests; i++)
                late |= _requests[i].active && now > _requests[i].deadline;
        }
        if (late || nvme_controller_failed(&_nvme)) {
            IOLog("IONVMeController: the controller does not answer; starting it again\n");
            recover();
        }
    }
    if (_active != 0 && !_timing) {
        _timing = true;
        _timer->setTimeoutMS(1000);
    }
}

/*
 * Starts the controller again and hands it what it had not answered: reads and
 * writes of the same blocks can be repeated. One that hangs it time and again
 * fails, and when it does not start any more, so does everything.
 */
void IONVMeController::recover(void)
{
    bool pending[kRequests];

    /* A completion may submit anew, and those must not go out twice. */
    for (uint32_t i = 0; i < kRequests; i++)
        pending[i] = _requests[i].active;
    if (!bringUp()) {
        IOLog("IONVMeController: the controller is lost\n");
        _offline = true;
        /* It may not even have stopped. The memory below goes back to its owners. */
        _pci->setBusLeadEnable(false);
        for (uint32_t i = 0; i < kRequests; i++) {
            if (pending[i])
                finish(&_requests[i], kIOReturnOffline);
        }
        _gate->commandWakeup(&_free);
        return;
    }
    for (uint32_t i = 0; i < kRequests; i++) {
        Request *request = &_requests[i];

        if (!pending[i])
            continue;
        if (++request->tries >= kTries) {
            finish(request, kIOReturnTimeout);
        }
        else {
            _active--;
            submit(request);
        }
    }
}

extern "C" kern_return_t IONVMeFamily_start(struct kmod_info *, void *);
extern "C" kern_return_t IONVMeFamily_stop(struct kmod_info *, void *);

extern "C" kern_return_t IONVMeFamily_start(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}

extern "C" kern_return_t IONVMeFamily_stop(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}
