/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IOKitKeys.h>

#include "TestDevice.h"

#define super IOUserClient2022

OSDefineMetaClassAndFinalStructors(TestClient, IOUserClient2022);

static TestClient *client(OSObject *target)
{
    return OSRequiredCast(TestClient, target);
}

bool TestClient::initWithTask(task_t task, void *security, UInt32 type, OSDictionary *properties)
{
    if (type > kTestTypeRefused || !super::initWithTask(task, security, type, properties))
        return false;
    switch (type) {
    case kTestTypeEntitled:
        setProperty(kIOUserClientEntitlementsKey, kTestEntitlement);
        break;
    case kTestTypeRefused:
        setProperty(kIOUserClientEntitlementsKey, "org.graphyx.nobody-has-this");
        break;
    default:
        setProperty(kIOUserClientEntitlementsKey, kOSBooleanFalse);
        break;
    }
    setProperty(kIOUserClientDefaultLockingKey, kOSBooleanTrue);
    setProperty(kIOUserClientDefaultLockingSetPropertiesKey, kOSBooleanTrue);
    setProperty(kIOUserClientDefaultLockingSingleThreadExternalMethodKey, kOSBooleanTrue);
    return true;
}

bool TestClient::start(IOService *provider)
{
    TestDevice *device = OSDynamicCast(TestDevice, provider);

    if (!device || !super::start(provider))
        return false;
    _shared = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task, kIODirectionInOut | kIOMemoryKernelUserShared, kTestSharedSize, page_size);
    _readOnly = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task, kIODirectionInOut | kIOMemoryKernelUserShared, page_size, page_size);
    _queue = IOSharedDataQueue::withEntries(kTestQueueEntries, kTestQueueEntrySize);
    _queueMemory = _queue ? _queue->getMemoryDescriptor() : NULL;
    if (!_shared || !_readOnly || !_queueMemory ||
        IOCircularDataQueueCreateWithEntries(kIOCircularDataQueueCreateProducer,
                                             kTestCircularEntries, kTestCircularEntry,
                                             &_circular) != kIOReturnSuccess) {
        super::stop(provider);
        return false;
    }
    bzero(_shared->getBytesNoCopy(), _shared->getLength());
    memset(_readOnly->getBytesNoCopy(), kTestReadOnlyByte, _readOnly->getLength());
    device->retain();
    _device = device;
    _device->clientsChanged(1);
    _counted = true;
    return true;
}

void TestClient::stop(IOService *provider)
{
    if (_counted) {
        _counted = false;
        _device->clientsChanged(-1);
    }
    super::stop(provider);
}

void TestClient::free()
{
    if (_queue)
        _queue->setNotificationPort(MACH_PORT_NULL);
    if (_port != MACH_PORT_NULL)
        (void)releaseNotificationPort(_port);
    if (_circular)
        (void)IOCircularDataQueueDestroy(&_circular);
    OSSafeReleaseNULL(_queueMemory);
    OSSafeReleaseNULL(_queue);
    OSSafeReleaseNULL(_readOnly);
    OSSafeReleaseNULL(_shared);
    OSSafeReleaseNULL(_device);
    super::free();
}

IOReturn TestClient::clientClose()
{
    (void)terminate();
    return kIOReturnSuccess;
}

/* The caller takes its own reference. */
IOService *TestClient::getService()
{
    return _device;
}

IOReturn TestClient::setProperties(OSObject *properties)
{
    return _device->setProperties(properties);
}

/* Any other connection to this driver will do. */
IOReturn TestClient::connectClient(IOUserClient *other)
{
    return OSDynamicCast(TestClient, other) && other != this ? kIOReturnSuccess
                                                             : kIOReturnBadArgument;
}

IOReturn TestClient::clientMemoryForType(UInt32 type, IOOptionBits *options,
                                         IOMemoryDescriptor **memory)
{
    *options = 0;
    switch (type) {
    case kTestMemoryShared:
        _shared->retain();
        *memory = _shared;
        break;
    case kTestMemoryReadOnly:
        *options = kIOMapReadOnly;
        _readOnly->retain();
        *memory = _readOnly;
        break;
    case kTestMemoryQueue:
        _queueMemory->retain(); /* always the same one, or it could not be unmapped */
        *memory = _queueMemory;
        break;
    case kTestMemoryCircular:
        *options = kIOMapReadOnly;
        *memory = IOCircularDataQueueCopyMemoryDescriptor(_circular);
        break;
    case kTestMemoryCircularWritable:
        *memory = IOCircularDataQueueCopyMemoryDescriptor(_circular);
        break;
    default:
        return kIOReturnBadArgument;
    }
    return *memory ? kIOReturnSuccess : kIOReturnNoMemory;
}

IOReturn TestClient::registerNotificationPort(mach_port_t port, UInt32 type, io_user_reference_t)
{
    const mach_port_t before = _port;

    if (type != kTestMemoryQueue)
        return kIOReturnUnsupported; /* IOUserClient lets the port go */
    _port = port;
    _queue->setNotificationPort(port);
    if (before != MACH_PORT_NULL)
        (void)releaseNotificationPort(before);
    return kIOReturnSuccess;
}

IOReturn TestClient::scalars(OSObject *, void *, IOExternalMethodArguments *args)
{
    UInt64 sum = 0;

    for (UInt32 i = 0; i < args->scalarInputCount; i++)
        sum += args->scalarInput[i];
    args->scalarOutput[0] = sum;
    args->scalarOutput[1] = args->scalarInputCount;
    return kIOReturnSuccess;
}

/* What the caller gave, here in one piece. */
static IOReturn copyInput(IOExternalMethodArguments *args, OSData **data)
{
    IOMemoryDescriptor *far = args->structureInputDescriptor; /* what is over 4 KiB */
    const IOByteCount length = far ? far->getLength() : args->structureInputSize;
    IOReturn result = kIOReturnSuccess;
    OSData *all;

    if (length > 1024 * 1024)
        return kIOReturnMessageTooLarge;
    all = OSData::withCapacity((unsigned int)length);
    if (!all)
        return kIOReturnNoMemory;
    if (!far) {
        if (length != 0 && !all->appendBytes(args->structureInput, (unsigned int)length))
            result = kIOReturnNoMemory;
    }
    else {
        result = far->prepare(kIODirectionOut);
        if (result == kIOReturnSuccess) {
            if (!all->appendBytes(NULL, (unsigned int)length))
                result = kIOReturnNoMemory;
            else if (far->readBytes(0, const_cast<void *>(all->getBytesNoCopy()), length) != length)
                result = kIOReturnVMError;
            (void)far->complete(kIODirectionOut);
        }
    }
    if (result == kIOReturnSuccess)
        *data = all;
    else
        all->release();
    return result;
}

static IOReturn giveOutput(IOExternalMethodArguments *args, const void *bytes, UInt32 length)
{
    IOMemoryDescriptor *far = args->structureOutputDescriptor;
    IOReturn result = kIOReturnSuccess;

    if (length > (far ? far->getLength() : args->structureOutputSize))
        return kIOReturnNoSpace;
    if (!far) {
        memcpy(args->structureOutput, bytes, length);
        args->structureOutputSize = length;
        return kIOReturnSuccess;
    }
    result = far->prepare(kIODirectionIn);
    if (result != kIOReturnSuccess)
        return result;
    if (far->writeBytes(0, bytes, length) != length)
        result = kIOReturnVMError;
    (void)far->complete(kIODirectionIn);
    args->structureOutputDescriptorSize = length;
    return result;
}

IOReturn TestClient::reverse(OSObject *, void *, IOExternalMethodArguments *args)
{
    OSData *data = NULL;
    IOReturn result = copyInput(args, &data);

    if (result != kIOReturnSuccess)
        return result;
    UInt8 *bytes = static_cast<UInt8 *>(const_cast<void *>(data->getBytesNoCopy()));
    const UInt32 length = data->getLength();
    for (UInt32 i = 0; i < length / 2; i++) {
        const UInt8 byte = bytes[i];
        bytes[i] = bytes[length - 1 - i];
        bytes[length - 1 - i] = byte;
    }
    result = giveOutput(args, bytes, length);
    data->release();
    return result;
}

IOReturn TestClient::scalarsToData(OSObject *, void *, IOExternalMethodArguments *args)
{
    const UInt64 size = args->scalarInput[0];
    IOReturn result;
    void *bytes;

    if (size == 0 || size > 1024 * 1024)
        return kIOReturnBadArgument;
    bytes = IOMallocData(size);
    if (!bytes)
        return kIOReturnNoMemory;
    memset(bytes, (int)(args->scalarInput[1] & 0xff), size);
    result = giveOutput(args, bytes, (UInt32)size);
    IOFreeData(bytes, size);
    return result;
}

/* The answer leaves before the call comes back, which is allowed and the harder order. */
IOReturn TestClient::async(OSObject *, void *, IOExternalMethodArguments *args)
{
    io_user_reference_t values[kMaxAsyncArgs];
    const UInt64 count = args->scalarInput[1];
    IOReturn result;

    if (args->asyncWakePort == MACH_PORT_NULL || count > kMaxAsyncArgs)
        return kIOReturnBadArgument;
    for (UInt32 i = 0; i < count; i++)
        values[i] = i;
    result = sendAsyncResult64(args->asyncReference, (IOReturn)args->scalarInput[0], values,
                               (UInt32)count);
    (void)releaseAsyncReference64(args->asyncReference);
    return result;
}

IOReturn TestClient::sharedSum(OSObject *target, void *, IOExternalMethodArguments *args)
{
    const volatile UInt8 *bytes =
        static_cast<const volatile UInt8 *>(client(target)->_shared->getBytesNoCopy());
    UInt64 sum = 0;

    for (UInt32 i = 0; i < kTestSharedSize; i++)
        sum += bytes[i];
    args->scalarOutput[0] = sum;
    return kIOReturnSuccess;
}

IOReturn TestClient::queueFill(OSObject *target, void *, IOExternalMethodArguments *args)
{
    const UInt64 first = args->scalarInput[0];
    const UInt64 count = args->scalarInput[1];
    const UInt64 size = args->scalarInput[2];
    UInt8 entry[kTestQueueEntrySize];
    UInt64 done = 0;

    if (size == 0 || size > sizeof(entry) || count > 1000)
        return kIOReturnBadArgument;
    while (done < count) {
        memset(entry, (int)((first + done) & 0xff), sizeof(entry));
        if (!client(target)->_queue->enqueue(entry, (UInt32)size))
            break;
        done++;
    }
    args->scalarOutput[0] = done;
    return kIOReturnSuccess;
}

IOReturn TestClient::childMake(OSObject *target, void *, IOExternalMethodArguments *args)
{
    return client(target)->_device->makeChild(args->scalarInput[0]);
}

IOReturn TestClient::childEnd(OSObject *target, void *, IOExternalMethodArguments *args)
{
    TestChild *child = client(target)->_device->copyChild(args->scalarInput[0]);

    if (!child)
        return kIOReturnNotFound;
    (void)child->terminate();
    child->release();
    return kIOReturnSuccess;
}

IOReturn TestClient::childMessage(OSObject *target, void *, IOExternalMethodArguments *args)
{
    TestChild *child = client(target)->_device->copyChild(args->scalarInput[0]);
    IOReturn result;

    if (!child)
        return kIOReturnNotFound;
    result = child->messageClients((UInt32)args->scalarInput[1],
                                   reinterpret_cast<void *>(args->scalarInput[2]));
    child->release();
    return result;
}

IOReturn TestClient::childBusy(OSObject *target, void *, IOExternalMethodArguments *args)
{
    TestChild *child = client(target)->_device->copyChild(args->scalarInput[0]);

    if (!child)
        return kIOReturnNotFound;
    child->adjustBusy(args->scalarInput[1] ? 1 : -1);
    child->release();
    return kIOReturnSuccess;
}

IOReturn TestClient::circularEnqueue(OSObject *target, void *, IOExternalMethodArguments *args)
{
    if (args->structureInputDescriptor)
        return kIOReturnBadArgument;
    return IOCircularDataQueueEnqueue(client(target)->_circular, args->structureInput,
                                      args->structureInputSize);
}

IOReturn TestClient::externalMethod(uint32_t selector, IOExternalMethodArgumentsOpaque *args)
{
    const uint32_t any = kIOUCVariableStructureSize;
    static const IOExternalMethodDispatch2022 methods[kTestSelectors] = {
        [kTestScalars] = {&scalars, any, 0, 2, 0, false, NULL},
        [kTestReverse] = {&reverse, 0, any, 0, any, false, NULL},
        [kTestScalarsToData] = {&scalarsToData, 2, 0, 0, any, false, NULL},
        [kTestAsync] = {&async, 2, 0, 0, 0, true, NULL},
        [kTestSharedSum] = {&sharedSum, 0, 0, 1, 0, false, NULL},
        [kTestQueueFill] = {&queueFill, 3, 0, 1, 0, false, NULL},
        [kTestChildMake] = {&childMake, 1, 0, 0, 0, false, NULL},
        [kTestChildEnd] = {&childEnd, 1, 0, 0, 0, false, NULL},
        [kTestChildMessage] = {&childMessage, 3, 0, 0, 0, false, NULL},
        [kTestChildBusy] = {&childBusy, 2, 0, 0, 0, false, NULL},
        [kTestCircularEnqueue] = {&circularEnqueue, 0, any, 0, 0, false, NULL},
    };

    return dispatchExternalMethod(selector, args, methods, kTestSelectors, this, NULL);
}

IOReturn TestClient::sum(void *a, void *b, void *c, void *d, void *e, void *f)
{
    return (IOReturn)((UInt64)a + (UInt64)b + (UInt64)c + (UInt64)d + (UInt64)e + (UInt64)f);
}

IOExternalTrap *TestClient::getTargetAndTrapForIndex(IOService **target, UInt32 index)
{
    static IOExternalTrap trap = {NULL, (IOTrap)&TestClient::sum};

    if (index != kTestTrapArguments)
        return NULL;
    *target = this;
    return &trap;
}
