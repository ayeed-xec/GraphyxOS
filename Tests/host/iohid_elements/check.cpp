/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "device.h"

#include "IOHIDUsageTables.h"

static int checks, failures;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            printf("check.cpp:%d: failed: %s\n", __LINE__, #condition);                            \
        }                                                                                          \
    } while (0)

/* Eight modifiers, a byte of nothing and an array of six keys. */
static const std::vector<UInt8> keyboard = {
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25,
    0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x03, 0x95, 0x06,
    0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xc0,
};

/* One field of `bits` for the usages 0 to `last_usage` of a vendor's page. */
static std::vector<UInt8> one_field(UInt32 bits, UInt32 last_usage)
{
    return {
        0x06,
        0x00,
        0xff,
        0x09,
        0x01,
        0xa1,
        0x01,
        0x19,
        0x00,
        0x2a,
        (UInt8)last_usage,
        (UInt8)(last_usage >> 8),
        0x15,
        0x00,
        0x25,
        0x7f,
        0x77,
        (UInt8)bits,
        (UInt8)(bits >> 8),
        (UInt8)(bits >> 16),
        (UInt8)(bits >> 24),
        0x95,
        0x01,
        0x81,
        0x02,
        0xc0,
    };
}

/* The value that the queue saw last for a key, or -1. */
static int last_value(IOHIDElementContainer *device, const IOHIDEventQueue *queue, UInt32 usage)
{
    int value = -1;

    for (const IOHIDElementValue &entry : queue->values) {
        IOHIDElementPrivate *const element =
            (IOHIDElementPrivate *)device->getElements()->getObject(
                (UInt32)(uintptr_t)entry.cookie);

        if (element->getUsagePage() == kHIDPage_KeyboardOrKeypad && element->getUsage() == usage &&
            element->getReportSize() == 1)
            value = (int)entry.value[0];
    }
    return value;
}

static void keys()
{
    static const UInt8 a_and_b[] = {0x02, 0, 0x04, 0x05, 0, 0, 0, 0},
                       b[] = {0, 0, 0x05, 0, 0, 0, 0, 0};
    static const UInt8 unknown[] = {0, 0, 0x05, 0xff, 0xfe, 0x66, 0x80, 0x70};
    IOHIDEventQueue *const queue = new IOHIDEventQueue;
    IOHIDElementContainer *const device = open_device(keyboard, queue);
    int wrong = 0;

    CHECK(device && device->getMaxInputReportSize() == 8);
    if (device) {
        give_report(device, kIOHIDReportTypeInput, a_and_b, sizeof(a_and_b), 1);
        CHECK(last_value(device, queue, 0x04) == 1 && last_value(device, queue, 0x05) == 1);
        CHECK(last_value(device, queue, 0xe1) == 1);
        give_report(device, kIOHIDReportTypeInput, b, sizeof(b), 2);
        CHECK(last_value(device, queue, 0x04) == 0 && last_value(device, queue, 0x05) == 1);
        CHECK(last_value(device, queue, 0xe1) == 0);
        queue->values.clear();
        give_report(device, kIOHIDReportTypeInput, unknown, sizeof(unknown), 3);
        CHECK(last_value(device, queue, 0x05) == -1); /* still down, and nothing to say */
        for (size_t size = 1; size < sizeof(a_and_b); size++)
            give_report(device, kIOHIDReportTypeInput, a_and_b, size, 3 + size);
        CHECK(last_value(device, queue, 0x04) == -1); /* a report cut short presses no key */
        use_device(device);
        /* The data of an element are its own bytes; those of a key were as many as its array has.
         */
        for (unsigned i = device->getDataElementIndex(); i < device->getElements()->getCount();
             i++) {
            IOHIDElementPrivate *const element =
                (IOHIDElementPrivate *)device->getElements()->getObject(i);
            const OSData *const data = element->getDataValue(0);

            wrong += !data || data->getLength() != element->getByteSize();
        }
        CHECK(wrong == 0);
        device->release();
    }
    queue->release();
    CHECK(bytes_in_use == 0);
}

/* A program disposes of its queue while a key waits for space in it. */
static void queue_leaves()
{
    static const UInt8 a[] = {0, 0, 0x04, 0, 0, 0, 0, 0};
    IOHIDEventQueue *const queue = new IOHIDEventQueue;
    IOHIDElementContainer *const device = open_device(keyboard, NULL);
    IOHIDElementPrivate *key = NULL;

    CHECK(device != NULL);
    for (unsigned i = device->getDataElementIndex(); i < device->getElements()->getCount(); i++) {
        IOHIDElementPrivate *const element =
            (IOHIDElementPrivate *)device->getElements()->getObject(i);

        if (element->getUsagePage() == kHIDPage_KeyboardOrKeypad && element->getUsage() == 0x04)
            key = element;
    }
    CHECK(key != NULL);
    queue->elements = device->getElements();
    queue->leaves = key;
    key->addEventQueue(queue);
    give_report(device, kIOHIDReportTypeInput, a, sizeof(a), 1);
    CHECK(!key->hasEventQueue(queue)); /* only the address is compared */
    device->release();
    CHECK(bytes_in_use == 0);
}

/* A field for each usage of a page, small enough and too large (ADR-623). */
static void large_fields()
{
    static const struct {
        UInt32 bits, last_usage;
        bool works;
    } fields[] = {
        {8, 0xffff, true},      {32, 0xffff, true},     {65536, 0, true},        {524288, 0, true},
        {65536, 0xffff, false}, {65536, 0xfffd, false}, {524288, 0xffff, false}, {524289, 0, false},
    };

    for (const auto &field : fields) {
        IOHIDElementContainer *const device =
            open_device(one_field(field.bits, field.last_usage), NULL);

        if ((device != NULL) != field.works)
            printf("a field of %u bits for usages up to %u\n", field.bits, field.last_usage);
        CHECK((device != NULL) == field.works);
        if (device) {
            const std::vector<UInt8> report(device->getMaxInputReportSize(), 0x5a);

            CHECK(report.size() == field.bits / 8);
            CHECK(device->getElementValuesDescriptor()->getLength() <= 8 << 20);
            give_report(device, kIOHIDReportTypeInput, report.data(), report.size(), 1);
            device->release();
        }
        CHECK(bytes_in_use == 0);
    }
}

/* Whatever allocation fails, there is a device that works or none, and nothing is left. */
static void no_memory()
{
    static const UInt8 report[] = {0xff, 0, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09};
    long n = 0;
    bool failed = true;

    while (failed && n < 100000) {
        allocation_to_fail = ++n;
        IOHIDEventQueue *const queue = new IOHIDEventQueue;
        IOHIDElementContainer *const device = open_device(keyboard, queue);

        if (device) {
            give_report(device, kIOHIDReportTypeInput, report, sizeof(report), 1);
            use_device(device);
            device->release();
        }
        failed = allocation_to_fail == 0;
        allocation_to_fail = 0;
        queue->release();
        if (bytes_in_use != 0) {
            printf("allocation %ld: %zu bytes left\n", n, bytes_in_use);
            CHECK(bytes_in_use == 0);
            break;
        }
    }
    printf("iohid_elements: %ld allocations failed in turn\n", n - 1);
    CHECK(n > 20 && !failed);
}

int main()
{
    keys();
    queue_leaves();
    large_fields();
    no_memory();
    printf("iohid_elements: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
