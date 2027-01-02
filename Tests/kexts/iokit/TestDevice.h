/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* A device that is not there: it has a known answer for each function of the core of
 * IOKit.framework (ADR-1275). Only the collection of Tests/boot/smoke-iokit.sh carries it. */

#ifndef TEST_DEVICE_CLASSES_H
#define TEST_DEVICE_CLASSES_H

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOCircularDataQueue.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <IOKit/IOSharedDataQueue.h>
#include <IOKit/IOUserClient.h>

#include "test_device.h"

class TestChild : public IOService {
    OSDeclareFinalStructors(TestChild);

  public:
    static TestChild *withNumber(UInt64 number);
    UInt64 number() const { return _number; }

  private:
    UInt64 _number;
};

class TestDevice : public IOService {
    OSDeclareFinalStructors(TestDevice);

  public:
    bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    void free() APPLE_KEXT_OVERRIDE;
    IOReturn setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE;

    void clientsChanged(int by);
    IOReturn makeChild(UInt64 number);
    TestChild *copyChild(UInt64 number);

  private:
    bool publishProperties();

    IOLock *_lock;
    OSArray *_children;
    SInt32 _clients;
};

class TestClient : public IOUserClient2022 {
    OSDeclareFinalStructors(TestClient);

  public:
    bool initWithTask(task_t task, void *security, UInt32 type,
                      OSDictionary *properties) APPLE_KEXT_OVERRIDE;
    bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    void stop(IOService *provider) APPLE_KEXT_OVERRIDE;
    void free() APPLE_KEXT_OVERRIDE;
    IOReturn clientClose() APPLE_KEXT_OVERRIDE;
    IOService *getService() APPLE_KEXT_OVERRIDE;
    IOReturn setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE;
    IOReturn connectClient(IOUserClient *client) APPLE_KEXT_OVERRIDE;
    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options,
                                 IOMemoryDescriptor **memory) APPLE_KEXT_OVERRIDE;
    IOReturn registerNotificationPort(mach_port_t port, UInt32 type,
                                      io_user_reference_t reference) APPLE_KEXT_OVERRIDE;
    IOReturn externalMethod(uint32_t selector,
                            IOExternalMethodArgumentsOpaque *args) APPLE_KEXT_OVERRIDE;
    IOExternalTrap *getTargetAndTrapForIndex(IOService **target, UInt32 index) APPLE_KEXT_OVERRIDE;

  private:
    static IOReturn scalars(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn reverse(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn scalarsToData(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn async(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn sharedSum(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn queueFill(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn childMake(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn childEnd(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn childMessage(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn childBusy(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn circularEnqueue(OSObject *target, void *, IOExternalMethodArguments *args);
    IOReturn sum(void *a, void *b, void *c, void *d, void *e, void *f);

    TestDevice *_device;
    IOBufferMemoryDescriptor *_shared;
    IOBufferMemoryDescriptor *_readOnly;
    IOSharedDataQueue *_queue;
    IOMemoryDescriptor *_queueMemory;
    IOCircularDataQueue *_circular;
    mach_port_t _port;
    bool _counted;
};

#endif
