/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef IONVME_CONTROLLER_H
#define IONVME_CONTROLLER_H

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOCommandGate.h>
#include <IOKit/IODMACommand.h>
#include <IOKit/IOInterruptEventSource.h>
#include <IOKit/IOService.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <IOKit/storage/IOBlockStorageDevice.h>

extern "C" {
#include "nvme.h"
}

class IONVMeBlockStorageDevice;

/*
 * An NVM Express controller on PCI (ADR-201). It owns the hardware: the queues,
 * the requests in flight, their time limits, and the way back from a controller
 * that hangs. A nub for each namespace, IONVMeBlockStorageDevice, is what
 * IOStorageFamily sees.
 *
 * Everything that touches a queue runs in the command gate. Requests are
 * prepared outside of it, on the thread that brings them.
 */
class IONVMeController : public IOService {
    OSDeclareDefaultStructors(IONVMeController);

  public:
    static const uint32_t kMaxTransfer = 1024 * 1024;

    virtual bool start(IOService *provider) override;
    virtual void stop(IOService *provider) override;
    virtual void free(void) override;
    virtual IOReturn setPowerState(unsigned long state, IOService *device) override;
    virtual void systemWillShutdown(IOOptionBits specifier) override;
    virtual IOWorkLoop *getWorkLoop(void) const override;

    /* `completion` is called when, and only when, this returns success. */
    IOReturn readWrite(uint32_t nsid, uint32_t blockShift, IOMemoryDescriptor *buffer,
                       uint64_t block, uint64_t blocks, IOStorageAttributes *attributes,
                       IOStorageCompletion *completion);
    IOReturn flush(uint32_t nsid);
    IOReturn deallocate(uint32_t nsid, uint64_t blocks, const IOBlockStorageDeviceExtent *extents,
                        uint32_t count);
    IOReturn setWriteCache(bool enabled);
    bool writeCache(void) const { return _writeCache; }
    uint32_t maxTransfer(void) const { return _maxTransfer; }
    const struct nvme_controller_info *info(void) const { return &_info; }

  private:
    static const uint32_t kRequests = 128;
    static const uint32_t kReserved = 4; /* for completions that ask for more */
    static const uint32_t kListSize = 4096;
    static const uint32_t kTries = 4;
    static const uint32_t kLimitSeconds = 30;

    struct Request {
        Request *next;
        uint16_t cid;
        bool active; /* the controller has it */
        bool waited; /* a thread sleeps on it */
        bool done;
        uint8_t tries;
        IOReturn result;
        struct nvme_command command;
        uint64_t *list; /* a page for PRPs or ranges */
        uint64_t listBus;
        IODMACommand *dma;
        IOMemoryDescriptor *bounced; /* read into `bounce`, and wanted here */
        IOBufferMemoryDescriptor *bounce;
        uint64_t bytes;
        uint64_t deadline;
        IOStorageCompletion completion;
    };

    IOPCIDevice *_pci;
    IOMemoryMap *_map;
    volatile uint8_t *_registers;
    IOWorkLoop *_workLoop;
    IOCommandGate *_gate;
    IOInterruptEventSource *_interrupt;
    IOTimerEventSource *_timer;
    struct nvme_controller _nvme;
    struct nvme_controller_info _info;
    struct nvme_queue _queue;
    uint16_t _depth;
    bool _writeCache;
    bool _offline;
    bool _asleep;
    bool _timing;
    uint32_t _maxTransfer;
    uint32_t _namespaces;
    IOBufferMemoryDescriptor *_memory[6]; /* the queues, a page for Identify, the lists */
    Request _requests[kRequests];
    Request *_free;
    uint32_t _freeCount;
    uint32_t _active;

    static uint32_t readRegister(void *context, uint32_t offset);
    static void writeRegister(void *context, uint32_t offset, uint32_t value);
    static void sleepMilliseconds(void *context, uint32_t ms);

    bool allocate(void);
    bool bringUp(void);
    bool findInterrupt(int *source);
    bool addNamespaces(void);
    bool addNamespace(uint32_t nsid);

    Request *takeRequest(void);
    IOReturn takeGated(Request **out);
    void giveBack(Request *request);
    IOReturn describe(Request *request, IOMemoryDescriptor *memory);
    void submit(Request *request);
    IOReturn submitGated(Request *request);
    IOReturn waitGated(Request *request);
    IOReturn perform(Request *request);
    void finish(Request *request, IOReturn result);
    void answered(const struct nvme_completion *completion);
    void drain(void);
    void recover(void);
    IOReturn powerGated(bool *on);
    IOReturn writeCacheGated(bool *enabled);
    void interruptOccurred(IOInterruptEventSource *source, int count);
    void timerFired(IOTimerEventSource *source);
};

#endif /* IONVME_CONTROLLER_H */
