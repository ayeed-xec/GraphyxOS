/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IOKitKeys.h>

#include "VirtIOGPUFramebuffer.h"

#define super IOUserClient2022

OSDefineMetaClassAndStructors(VirtIOGPUSwapClient, IOUserClient2022)

    bool VirtIOGPUSwapClient::initWithTask(task_t task, void *security, UInt32 type,
                                           OSDictionary *properties)
{
    if (!super::initWithTask(task, security, type, properties))
        return false;
    /* newUserClient() of the framebuffer has asked for it, and says kIOReturnNotPrivileged. */
    setProperty(kIOUserClientEntitlementsKey, kOSBooleanFalse);
    setProperty(kIOUserClientDefaultLockingKey, kOSBooleanTrue);
    setProperty(kIOUserClientDefaultLockingSetPropertiesKey, kOSBooleanTrue);
    setProperty(kIOUserClientDefaultLockingSingleThreadExternalMethodKey, kOSBooleanTrue);
    return true;
}

bool VirtIOGPUSwapClient::start(IOService *provider)
{
    VirtIOGPUFramebuffer *owner = OSDynamicCast(VirtIOGPUFramebuffer, provider);

    if (!owner || !super::start(provider))
        return false;
    if (owner->swapOpen(this) != kIOReturnSuccess) {
        super::stop(provider);
        return false;
    }
    _owner = owner;
    return true;
}

void VirtIOGPUSwapClient::stop(IOService *provider)
{
    if (_owner)
        _owner->swapClose(this);
    super::stop(provider);
}

IOReturn VirtIOGPUSwapClient::clientClose()
{
    (void)terminate();
    return kIOReturnSuccess;
}

IOReturn VirtIOGPUSwapClient::clientMemoryForType(UInt32 type, IOOptionBits *options,
                                                  IOMemoryDescriptor **memory)
{
    VirtIOGPUFramebuffer::SwapMemory wanted = {type, NULL};
    const IOReturn result = _owner->swapMemory(this, &wanted);

    if (result != kIOReturnSuccess)
        return result;
    *options = kIOMapDefaultCache;
    *memory = wanted.memory;
    return kIOReturnSuccess;
}

IOReturn VirtIOGPUSwapClient::getInfo(OSObject *target, void *, IOExternalMethodArguments *args)
{
    VirtIOGPUSwapClient *self = OSDynamicCast(VirtIOGPUSwapClient, target);

    return self->_owner->swapInfo(self, (IOFBSwapInfo *)args->structureOutput);
}

IOReturn VirtIOGPUSwapClient::present(OSObject *target, void *, IOExternalMethodArguments *args)
{
    VirtIOGPUSwapClient *self = OSDynamicCast(VirtIOGPUSwapClient, target);
    VirtIOGPUFramebuffer::SwapFrame frame = {};

    static_assert(sizeof(struct vgpu_rect) == sizeof(IOFBSwapRect), "the same four numbers");
    if (args->asyncWakePort == MACH_PORT_NULL || args->structureInputDescriptor ||
        args->structureInputSize > sizeof(frame.rects) ||
        args->structureInputSize % sizeof(frame.rects[0]) != 0 ||
        args->scalarInput[0] >= kIOFBSwapMaxBuffers || args->scalarInput[1] > UINT32_MAX)
        return kIOReturnBadArgument;
    frame.buffer = (UInt32)args->scalarInput[0];
    frame.generation = (UInt32)args->scalarInput[1];
    frame.cookie = args->scalarInput[2];
    frame.count = args->structureInputSize / sizeof(frame.rects[0]);
    if (frame.count != 0)
        memcpy(frame.rects, args->structureInput, args->structureInputSize);
    bcopy(args->asyncReference, frame.reference, sizeof(frame.reference));
    return self->_owner->swapPresent(self, &frame);
}

void VirtIOGPUSwapClient::answer(OSAsyncReference64 reference, IOReturn result, UInt64 cookie)
{
    io_user_reference_t arguments[2] = {cookie, mach_absolute_time()};

    (void)sendAsyncResult64(reference, result, arguments, 2);
    (void)releaseAsyncReference64(reference);
}

IOReturn VirtIOGPUSwapClient::externalMethod(uint32_t selector,
                                             IOExternalMethodArgumentsOpaque *args)
{
    static const IOExternalMethodDispatch2022 methods[kIOFBSwapMethods] = {
        [kIOFBSwapGetInfo] = {&VirtIOGPUSwapClient::getInfo, 0, 0, 0, sizeof(IOFBSwapInfo), false,
                              NULL},
        [kIOFBSwapPresent] = {&VirtIOGPUSwapClient::present, 3, kIOUCVariableStructureSize, 0, 0,
                              true, NULL},
    };

    return dispatchExternalMethod(selector, args, methods, kIOFBSwapMethods, this, NULL);
}
