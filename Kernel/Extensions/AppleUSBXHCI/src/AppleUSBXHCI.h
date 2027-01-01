/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APPLE_USB_XHCI_H
#define APPLE_USB_XHCI_H

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODMACommand.h>
#include <IOKit/IOInterruptEventSource.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <IOKit/usb/IOUSBControllerV3.h>

extern "C" {
#include "devices.h"
#include "roothub.h"
#include "xhci.h"
}

/*
 * An xHCI controller on PCI, as the USB family wants to see one (ADR-634). The
 * controller itself is xhci.c, the table of its devices is devices.c and what its
 * ports look like as two hubs is roothub.c; this class brings them memory, time,
 * interrupts and the family's requests.
 *
 * Everything here runs in the family's command gate. A call that waits for the
 * controller lets the gate go meanwhile, so one such call at a time is let in (enter
 * and leave). No request is answered inside the call that brings it: who waits for it
 * goes to sleep only after that call.
 */
class AppleUSBXHCI : public IOUSBControllerV3 {
    OSDeclareDefaultStructors(AppleUSBXHCI);

  public:
    virtual bool init(OSDictionary *properties) override;
    virtual void free(void) override;
    virtual IODMACommand *GetNewDMACommand(void) override;

  protected:
    /* The controller */
    virtual IOReturn UIMInitialize(IOService *provider) override;
    virtual IOReturn UIMFinalize(void) override;
    virtual IOReturn ResetControllerState(void) override;
    virtual IOReturn RestartControllerFromReset(void) override;
    virtual IOReturn SaveControllerStateForSleep(void) override;
    virtual IOReturn RestoreControllerStateFromSleep(void) override;
    virtual IOReturn DozeController(void) override;
    virtual IOReturn WakeControllerFromDoze(void) override;
    virtual IOReturn UIMEnableAddressEndpoints(USBDeviceAddress address, bool enable) override;
    virtual IOReturn UIMEnableAllEndpoints(bool enable) override;
    virtual IOReturn EnableInterruptsFromController(bool enable) override;
    virtual IOReturn EnableBusMastering(bool enable) override;
    virtual void PollInterrupts(IOUSBCompletionAction safeAction) override;
    virtual void UIMCheckForTimeouts(void) override;
    virtual UInt32 GetBandwidthAvailable(void) override;
    virtual UInt64 GetFrameNumber(void) override;
    virtual UInt32 GetFrameNumber32(void) override;

    /* Devices */
    virtual IOReturn ConfigureDeviceZero(UInt8 maxPacketSize, UInt8 speed, USBDeviceAddress hub,
                                         int port) override;
    virtual IOReturn UIMHubMaintenance(USBDeviceAddress highSpeedHub, UInt32 highSpeedPort,
                                       UInt32 command, UInt32 flags) override;
    virtual IOReturn UIMDeviceToBeReset(short functionAddress) override;
    virtual USBDeviceAddress UIMGetActualDeviceAddress(USBDeviceAddress current) override;

    /* Endpoints */
    virtual IOReturn UIMCreateControlEndpoint(UInt8 address, UInt8 endpoint, UInt16 maxPacketSize,
                                              UInt8 speed) override;
    virtual IOReturn UIMCreateControlEndpoint(UInt8 address, UInt8 endpoint, UInt16 maxPacketSize,
                                              UInt8 speed, USBDeviceAddress highSpeedHub,
                                              int highSpeedPort) override;
    virtual IOReturn UIMCreateBulkEndpoint(UInt8 address, UInt8 endpoint, UInt8 direction,
                                           UInt8 speed, UInt8 maxPacketSize) override;
    virtual IOReturn UIMCreateBulkEndpoint(UInt8 address, UInt8 endpoint, UInt8 direction,
                                           UInt8 speed, UInt16 maxPacketSize,
                                           USBDeviceAddress highSpeedHub,
                                           int highSpeedPort) override;
    virtual IOReturn UIMCreateSSBulkEndpoint(UInt8 address, UInt8 endpoint, UInt8 direction,
                                             UInt8 speed, UInt16 maxPacketSize, UInt32 maxStream,
                                             UInt32 maxBurst) override;
    virtual IOReturn UIMCreateInterruptEndpoint(short address, short endpoint, UInt8 direction,
                                                short speed, UInt16 maxPacketSize,
                                                short pollingRate) override;
    virtual IOReturn UIMCreateInterruptEndpoint(short address, short endpoint, UInt8 direction,
                                                short speed, UInt16 maxPacketSize,
                                                short pollingRate, USBDeviceAddress highSpeedHub,
                                                int highSpeedPort) override;
    virtual IOReturn UIMCreateSSInterruptEndpoint(short address, short endpoint, UInt8 direction,
                                                  short speed, UInt16 maxPacketSize,
                                                  short pollingRate, UInt32 maxBurst) override;
    virtual IOReturn UIMCreateIsochEndpoint(short address, short endpoint, UInt32 maxPacketSize,
                                            UInt8 direction) override;
    virtual IOReturn UIMCreateIsochEndpoint(short address, short endpoint, UInt32 maxPacketSize,
                                            UInt8 direction, USBDeviceAddress highSpeedHub,
                                            int highSpeedPort) override;
    virtual IOReturn UIMAbortEndpoint(short address, short endpoint, short direction) override;
    virtual IOReturn UIMDeleteEndpoint(short address, short endpoint, short direction) override;
    virtual IOReturn UIMClearEndpointStall(short address, short endpoint, short direction) override;

    /* Transfers. The family calls those that take a command; the others are of its first version.
     */
    virtual IOReturn UIMCreateControlTransfer(short address, short endpoint,
                                              IOUSBCompletion completion, void *buffer,
                                              bool bufferRounding, UInt32 bufferSize,
                                              short direction) override;
    virtual IOReturn UIMCreateControlTransfer(short address, short endpoint,
                                              IOUSBCompletion completion,
                                              IOMemoryDescriptor *buffer, bool bufferRounding,
                                              UInt32 bufferSize, short direction) override;
    virtual IOReturn UIMCreateControlTransfer(short address, short endpoint, IOUSBCommand *command,
                                              void *buffer, bool bufferRounding, UInt32 bufferSize,
                                              short direction) override;
    virtual IOReturn UIMCreateControlTransfer(short address, short endpoint, IOUSBCommand *command,
                                              IOMemoryDescriptor *buffer, bool bufferRounding,
                                              UInt32 bufferSize, short direction) override;
    virtual IOReturn UIMCreateBulkTransfer(short address, short endpoint,
                                           IOUSBCompletion completion, IOMemoryDescriptor *buffer,
                                           bool bufferRounding, UInt32 bufferSize,
                                           short direction) override;
    virtual IOReturn UIMCreateBulkTransfer(IOUSBCommand *command) override;
    virtual IOReturn UIMCreateInterruptTransfer(short address, short endpoint,
                                                IOUSBCompletion completion,
                                                IOMemoryDescriptor *buffer, bool bufferRounding,
                                                UInt32 bufferSize, short direction) override;
    virtual IOReturn UIMCreateInterruptTransfer(IOUSBCommand *command) override;
    virtual IOReturn UIMCreateIsochTransfer(short address, short endpoint,
                                            IOUSBIsocCompletion completion, UInt8 direction,
                                            UInt64 frameStart, IOMemoryDescriptor *buffer,
                                            UInt32 frameCount, IOUSBIsocFrame *frames) override;
    virtual IOReturn UIMCreateIsochTransfer(IOUSBIsocCommand *command) override;

    /* The ports, as two hubs */
    virtual IOReturn CheckForRootHubChanges(void) override;
    virtual void UIMRootHubStatusChange(void) override;
    virtual void UIMRootHubStatusChange(bool abort) override;
    virtual IOReturn GetRootHubDeviceDescriptor(IOUSBDeviceDescriptor *desc) override;
    virtual IOReturn GetRootHubDescriptor(IOUSBHubDescriptor *desc) override;
    virtual IOReturn GetRootHub3Descriptor(IOUSB3HubDescriptor *desc) override;
    virtual IOReturn SetRootHubDescriptor(OSData *buffer) override;
    virtual IOReturn GetRootHubConfDescriptor(OSData *desc) override;
    virtual IOReturn GetRootHubBOSDescriptor(OSData *desc) override;
    virtual IOReturn GetRootHubStringDescriptor(UInt8 index, OSData *desc) override;
    virtual IOReturn GetRootHubStatus(IOUSBHubStatus *status) override;
    virtual IOReturn SetRootHubFeature(UInt16 wValue) override;
    virtual IOReturn ClearRootHubFeature(UInt16 wValue) override;
    virtual IOReturn GetRootHubPortStatus(IOUSBHubPortStatus *status, UInt16 port) override;
    virtual IOReturn SetRootHubPortFeature(UInt16 wValue, UInt16 port) override;
    virtual IOReturn ClearRootHubPortFeature(UInt16 wValue, UInt16 port) override;
    virtual IOReturn GetRootHubPortState(UInt8 *state, UInt16 port) override;
    virtual IOReturn SetHubAddress(UInt16 wValue) override;

  private:
    static const uint32_t kControlIndex = 1; /* of endpoint 0 in its slot */
    static const uint32_t kRanges = 62;      /* pieces of memory a transfer may be in */
    static const uint32_t kRestarts = 5;     /* of a controller that fails, */
    static const uint64_t kRestartSpan = 60; /* in so many seconds */

    /* A transfer the controller has, or one that ended and is not answered yet. */
    struct Request {
        Request *next;
        IOUSBCommand *command;
        uint32_t slot;
        uint32_t index;
        uint32_t asked; /* bytes of data */
        uint32_t moved;
        uint32_t limit; /* in ms, from when it was first in line; 0 for none */
        uint64_t started;
        IOReturn result;
        bool control;
        bool data;
        bool split; /* a high speed hub speaks to the device for us */
    };
    /* A request that is being answered, and by whom; on that thread's stack. */
    struct Answer {
        Answer *next;
        thread_t thread;
        uint32_t slot;
        uint32_t index;
    };
    struct List {
        Request *first;
        Request *last;
    };
    /* A page the controller was given. */
    struct Page {
        Page *next;
        IOBufferMemoryDescriptor *memory;
    };
    /* The family brings a control request in up to three calls, one after the other. */
    struct Control {
        IOUSBCommand *command;
        Request *request;
        uint8_t setup[8];
        uint32_t slot;
        uint32_t address;
        uint32_t asked;
        uint32_t count;
        bool in;
        bool broken;
        struct xhci_range ranges[kRanges];
    };

    IOMemoryMap *_map;
    volatile uint8_t *_registers;
    IOInterruptEventSource *_interrupt;
    IOInterruptEventSource *_answers; /* runs deliver() on the work loop */
    bool _gone;                       /* the driver stops: nothing starts any more */
    bool _ready;                      /* the controller was started */
    bool _entered;                    /* a call that may wait for the controller is at work */
    bool _delivering;
    uint32_t _resting; /* threads that sleep in here */
    bool _portsChanged;
    struct xhci_controller _xhci;
    struct xhci_devices _devices;
    Page *_pages;
    Request *_free;
    List _active;
    List _ended;
    Answer *_answering;
    Control _control;
    IOReturn _endedAs;     /* what a transfer that we end is told */
    uint16_t _vanished[2]; /* ports whose devices went with a controller that failed */
    uint32_t _restarts;
    uint64_t _firstRestart;
    uint64_t _frame;
    uint32_t _lastFrame;

    static uint32_t readRegister(void *context, uint32_t offset);
    static void writeRegister(void *context, uint32_t offset, uint32_t value);
    static void waitMilliseconds(void *context, uint32_t ms);
    static void reachMemory(void *context, bool on);
    static void *allocatePage(void *context, uint64_t *bus);
    static void freePage(void *context, void *page, uint64_t bus);
    static void *allocate(void *context, size_t size);
    static void release(void *context, void *memory, size_t size);
    static void transferDone(void *context, void *cookie, enum xhci_result result, uint32_t done);
    static void portChanged(void *context, uint32_t port);

    void rest(void *event);
    void signal(void);
    bool isAnswering(void);
    bool isAnswered(const Request *request);
    void enter(void);
    void leave(void);
    struct xhci_host host(void);
    bool bringUp(void);
    void takeDown(void);
    void recover(void);
    bool findInterrupt(int *source);
    IOReturn finalizeGated(void);
    IOReturn resetGated(void);
    IOReturn restartGated(void);
    IOReturn frameGated(UInt64 *now);
    void releaseAll(void);
    void interruptOccurred(IOInterruptEventSource *source, int count);
    void answersWaiting(IOInterruptEventSource *source, int count);

    Request *takeRequest(void);
    void append(List *list, Request *request);
    bool take(List *list, Request *request);
    bool describe(IOUSBCommand *command, IOMemoryDescriptor *buffer, uint32_t length,
                  struct xhci_range *ranges, uint32_t *count);
    IOReturn start(IOUSBCommand *command);
    void startControl(void);
    void begin(Request *request);
    void deliver(void);
    void settle(uint32_t slot, uint32_t index);
    void leaveSettled(uint32_t slot, uint32_t index);
    void answer(Request *request);
    void complete(Request *request);
    IOReturn beginDeviceGated(UInt32 *speed, UInt32 *packet, UInt32 *hub, UInt32 *port);
    IOReturn openEndpoint(uint32_t address, uint32_t endpoint, uint32_t direction, bool interrupt,
                          uint32_t packet, uint32_t interval, uint32_t burst);

    static uint32_t hubOf(uint32_t hint);
    uint32_t changesOf(uint32_t hub);
};

#endif /* APPLE_USB_XHCI_H */
