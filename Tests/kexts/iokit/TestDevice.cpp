/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "TestDevice.h"

#define super IOService

OSDefineMetaClassAndFinalStructors(TestChild, IOService);
OSDefineMetaClassAndFinalStructors(TestDevice, IOService);

TestChild *TestChild::withNumber(UInt64 number)
{
    TestChild *child = OSTypeAlloc(TestChild);

    if (!child)
        return NULL;
    if (!child->init() || !child->setProperty(kTestChildNumberKey, number, 64)) {
        child->release();
        return NULL;
    }
    child->_number = number;
    child->setName("test-child");
    return child;
}

bool TestDevice::start(IOService *provider)
{
    if (!super::start(provider))
        return false;
    _lock = IOLockAlloc();
    _children = OSArray::withCapacity(4);
    if (!_lock || !_children || !publishProperties()) {
        super::stop(provider);
        return false;
    }
    setName("test-device");
    clientsChanged(0);
    registerService();
    return true;
}

void TestDevice::free()
{
    OSSafeReleaseNULL(_children);
    if (_lock)
        IOLockFree(_lock);
    super::free();
}

/* One of every type a property can have, at its limits. */
bool TestDevice::publishProperties()
{
    static const UInt8 bytes[] = {0x00, 0x01, 0x7f, 0x80, 0xff};
    OSDictionary *all = OSDictionary::withCapacity(16);
    OSDictionary *inner = OSDictionary::withCapacity(2);
    OSArray *array = OSArray::withCapacity(4);
    OSSet *set = OSSet::withCapacity(2);
    OSString *shared = OSString::withCString("shared");
    OSData *big = OSData::withCapacity(kTestBigDataSize);
    bool good = all && inner && array && set && shared && big;

    if (good) {
        for (UInt32 i = 0; i < kTestBigDataSize && good; i++) {
            const UInt8 byte = (UInt8)(i * 7);
            good = big->appendBytes(&byte, 1);
        }
        set->setObject(shared);
        array->setObject(shared);
        array->setObject(shared);
        array->setObject(kOSBooleanTrue);
        inner->setObject("Shared", shared);
        inner->setObject("Array", array);
        all->setObject("Inner", inner);
        all->setObject("Array", array);
        all->setObject("Set", set);
        all->setObject("Big", big);
        all->setObject("True", kOSBooleanTrue);
        all->setObject("False", kOSBooleanFalse);
    }
    struct {
        const char *name;
        OSObject *value;
    } fresh[] = {
        {"EmptyArray", OSArray::withCapacity(0)},
        {"EmptyData", OSData::withBytes(bytes, 0)},
        {"EmptyDictionary", OSDictionary::withCapacity(0)},
        {"EmptyString", OSString::withCString("")},
        {"Data", OSData::withBytes(bytes, sizeof(bytes))},
        {"Markup", OSString::withCString("<a href=\"b\">&amp;</a> & 'c'")},
        {"Unicode", OSString::withCString("\xc3\xa9\xe2\x82\xac\xf0\x9f\x8e\xb9")},
        {"Symbol", const_cast<OSSymbol *>(OSSymbol::withCString("a symbol"))},
        {"Number8", OSNumber::withNumber(0x80, 8)},
        {"Number16", OSNumber::withNumber(0x8000, 16)},
        {"Number32", OSNumber::withNumber(0x80000000, 32)},
        {"Number64", OSNumber::withNumber(0x8000000000000001, 64)},
    };
    for (auto &property : fresh) {
        good = good && property.value && all->setObject(property.name, property.value);
        OSSafeReleaseNULL(property.value);
    }
    if (good)
        good = setProperty("Test", all);
    OSSafeReleaseNULL(all);
    OSSafeReleaseNULL(inner);
    OSSafeReleaseNULL(array);
    OSSafeReleaseNULL(set);
    OSSafeReleaseNULL(shared);
    OSSafeReleaseNULL(big);
    return good;
}

IOReturn TestDevice::setProperties(OSObject *properties)
{
    if (!OSDynamicCast(OSDictionary, properties))
        return kIOReturnBadArgument;
    return setProperty(kTestWrittenKey, properties) ? kIOReturnSuccess : kIOReturnNoMemory;
}

void TestDevice::clientsChanged(int by)
{
    IOLockLock(_lock);
    _clients += by;
    setProperty(kTestClientsKey, (UInt64)_clients, 32);
    IOLockUnlock(_lock);
}

IOReturn TestDevice::makeChild(UInt64 number)
{
    TestChild *child = copyChild(number);

    if (child) {
        child->release();
        return kIOReturnExclusiveAccess;
    }
    child = TestChild::withNumber(number);
    if (!child)
        return kIOReturnNoMemory;
    if (!child->attach(this)) {
        child->release();
        return kIOReturnNoResources;
    }
    IOLockLock(_lock);
    _children->setObject(child);
    IOLockUnlock(_lock);
    child->registerService();
    child->release();
    return kIOReturnSuccess;
}

/* One that has begun to end is not found, and leaves the list here. */
TestChild *TestDevice::copyChild(UInt64 number)
{
    TestChild *found = NULL;

    IOLockLock(_lock);
    for (UInt32 i = _children->getCount(); i-- > 0;) {
        TestChild *child = OSRequiredCast(TestChild, _children->getObject(i));

        if (child->isInactive()) {
            _children->removeObject(i);
        }
        else if (child->number() == number) {
            found = child;
            found->retain();
        }
    }
    IOLockUnlock(_lock);
    return found;
}

/* What Kernel/kext.sh names in the module's kmod_info. */
extern "C" kern_return_t iokit_test_start(struct kmod_info *, void *);
extern "C" kern_return_t iokit_test_stop(struct kmod_info *, void *);

extern "C" kern_return_t iokit_test_start(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}

extern "C" kern_return_t iokit_test_stop(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}
