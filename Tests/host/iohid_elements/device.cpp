/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "device.h"

size_t bytes_in_use;
long allocation_to_fail;

static OSBoolean yes, no;
OSBoolean *const kOSBooleanTrue = &yes, *const kOSBooleanFalse = &no;

OSBoolean *OSBoolean::withBoolean(bool value)
{
    OSBoolean *const boolean = value ? kOSBooleanTrue : kOSBooleanFalse;

    boolean->retain();
    return boolean;
}

void *take(size_t size)
{
    void *const memory = calloc(1, size ? size : 1);

    if (!memory)
        abort();
    bytes_in_use += size;
    return memory;
}

bool may_continue()
{
    return allocation_to_fail == 0 || --allocation_to_fail != 0;
}

void *may_take(size_t size)
{
    return may_continue() ? take(size) : NULL;
}

void give(void *memory, size_t size)
{
    bytes_in_use -= memory ? size : 0;
    ::free(memory);
}

extern "C" void *parser_calloc(size_t count, size_t size)
{
    return may_continue() ? calloc(count, size) : NULL;
}

bool IOHIDEventQueue::enqueue(void *data, UInt32 size)
{
    IOHIDElementCookie cookie;

    memcpy(&cookie, data, sizeof(cookie)); /* a value starts with it, at any multiple of 4 */

    const IOHIDElementPrivate *const element =
        (IOHIDElementPrivate *)elements->getObject((UInt32)(uintptr_t)cookie);
    IOHIDElementValue value = {};

    /* A program gets the bytes of this element and none of the next one. */
    if (!element || size > element->getElementValueSize())
        abort();
    memcpy(&value, data, min(size, sizeof(value)));
    values.push_back(value);
    if (leaves) {
        IOHIDElementPrivate *const from = leaves;

        leaves = NULL;
        from->removeEventQueue(this);
        release(); /* the client's own reference */
    }
    return true;
}

IOHIDElementContainer *open_device(const std::vector<UInt8> &descriptor, IOHIDEventQueue *queue)
{
    std::vector<UInt8> copy = descriptor;
    IOHIDElementContainer *const device =
        IOHIDElementContainer::withDescriptor(copy.data(), copy.size());

    if (device && queue)
        queue->elements = device->getElements();
    for (unsigned i = 0; device && queue && i < device->getElements()->getCount(); i++)
        ((IOHIDElementPrivate *)device->getElements()->getObject(i))->addEventQueue(queue);
    return device;
}

void give_report(IOHIDElementContainer *device, IOHIDReportType type, const UInt8 *bytes,
                 size_t size, AbsoluteTime time)
{
    UInt8 *const report = (UInt8 *)malloc(size);
    bool tickle = false;
    IOReturn error = kIOReturnSuccess;

    if (!report)
        abort();
    memcpy(report, bytes, size);
    device->processReport(type, device->getReportCount() > 1 ? report[0] : 0, report, (UInt32)size,
                          time, &tickle, 0, &error);
    ::free(report);
}

void use_device(IOHIDElementContainer *device)
{
    const UInt32 sizes[] = {device->getMaxInputReportSize(), device->getMaxOutputReportSize(),
                            device->getMaxFeatureReportSize()};
    OSArray *const elements = device->getElements();

    for (unsigned i = 0; i < elements->getCount(); i++) {
        IOHIDElementPrivate *const element = (IOHIDElementPrivate *)elements->getObject(i);
        IOHIDElementStruct description;

        if (element->getType() == kIOHIDElementTypeCollection)
            continue;
        (void)element->fillElementStruct(&description);
        element->setCalibration(0, 1, 0, 1, 0, 0, 0);
        (void)element->getValue(0);
        (void)element->getScaledValue(kIOHIDValueScaleTypePhysical);
        (void)element->getScaledFixedValue(kIOHIDValueScaleTypeCalibrated);
        (void)element->getScaledFixedValue(kIOHIDValueScaleTypeExponent);
        (void)element->getDataValue(0);
    }
    for (UInt32 type = 0; type < kIOHIDReportTypeCount; type++)
        for (int id = 0; id < 256; id += id < 3 ? 1 : 63) {
            IOBufferMemoryDescriptor *const report =
                IOBufferMemoryDescriptor::withOptions(kIOMemoryUnshared, sizes[type]);

            if (!report)
                continue;
            device->createReport((IOHIDReportType)type, (UInt8)id, report);
            report->release();
        }
}
