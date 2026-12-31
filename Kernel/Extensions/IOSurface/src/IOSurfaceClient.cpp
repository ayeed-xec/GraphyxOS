/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IOKitKeys.h>

#include "IOSurfaceKernel.h"

#define super IOUserClient2022

OSDefineMetaClassAndFinalStructors(IOSurfaceClient, IOUserClient2022);

bool IOSurfaceClient::initWithTask(task_t task, void *security, UInt32 type,
                                   OSDictionary *properties)
{
    if (type != 0 || !super::initWithTask(task, security, type, properties))
        return false;
    /* Every program may draw. What it may have is for each surface to say. */
    setProperty(kIOUserClientEntitlementsKey, kOSBooleanFalse);
    /* Calls run beside each other, and none beside the end of the connection. */
    setProperty(kIOUserClientDefaultLockingKey, kOSBooleanTrue);
    setProperty(kIOUserClientDefaultLockingSetPropertiesKey, kOSBooleanTrue);
    setProperty(kIOUserClientDefaultLockingSingleThreadExternalMethodKey, kOSBooleanFalse);
    _task = task;
    _lock = IOLockAlloc();
    return _lock != NULL;
}

bool IOSurfaceClient::start(IOService *provider)
{
    IOSurfaceRoot *root = OSDynamicCast(IOSurfaceRoot, provider);

    if (!root || !super::start(provider))
        return false;
    root->retain();
    _root = root;
    return true;
}

void IOSurfaceClient::stop(IOService *provider)
{
    IOLockLock(_lock);
    for (UInt32 i = 0; i < kBuckets; i++) {
        while (_buckets[i])
            removeEntry(&_buckets[i]);
    }
    IOLockUnlock(_lock);
    super::stop(provider);
}

void IOSurfaceClient::free()
{
    OSSafeReleaseNULL(_root);
    if (_lock)
        IOLockFree(_lock);
    super::free();
}

IOReturn IOSurfaceClient::clientClose()
{
    (void)terminate();
    return kIOReturnSuccess;
}

IOSurfaceClient::Entry **IOSurfaceClient::find(UInt64 number)
{
    for (Entry **where = &_buckets[number % kBuckets]; *where; where = &(*where)->next) {
        if ((*where)->surface->number == number)
            return where;
    }
    return NULL;
}

IOReturn IOSurfaceClient::addReference(IOSurface *surface, IOSurfaceInfo *info)
{
    Entry *fresh = IOMallocType(Entry); /* zeroed, and it waits until there is one */
    IOReturn result = kIOReturnSuccess;
    Entry **where;

    IOLockLock(_lock);
    where = find(surface->number);
    if (where) {
        if ((*where)->references == UINT32_MAX)
            result = kIOReturnNoSpace;
        else
            (*where)->references++;
    }
    else if (isInactive()) {
        result = kIOReturnNotAttached;
    }
    else if (_count == kSurfacesMax) {
        result = kIOReturnNoSpace;
    }
    else {
        fresh->surface = surface;
        fresh->references = 1;
        fresh->next = _buckets[surface->number % kBuckets];
        _buckets[surface->number % kBuckets] = fresh;
        _count++;
        fresh = NULL;
    }
    if (result == kIOReturnSuccess)
        surface->getInfo(info);
    IOLockUnlock(_lock);
    if (fresh) { /* the entry that is there has its hold already, or there is none */
        IOFreeType(fresh, Entry);
        _root->unhold(surface);
    }
    return result;
}

void IOSurfaceClient::removeEntry(Entry **where)
{
    Entry *entry = *where;

    *where = entry->next;
    _count--;
    entry->surface->holderGone(&entry->holder);
    _root->unhold(entry->surface);
    IOFreeType(entry, Entry);
}

IOReturn IOSurfaceClient::withEntry(IOExternalMethodArguments *args, OnEntry what)
{
    IOReturn result = kIOReturnNotFound;
    Entry **where;

    IOLockLock(_lock);
    where = find(args->scalarInput[0]);
    if (where)
        result = what(*where, args->scalarInput, args->scalarOutput);
    IOLockUnlock(_lock);
    return result;
}

/* One reference on the object, for work without the client's lock. */
IOSurface *IOSurfaceClient::copySurface(UInt64 number)
{
    IOSurface *surface = NULL;
    Entry **where;

    IOLockLock(_lock);
    where = find(number);
    if (where) {
        surface = (*where)->surface;
        surface->retain();
    }
    IOLockUnlock(_lock);
    return surface;
}

IOReturn IOSurfaceClient::clientMemoryForType(UInt32 type, IOOptionBits *options,
                                              IOMemoryDescriptor **memory)
{
    IOSurface *surface = copySurface(type >> 2);
    IOMemoryDescriptor *wanted = NULL;

    if (!surface)
        return kIOReturnNotFound;
    switch (type & 3) {
    case kIOSurfaceMemoryPixels:
        wanted = surface->memory();
        *options = 0;
        break;
    case kIOSurfaceMemoryPixelsReadOnly:
        wanted = surface->memory();
        *options = kIOMapReadOnly;
        break;
    case kIOSurfaceMemoryState:
        wanted = surface->stateMemory();
        *options = kIOMapReadOnly;
        break;
    }
    if (wanted)
        wanted->retain();
    *memory = wanted;
    surface->release();
    return wanted ? kIOReturnSuccess : kIOReturnBadArgument;
}

IOReturn IOSurfaceClient::create(OSObject *target, void *, IOExternalMethodArguments *args)
{
    IOSurfaceClient *self = OSDynamicCast(IOSurfaceClient, target);
    IOSurface *surface;
    IOReturn result = IOSurface::make((const IOSurfaceCreateRequest *)args->structureInput,
                                      self->_task, &surface);

    if (result != kIOReturnSuccess)
        return result;
    result = self->_root->add(surface);
    if (result == kIOReturnSuccess)
        result = self->addReference(surface, (IOSurfaceInfo *)args->structureOutput);
    surface->release();
    return result;
}

IOReturn IOSurfaceClient::lookup(OSObject *target, void *, IOExternalMethodArguments *args)
{
    IOSurfaceClient *self = OSDynamicCast(IOSurfaceClient, target);
    const UInt64 number = args->scalarInput[0];
    IOSurface *surface;
    bool mine;

    if (number > kIOSurfaceNumberMax)
        return kIOReturnNotFound;
    IOLockLock(self->_lock);
    mine = self->find(number) != NULL;
    surface = self->_root->copyHeld((UInt32)number, !mine);
    IOLockUnlock(self->_lock);
    if (!surface)
        return kIOReturnNotFound;
    return self->addReference(surface, (IOSurfaceInfo *)args->structureOutput);
}

IOReturn IOSurfaceClient::lookupPort(OSObject *target, void *, IOExternalMethodArguments *args)
{
    IOSurfaceClient *self = OSDynamicCast(IOSurfaceClient, target);
    IOReturn result = kIOReturnNotFound;
    IOSurfaceRight *right;
    OSObject *object = NULL;

    if (args->scalarInput[0] > UINT32_MAX ||
        copyObjectForPortNameInTask(self->_task, (mach_port_name_t)args->scalarInput[0], &object) !=
            kIOReturnSuccess)
        return kIOReturnNotFound;
    right = OSDynamicCast(IOSurfaceRight, object); /* another driver's right is not one */
    if (right) {
        self->_root->hold(right->surface());
        result = self->addReference(right->surface(), (IOSurfaceInfo *)args->structureOutput);
    }
    object->release();
    return result;
}

IOReturn IOSurfaceClient::releaseSurface(OSObject *target, void *, IOExternalMethodArguments *args)
{
    IOSurfaceClient *self = OSDynamicCast(IOSurfaceClient, target);
    Entry **where;

    IOLockLock(self->_lock);
    where = self->find(args->scalarInput[0]);
    if (where && --(*where)->references == 0)
        self->removeEntry(where);
    IOLockUnlock(self->_lock);
    return where ? kIOReturnSuccess : kIOReturnNotFound;
}

IOReturn IOSurfaceClient::makePort(OSObject *target, void *, IOExternalMethodArguments *args)
{
    IOSurfaceClient *self = OSDynamicCast(IOSurfaceClient, target);
    IOSurfaceRight *right = NULL;
    mach_port_name_t name = MACH_PORT_NULL;
    Entry **where;
    IOReturn result;

    IOLockLock(self->_lock);
    where = self->find(args->scalarInput[0]);
    if (where)
        right = IOSurfaceRight::withSurface(self->_root, (*where)->surface);
    IOLockUnlock(self->_lock);
    if (!where)
        return kIOReturnNotFound;
    if (!right)
        return kIOReturnNoMemory;
    result = copyPortNameForObjectInTask(self->_task, right, &name);
    right->release();
    if (result == kIOReturnSuccess && !MACH_PORT_VALID(name))
        result = kIOReturnNoResources;
    args->scalarOutput[0] = name;
    return result;
}

IOReturn IOSurfaceClient::lock(OSObject *target, void *, IOExternalMethodArguments *args)
{
    return OSDynamicCast(IOSurfaceClient, target)
        ->withEntry(args, [](Entry *entry, const uint64_t *input, uint64_t *) -> IOReturn {
            return entry->surface->lock(&entry->holder, input[1] != 0);
        });
}

IOReturn IOSurfaceClient::unlock(OSObject *target, void *, IOExternalMethodArguments *args)
{
    return OSDynamicCast(IOSurfaceClient, target)
        ->withEntry(args, [](Entry *entry, const uint64_t *input, uint64_t *) -> IOReturn {
            return entry->surface->unlock(&entry->holder, input[1] != 0);
        });
}

IOReturn IOSurfaceClient::use(OSObject *target, void *, IOExternalMethodArguments *args)
{
    return OSDynamicCast(IOSurfaceClient, target)
        ->withEntry(args, [](Entry *entry, const uint64_t *, uint64_t *) -> IOReturn {
            return entry->surface->use(&entry->holder);
        });
}

IOReturn IOSurfaceClient::unuse(OSObject *target, void *, IOExternalMethodArguments *args)
{
    return OSDynamicCast(IOSurfaceClient, target)
        ->withEntry(args, [](Entry *entry, const uint64_t *, uint64_t *) -> IOReturn {
            return entry->surface->unuse(&entry->holder);
        });
}

IOReturn IOSurfaceClient::setPurgeable(OSObject *target, void *, IOExternalMethodArguments *args)
{
    return OSDynamicCast(IOSurfaceClient, target)
        ->withEntry(args, [](Entry *entry, const uint64_t *input, uint64_t *output) -> IOReturn {
            UInt32 before = SURFACE_NON_VOLATILE;
            IOReturn result;

            if (input[1] > UINT32_MAX)
                return kIOReturnBadArgument;
            result = entry->surface->setPurgeable((UInt32)input[1], &before);
            output[0] = before;
            return result;
        });
}

IOReturn IOSurfaceClient::setValues(OSObject *target, void *, IOExternalMethodArguments *args)
{
    IOSurfaceClient *self = OSDynamicCast(IOSurfaceClient, target);
    IOMemoryDescriptor *far = args->structureInputDescriptor; /* what is over 4 KiB */
    const IOByteCount length = far ? far->getLength() : args->structureInputSize;
    IOSurface *surface;
    OSData *values;
    IOReturn result;

    if (length > kIOSurfaceValuesMax || args->scalarInput[1] > UINT32_MAX)
        return kIOReturnBadArgument;
    values = OSData::withCapacity((unsigned int)length);
    if (!values)
        return kIOReturnNoMemory;
    if (far) {
        result = far->prepare(kIODirectionOut);
        if (result == kIOReturnSuccess) {
            if (!values->appendBytes(NULL, (unsigned int)length))
                result = kIOReturnNoMemory;
            else if (far->readBytes(0, const_cast<void *>(values->getBytesNoCopy()), length) !=
                     length)
                result = kIOReturnVMError;
            (void)far->complete(kIODirectionOut);
        }
    }
    else {
        result = length == 0 || values->appendBytes(args->structureInput, (unsigned int)length)
                     ? kIOReturnSuccess
                     : kIOReturnNoMemory;
    }
    if (result == kIOReturnSuccess) {
        surface = self->copySurface(args->scalarInput[0]);
        if (surface) {
            result = surface->setValues(values, (UInt32)args->scalarInput[1]);
            surface->release();
        }
        else {
            result = kIOReturnNotFound;
        }
    }
    values->release();
    return result;
}

IOReturn IOSurfaceClient::copyValues(OSObject *target, void *, IOExternalMethodArguments *args)
{
    IOSurfaceClient *self = OSDynamicCast(IOSurfaceClient, target);
    IOMemoryDescriptor *far = args->structureOutputDescriptor;
    const IOByteCount room = far ? far->getLength() : args->structureOutputSize;
    IOSurface *surface = self->copySurface(args->scalarInput[0]);
    IOReturn result = kIOReturnSuccess;
    UInt32 length = 0;
    UInt32 edition = 0;
    OSData *values;

    if (!surface)
        return kIOReturnNotFound;
    values = surface->copyValues(&edition);
    surface->release();
    if (values)
        length = values->getLength();
    if (length > room) {
        result = kIOReturnNoSpace;
    }
    else if (length != 0 && far) {
        result = far->prepare(kIODirectionIn);
        if (result == kIOReturnSuccess) {
            if (far->writeBytes(0, values->getBytesNoCopy(), length) != length)
                result = kIOReturnVMError;
            (void)far->complete(kIODirectionIn);
        }
    }
    else if (length != 0) {
        memcpy(args->structureOutput, values->getBytesNoCopy(), length);
    }
    if (!far)
        args->structureOutputSize = result == kIOReturnSuccess ? length : 0;
    args->scalarOutput[0] = length;
    args->scalarOutput[1] = edition;
    OSSafeReleaseNULL(values);
    return result;
}

IOReturn IOSurfaceClient::externalMethod(uint32_t selector, IOExternalMethodArgumentsOpaque *args)
{
    static const IOExternalMethodDispatch2022 methods[kIOSurfaceMethodCount] = {
        [kIOSurfaceMethodCreate] = {&create, 0, sizeof(IOSurfaceCreateRequest), 0,
                                    sizeof(IOSurfaceInfo), false, NULL},
        [kIOSurfaceMethodLookup] = {&lookup, 1, 0, 0, sizeof(IOSurfaceInfo), false, NULL},
        [kIOSurfaceMethodLookupPort] = {&lookupPort, 1, 0, 0, sizeof(IOSurfaceInfo), false, NULL},
        [kIOSurfaceMethodRelease] = {&releaseSurface, 1, 0, 0, 0, false, NULL},
        [kIOSurfaceMethodMakePort] = {&makePort, 1, 0, 1, 0, false, NULL},
        [kIOSurfaceMethodLock] = {&lock, 2, 0, 0, 0, false, NULL},
        [kIOSurfaceMethodUnlock] = {&unlock, 2, 0, 0, 0, false, NULL},
        [kIOSurfaceMethodUse] = {&use, 1, 0, 0, 0, false, NULL},
        [kIOSurfaceMethodUnuse] = {&unuse, 1, 0, 0, 0, false, NULL},
        [kIOSurfaceMethodSetPurgeable] = {&setPurgeable, 2, 0, 1, 0, false, NULL},
        [kIOSurfaceMethodSetValues] = {&setValues, 2, kIOUCVariableStructureSize, 0, 0, false,
                                       NULL},
        [kIOSurfaceMethodCopyValues] = {&copyValues, 1, 0, 2, kIOUCVariableStructureSize, false,
                                        NULL},
    };

    return dispatchExternalMethod(selector, args, methods, kIOSurfaceMethodCount, this, NULL);
}
