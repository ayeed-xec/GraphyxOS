/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The way of a key and of a movement through IOHIDFamily, as process 1
 * (Tests/boot/smoke-input.sh). The program makes a keyboard and a mouse with
 * IOHIDResource, sends their reports, and reads the events from the queue that the
 * event server reads. Without entitlements (/bin/denied) every connection is refused.
 */

#include <device/device_types.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <mach/ndr.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <IOKit/IODataQueueShared.h>
#include <IOKit/IOReturn.h>
#include <IOKit/IOTypes.h>

#include "../userland/check.h"
#include "input.h"

#define KEYS 10000
#define BATCH 32

/* IOHIDResourceUserClient.h, IOHIDEventServiceUserClient.h, IOHIDShared.h,
   IOHIDLibUserClient.h, IOHIDUserClient.cpp */
enum { kCopyEvent = 2 };
enum { kServerConnect = 0, kParamConnect = 1, kEventSystemConnect = 3 };
enum { kCreateShmem = 0, kSetEventsEnable = 1, kShmemVersion = 4 };
enum { kPostEvent = 3, kSetMouseLocation = 4, kGetState = 5, kSetState = 6 };
enum { kAddScreen = 7, kRemoveScreen = 8, kSetScreen = 9, kContinuousCursor = 11 };
enum { kCreateEventQueue = 0, kKernelQueue = 0 };

/* A keyboard and a mouse as the HID specification describes them (appendix B and E), the mouse
   with a wheel. */
static const uint8_t keyboard_descriptor[] = {
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25,
    0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x06,
    0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xc0,
};
static const uint8_t mouse_descriptor[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19,
    0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x05, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09,
    0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06, 0xc0, 0xc0,
};

static const uint8_t keypad_descriptor[] = {
    0x05, 0x01, 0x09, 0x07, 0xa1, 0x01, 0x05, 0x07, 0x19, 0x53, 0x29, 0x63,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x11, 0x81, 0x02, 0xc0,
};
/* A consumer control with the letters of a keyboard. */
static const uint8_t remote_descriptor[] = {
    0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01, 0x05, 0x07, 0x19, 0x04, 0x29, 0x1d,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x1a, 0x81, 0x02, 0xc0,
};
/* One byte of a kind nobody knows: a device that every program of the user may open. */
static const uint8_t vendor_descriptor[] = {
    0x06, 0x00, 0xff, 0x09, 0x01, 0xa1, 0x01, 0x09, 0x02, 0x15,
    0x00, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, 0xc0,
};

/* Two pens, the first in report 1 and the second in report 2: tip, barrel switch and whether it is
   in range, and where it is. */
#define PEN(report)                                                                                \
    0x09, 0x20, 0xa1, 0x00, 0x85, (report), 0x05, 0x0d, 0x09, 0x42, 0x09, 0x44, 0x09, 0x32, 0x15,  \
        0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x03, 0x81, 0x02, 0x95, 0x05, 0x81, 0x01, 0x05, 0x01,  \
        0x09, 0x30, 0x09, 0x31, 0x26, 0xff, 0x7f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02, 0x05, 0x0d,  \
        0xc0
static const uint8_t pen_descriptor[] = {0x05, 0x0d, 0x09, 0x02, 0xa1, 0x01, PEN(1), PEN(2), 0xc0};

/* An older event (NXEvent, IOLLEvent.h) travels inside of a vendor event. */
enum { kVendorPage = 44, kVendorUsage = 46, kVendorData = 56, kUsageOldEvent = 0x17 };
enum { kOldType = kVendorData, kOldProcess = kVendorData + 36, kOldKey = kVendorData + 48 };
/* struct evioLLEvent (IOHIDShared.h) and the int that its caller adds. */
enum { kPostType = 4, kPostKey = 20, kPostSize = 72 };
enum { kKeyDown = 10, kKeyUp = 11 };

mach_port_t io_main;

uint32_t u32(const uint8_t *event, uint32_t at)
{
    uint32_t value;

    memcpy(&value, event + at, sizeof(value));
    return value;
}

uint16_t u16(const uint8_t *event, uint32_t at)
{
    uint16_t value;

    memcpy(&value, event + at, sizeof(value));
    return value;
}

kern_return_t call(mach_port_t connection, uint32_t selector, uint64_t scalar, uint32_t scalars,
                   const void *in, uint32_t in_size)
{
    io_struct_inband_t data;
    io_scalar_inband64_t values;
    mach_msg_type_number_t size = 0, count = 0;
    mach_vm_size_t none = 0;

    io_scalar_inband64_t arguments = {scalar};
    /* What is too long for a message stays where it is, and the kernel maps it. */
    const int is_long = in_size > sizeof(io_struct_inband_t);

    return io_connect_method(connection, selector, arguments, scalars, (char *)(uintptr_t)in,
                             is_long ? 0 : in_size, is_long ? (mach_vm_address_t)(uintptr_t)in : 0,
                             is_long ? in_size : 0, data, &size, values, &count, 0, &none);
}

kern_return_t open_connection(mach_port_t service, uint32_t type, mach_port_t *connection)
{
    kern_return_t result = KERN_FAILURE, kr;

    *connection = MACH_PORT_NULL;
    kr = io_service_open_extended(service, mach_task_self(), type, NDR_record, NULL, 0, &result,
                                  connection);
    return kr != KERN_SUCCESS ? kr : result;
}

/* The service that `matching` describes; it may come later. */
mach_port_t find(const char *matching, int tries)
{
    kern_return_t result = KERN_FAILURE;
    mach_port_t service = MACH_PORT_NULL;

    while (tries-- > 0) {
        if (io_service_get_matching_service_ool(io_main, (char *)(uintptr_t)matching,
                                                (mach_msg_type_number_t)strlen(matching) + 1,
                                                &result, &service) == KERN_SUCCESS &&
            result == KERN_SUCCESS && service != MACH_PORT_NULL)
            return service;
        if (tries > 0)
            usleep(50000);
    }
    return MACH_PORT_NULL;
}

mach_port_t find_class(const char *name)
{
    char matching[160];

    snprintf(matching, sizeof(matching),
             "<dict><key>IOProviderClass</key><string>%s</string></dict>", name);
    return find(matching, 1200);
}

/* What there is of our device with this number: the device itself, or its events. */
mach_port_t find_part(const char *class_name, uint32_t product, int tries)
{
    char matching[320];

    snprintf(matching, sizeof(matching),
             "<dict><key>IOProviderClass</key><string>%s</string>"
             "<key>IOPropertyMatch</key><dict><key>VendorID</key><integer>%u</integer>"
             "<key>ProductID</key><integer>%u</integer></dict></dict>",
             class_name, VENDOR, product);
    return find(matching, tries);
}

mach_port_t find_events(uint32_t product, int tries)
{
    return find_part("IOHIDEventService", product, tries);
}

/* A device with this descriptor. A refusal comes back; the connection stays. */
kern_return_t create(struct device *device, uint32_t product, const uint8_t *descriptor,
                     uint32_t size)
{
    static char text[1 << 18];
    size_t at;

    at = (size_t)snprintf(text, sizeof(text),
                          "<dict><key>VendorID</key><integer>%u</integer>"
                          "<key>ProductID</key><integer>%u</integer>"
                          "<key>ReportDescriptor</key><data format=\"hex\">",
                          VENDOR, product);
    for (uint32_t i = 0; i < size; i++)
        at += (size_t)snprintf(text + at, sizeof(text) - at, "%02x", descriptor[i]);
    at += (size_t)snprintf(text + at, sizeof(text) - at, "</data></dict>");
    return call(device->maker, kCreateDevice, 0, 1, text, (uint32_t)at + 1);
}

/* The queue `type` of the connection, mapped, and the port that says when it has events. */
void map_queue(struct device *device, uint32_t type)
{
    mach_vm_address_t address = 0;
    mach_vm_size_t size = 0;

    CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &device->port) ==
          KERN_SUCCESS);
    CHECK(mach_port_insert_right(mach_task_self(), device->port, device->port,
                                 MACH_MSG_TYPE_MAKE_SEND) == KERN_SUCCESS);
    CHECK(io_connect_map_memory_into_task(device->events, type, mach_task_self(), &address, &size,
                                          kIOMapAnywhere) == KERN_SUCCESS);
    CHECK(io_connect_set_notification_port(device->events, type, device->port, 0) == KERN_SUCCESS);
    device->queue = (IODataQueueMemory *)(uintptr_t)address;
}

static int open_events(struct device *device, uint32_t product)
{
    device->service = find_events(product, 1200);
    CHECK(device->service != MACH_PORT_NULL);
    CHECK(open_connection(device->service, 0, &device->events) == KERN_SUCCESS);
    map_queue(device, 0);
    CHECK(call(device->events, kOpenEvents, 0, 1, NULL, 0) == KERN_SUCCESS);
    return failures == 0;
}

/* The next event, copied to `event`; 0 when none comes for so many milliseconds. */
uint32_t next(struct device *device, uint8_t *event, uint32_t room, uint32_t wait)
{
    IODataQueueMemory *queue = device->queue;
    struct {
        mach_msg_header_t header;
        uint8_t rest[64];
    } message;
    kern_return_t kr;

    for (;;) {
        uint32_t head = __atomic_load_n(&queue->head, __ATOMIC_RELAXED);
        uint32_t tail = __atomic_load_n(&queue->tail, __ATOMIC_ACQUIRE);
        const uint32_t header = (uint32_t)offsetof(IODataQueueEntry, data);
        IODataQueueEntry *entry;
        uint32_t size, after;

        if (head == tail) {
            /* The kernel looks at the head after it wrote the tail; so do we, the other way. */
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            if (__atomic_load_n(&queue->tail, __ATOMIC_ACQUIRE) != head)
                continue;
            kr = mach_msg(&message.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(message),
                          device->port, wait, MACH_PORT_NULL);
            if (kr != MACH_MSG_SUCCESS) {
                if (kr != MACH_RCV_TIMED_OUT)
                    printf("input: no message: %#x\n", kr);
                return 0;
            }
            continue;
        }
        entry = (IODataQueueEntry *)(void *)((uint8_t *)queue->queue + head);
        if (queue->queueSize - head < header || entry->size > queue->queueSize - head - header) {
            entry = queue->queue; /* it did not fit at the end, so it is at the start */
            head = 0;
        }
        size = entry->size;
        if (size > room)
            return 0;
        memcpy(event, &entry->data, size);
        after = head + header + size;
        __atomic_store_n(&queue->head, after, __ATOMIC_RELEASE);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        return size;
    }
}

kern_return_t report(struct device *device, const uint8_t *bytes, uint32_t size)
{
    return call(device->maker, kHandleReport, 0, 1, bytes, size);
}

/* Every key goes down and up. The letters come back in order and none is missing. */
static void type_keys(struct device *keyboard)
{
    uint8_t event[512], keys[8] = {0};
    uint32_t wrong = 0, sent = 0, got = 0;

    while (got < 2 * KEYS && wrong == 0) {
        for (int i = 0; i < BATCH && sent < 2 * KEYS; i++, sent++) {
            keys[2] = sent % 2 ? 0 : (uint8_t)(4 + sent / 2 % 26);
            if (report(keyboard, keys, sizeof(keys)) != KERN_SUCCESS)
                wrong++;
        }
        while (got < sent && wrong == 0) {
            const uint32_t size = next(keyboard, event, sizeof(event), 10000);

            if (size < kKeyboardDown + 4 || u32(event, kEventType) != kTypeKeyboard ||
                u16(event, kKeyboardPage) != 7 || u16(event, kKeyboardUsage) != 4 + got / 2 % 26 ||
                (u32(event, kKeyboardDown) & 1) != 1 - got % 2) {
                wrong++;
                printf("input: event %u of %u bytes: type %u, page %u, usage %u, down %u\n", got,
                       size, size ? u32(event, kEventType) : 0,
                       size ? u16(event, kKeyboardPage) : 0, size ? u16(event, kKeyboardUsage) : 0,
                       size ? u32(event, kKeyboardDown) : 0);
            }
            got++;
        }
    }
    CHECK(wrong == 0 && got == 2 * KEYS);
    printf("input: %u key events in order\n", got);
}

/* The keys that one report changes, in any order: each once, all down or all up. */
static void expect_keys(struct device *keyboard, const uint8_t *usages, uint32_t count,
                        uint32_t down)
{
    uint8_t event[512];
    uint32_t seen = 0;

    for (uint32_t i = 0; i < count; i++) {
        const uint32_t size = next(keyboard, event, sizeof(event), 10000);
        uint32_t key = 0;

        CHECK(size >= kKeyboardDown + 4 && u32(event, kEventType) == kTypeKeyboard &&
              u16(event, kKeyboardPage) == 7 && (u32(event, kKeyboardDown) & 1) == down);
        while (key < count && usages[key] != u16(event, kKeyboardUsage))
            key++;
        CHECK(key < count && (seen & 1u << key) == 0);
        seen |= 1u << key;
    }
    CHECK(seen == (1u << count) - 1);
}

/* Two modifiers and six keys together, and a seventh: the keyboard then says that it cannot
   tell which (HID usage tables, 0x01), and no key may go up for that. */
static void hold_keys(struct device *keyboard)
{
    static const uint8_t held[8] = {0x82, 0, 4, 5, 6, 7, 8, 9};
    static const uint8_t too_many[8] = {0x82, 0, 1, 1, 1, 1, 1, 1};
    static const uint8_t shift[8] = {0x02}, none[8] = {0};
    static const uint8_t all[] = {0xe1, 0xe7, 4, 5, 6, 7, 8, 9};
    static const uint8_t released[] = {0xe7, 4, 5, 6, 7, 8, 9};

    CHECK(report(keyboard, held, sizeof(held)) == KERN_SUCCESS);
    expect_keys(keyboard, all, sizeof(all), 1);
    CHECK(report(keyboard, too_many, sizeof(too_many)) == KERN_SUCCESS);
    CHECK(report(keyboard, shift, sizeof(shift)) == KERN_SUCCESS);
    expect_keys(keyboard, released, sizeof(released), 0);
    CHECK(report(keyboard, none, sizeof(none)) == KERN_SUCCESS);
    expect_keys(keyboard, all, 1, 0);
    printf("input: eight keys held and released\n");
}

static void move_mouse(struct device *mouse)
{
    static const int8_t moves[][4] = {{0, 5, -3}, {0, -127, 127}, {1, 0, 0}, {1, 1, 1}, {0, 0, 0}};
    static const int8_t turns[] = {1, -3, 127, -127};
    uint8_t event[512];

    for (size_t i = 0; i < sizeof(moves) / sizeof(moves[0]); i++) {
        uint32_t size;

        CHECK(report(mouse, (const uint8_t *)moves[i], 4) == KERN_SUCCESS);
        size = next(mouse, event, sizeof(event), 10000);
        CHECK(size >= kPointerButtons + 4 && u32(event, kEventType) == kTypePointer);
        if (failures)
            return;
        const int32_t x = (int32_t)u32(event, kPointerX), y = (int32_t)u32(event, kPointerY);
        const uint32_t buttons = u32(event, kPointerButtons);

        CHECK(x == moves[i][1] * 65536 && y == moves[i][2] * 65536 &&
              buttons == (uint32_t)moves[i][0]);
        printf("input: moved by %.3f, %.3f with buttons %x\n", x / 65536.0, y / 65536.0, buttons);
    }
    for (size_t i = 0; i < sizeof(turns) / sizeof(turns[0]); i++) {
        const uint8_t turn[4] = {0, 0, 0, (uint8_t)turns[i]};

        CHECK(report(mouse, turn, sizeof(turn)) == KERN_SUCCESS);
        CHECK(next(mouse, event, sizeof(event), 10000) >= kPointerY + 4);
        printf("input: event %u, turned by %.3f, %.3f\n", u32(event, kEventType),
               (int32_t)u32(event, kPointerX) / 65536.0, (int32_t)u32(event, kPointerY) / 65536.0);
        CHECK(u32(event, kEventType) == kTypeScroll && u32(event, kPointerX) == 0 &&
              (int32_t)u32(event, kPointerY) == turns[i] * 65536);
    }
}

static void unplug(struct device *device, uint32_t product);

enum { kTip = 1, kBarrel = 2, kInRange = 4 };

static void move_pen(struct device *pens, uint8_t pen, uint8_t state, uint16_t x, uint16_t y)
{
    const uint8_t bytes[] = {
        pen, state, (uint8_t)x, (uint8_t)(x >> 8), (uint8_t)y, (uint8_t)(y >> 8)};

    CHECK(report(pens, bytes, sizeof(bytes)) == KERN_SUCCESS);
}

/* The next event is a pointer at `x`, `y` of the range of the pens, with these buttons down. */
static void expect_pen(struct device *pens, uint16_t x, uint16_t y, uint32_t buttons)
{
    uint8_t event[512];
    const uint32_t size = next(pens, event, sizeof(event), 10000);
    const int32_t at[] = {(int32_t)(x * 65536u / 32767), (int32_t)(y * 65536u / 32767)};

    CHECK(size >= kPointerButtons + 4 && u32(event, kEventType) == kTypePointer);
    if (size < kPointerButtons + 4)
        return;
    CHECK(abs((int32_t)u32(event, kPointerX) - at[0]) <= 3);
    CHECK(abs((int32_t)u32(event, kPointerY) - at[1]) <= 3);
    CHECK(u32(event, kPointerButtons) == buttons);
}

/* A pen lifted from the tablet with its tip down lets go of the button where it was last, and says
   so once. The other pen, out of range all the while, ends nothing. */
static void lift_pens(mach_port_t resource)
{
    struct device pens = {0};

    CHECK(open_connection(resource, 0, &pens.maker) == KERN_SUCCESS);
    CHECK(create(&pens, 6, pen_descriptor, sizeof(pen_descriptor)) == KERN_SUCCESS);
    if (failures != 0 || !open_events(&pens, 6))
        return;
    move_pen(&pens, 1, kInRange, 1000, 2000);
    expect_pen(&pens, 1000, 2000, 0);
    move_pen(&pens, 1, kInRange | kTip | kBarrel, 3000, 4000);
    expect_pen(&pens, 3000, 4000, 3);
    move_pen(&pens, 2, 0, 9, 9);
    move_pen(&pens, 1, kInRange | kTip, 5000, 6000);
    expect_pen(&pens, 5000, 6000, 1);
    /* What a pen says of its place when it is away is not where it was. */
    move_pen(&pens, 1, 0, 0, 0);
    expect_pen(&pens, 5000, 6000, 0);
    move_pen(&pens, 1, 0, 1, 1);
    /* Not pressed, it leaves without a word. */
    move_pen(&pens, 2, kInRange, 7000, 8000);
    expect_pen(&pens, 7000, 8000, 0);
    move_pen(&pens, 2, 0, 0, 0);
    move_pen(&pens, 1, kInRange, 9000, 10000);
    expect_pen(&pens, 9000, 10000, 0);
    unplug(&pens, 6);
    if (failures == 0)
        printf("input: a pen that leaves lets go\n");
}

/* Ask the driver for an event of this kind like the serialized one in `asked`. */
static kern_return_t copy_event(struct device *device, uint32_t type, const uint8_t *asked,
                                uint32_t size, io_struct_inband_t answer)
{
    uint64_t arguments[] = {type, 0};
    io_scalar_inband64_t values;
    mach_msg_type_number_t answer_size = 512, count = 0;
    mach_vm_size_t none = 0;
    kern_return_t kr;

    memset(answer, 0, 512);
    kr = io_connect_method(device->events, kCopyEvent, arguments, 2, (char *)(uintptr_t)asked, size,
                           0, 0, answer, &answer_size, values, &count, 0, &none);
    CHECK(kr != KERN_SUCCESS || answer_size >= kKeyboardDown + 4);
    return kr;
}

static kern_return_t copy_key(struct device *keyboard, const uint8_t *asked, uint32_t size,
                              uint32_t *type)
{
    io_struct_inband_t answer;
    const kern_return_t kr = copy_event(keyboard, kTypeKeyboard, asked, size, answer);

    *type = u32((const uint8_t *)answer, kEventType);
    return kr;
}

enum { kKeySize = 60 };

/* One serialized event about a key of a keyboard, to ask with. */
static void name_key(uint8_t event[kKeySize], uint16_t usage)
{
    const uint32_t size = kKeySize - kPrefix, type = kTypeKeyboard, one = 1;
    const uint16_t page = 7;

    memset(event, 0, kKeySize);
    memcpy(event + 24, &one, sizeof(one)); /* one event */
    memcpy(event + kPrefix, &size, sizeof(size));
    memcpy(event + kEventType, &type, sizeof(type));
    memcpy(event + kKeyboardPage, &page, sizeof(page));
    memcpy(event + kKeyboardUsage, &usage, sizeof(usage));
}

/* Whether the driver says that the key is down now, whatever is in the queue; 2 for no answer. */
static uint32_t is_down(struct device *keyboard, uint16_t usage)
{
    uint8_t asked[kKeySize];
    io_struct_inband_t answer;
    const uint8_t *const event = (const uint8_t *)answer;

    name_key(asked, usage);
    if (copy_event(keyboard, kTypeKeyboard, asked, sizeof(asked), answer) != KERN_SUCCESS ||
        u32(event, kEventType) != kTypeKeyboard || u16(event, kKeyboardPage) != 7 ||
        u16(event, kKeyboardUsage) != usage)
        return 2;
    return u32(event, kKeyboardDown) & 1;
}

/* The bytes that wait in the queue. */
static uint32_t waiting(const struct device *device)
{
    const uint32_t head = __atomic_load_n(&device->queue->head, __ATOMIC_RELAXED);
    const uint32_t tail = __atomic_load_n(&device->queue->tail, __ATOMIC_ACQUIRE);

    return tail >= head ? tail - head : device->queue->queueSize - head + tail;
}

/* Whether the port has a message, which is taken. */
static int woken(struct device *device)
{
    struct {
        mach_msg_header_t header;
        uint8_t rest[64];
    } message;

    return mach_msg(&message.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(message),
                    device->port, 0, MACH_PORT_NULL) == MACH_MSG_SUCCESS;
}

/* Nobody reads while more keys are typed than the queue has room for. What came first is there, in
   order; what is lost is lost for good, and the reader finds out by itself: it is woken, the queue
   is more than half full, and the driver knows which keys are down. */
static void overflow(struct device *keyboard)
{
    enum { kTyped = 600, kBefore = 0x1d, kAfter = 0x1b }; /* z goes up, x goes down unseen */
    static const uint8_t none[8] = {0};
    uint8_t event[512], keys[8] = {0};

    for (uint32_t round = 0; round < 3 && failures == 0; round++) {
        uint32_t got = 0, size;

        while (woken(keyboard))
            ;
        keys[2] = kBefore;
        CHECK(report(keyboard, keys, sizeof(keys)) == KERN_SUCCESS);
        CHECK(next(keyboard, event, sizeof(event), 10000) != 0 && waiting(keyboard) == 0);
        CHECK(is_down(keyboard, kBefore) == 1 && is_down(keyboard, kAfter) == 0);
        while (woken(keyboard))
            ;
        for (uint32_t i = 0; i < kTyped; i++) {
            /* The letter that is typed is beside z, which stays down. */
            keys[3] = i % 2 ? 0 : (uint8_t)(4 + i / 2 % 20);
            CHECK(report(keyboard, keys, sizeof(keys)) == KERN_SUCCESS);
            if (i == 20) /* the message for the first event, and then none until it is full */
                CHECK(woken(keyboard) && !woken(keyboard));
        }
        keys[2] = kAfter;
        keys[3] = 0;
        CHECK(report(keyboard, keys, sizeof(keys)) == KERN_SUCCESS);
        CHECK(woken(keyboard));
        size = waiting(keyboard);
        printf("input: a full queue has %u of %u bytes\n", size, keyboard->queue->queueSize);
        CHECK(size > keyboard->queue->queueSize / 2);
        /* The driver answers for now, also with all those events unread. */
        CHECK(is_down(keyboard, kBefore) == 0 && is_down(keyboard, kAfter) == 1);
        while ((size = next(keyboard, event, sizeof(event), 0)) != 0) {
            CHECK(size >= kKeyboardDown + 4 && u32(event, kEventType) == kTypeKeyboard &&
                  u16(event, kKeyboardUsage) == 4 + got / 2 % 20 &&
                  (u32(event, kKeyboardDown) & 1) == 1 - got % 2);
            got++;
        }
        printf("input: %u of %u events were kept\n", got, kTyped + 2);
        CHECK(got > 100 && got < kTyped);
        CHECK(is_down(keyboard, kBefore) == 0 && is_down(keyboard, kAfter) == 1);
        /* From here on it is as before. */
        CHECK(report(keyboard, none, sizeof(none)) == KERN_SUCCESS);
        CHECK(next(keyboard, event, sizeof(event), 10000) != 0 &&
              u16(event, kKeyboardUsage) == kAfter && (u32(event, kKeyboardDown) & 1) == 0);
        CHECK(is_down(keyboard, kAfter) == 0 && waiting(keyboard) == 0);
        keys[2] = 0;
    }
}

/* The driver has no answer for buttons: who may have lost one lets go of it. */
static void ask_mouse(struct device *mouse)
{
    static const uint8_t press[4] = {1, 0, 0, 0}, none[4] = {0};
    uint8_t event[512];
    io_struct_inband_t answer;
    uint32_t size;

    CHECK(report(mouse, press, sizeof(press)) == KERN_SUCCESS);
    size = next(mouse, event, sizeof(event), 10000);
    CHECK(size >= kPointerButtons + 4 && u32(event, kPointerButtons) == 1);
    CHECK(copy_event(mouse, kTypePointer, event, size, answer) != KERN_SUCCESS);
    CHECK(report(mouse, none, sizeof(none)) == KERN_SUCCESS);
    CHECK(next(mouse, event, sizeof(event), 10000) != 0);
}

/* An event from a program is not to be trusted either: cut, of any type, of any size. */
static void hostile_events(struct device *keyboard)
{
    enum { size = kKeySize, event_size = kPrefix };
    static const uint32_t sizes[] = {0, 1, 8, 15, 16, 24, 31, 33, 0x7fffffff, 0xffffffff};
    uint8_t good[size], bad[size];
    uint32_t type;

    name_key(good, 4);
    CHECK(copy_key(keyboard, good, size, &type) == KERN_SUCCESS && type == kTypeKeyboard);
    for (uint32_t cut = 0; cut < size; cut++)
        CHECK(copy_key(keyboard, good, cut, &type) != KERN_SUCCESS);
    for (uint32_t kind = 0; kind <= 64; kind++) {
        for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
            memcpy(bad, good, size);
            memcpy(bad + kEventType, &kind, sizeof(kind));
            memcpy(bad + event_size, &sizes[i], sizeof(sizes[i]));
            CHECK(copy_key(keyboard, bad, size, &type) != KERN_SUCCESS);
        }
    }
    CHECK(copy_key(keyboard, good, size, &type) == KERN_SUCCESS && type == kTypeKeyboard);
    printf("input: hostile events are refused\n");
}

/* A key that the event server posts comes back to it and says which process sent it. Another
   program cannot post, and root is not the user at the console either (ADR-625). */
static void post_keys(mach_port_t system, mach_port_t poster)
{
    static const uint32_t types[] = {kKeyDown, kKeyUp};
    struct device server = {0};
    io_struct_inband_t data;
    io_scalar_inband64_t token;
    mach_msg_type_number_t size = 0, count = 1;
    mach_vm_size_t none = 0;
    uint64_t arguments[] = {kKernelQueue, 16384};
    mach_port_t other;
    uint8_t event[512];

    CHECK(open_connection(system, kEventSystemConnect, &server.events) == KERN_SUCCESS);
    CHECK(io_connect_method(server.events, kCreateEventQueue, arguments, 2, NULL, 0, 0, 0, data,
                            &size, token, &count, 0, &none) == KERN_SUCCESS);
    if (failures)
        return;
    map_queue(&server, (uint32_t)token[0]);
    CHECK(open_connection(system, kParamConnect, &other) == KERN_SUCCESS);
    for (uint32_t i = 0; i < 2 && failures == 0; i++) {
        uint8_t post[kPostSize] = {0};
        const uint16_t key = 0x24;

        memcpy(post + kPostType, &types[i], sizeof(types[i]));
        memcpy(post + kPostKey, &key, sizeof(key));
        CHECK(call(other, kPostEvent, 0, 0, post, sizeof(post)) == kIOReturnNotPrivileged);
        CHECK(call(poster, kPostEvent, 0, 0, post, sizeof(post)) == KERN_SUCCESS);
        /* Others post here as well, for example the state of the lock keys. */
        do {
            size = next(&server, event, sizeof(event), 10000);
        } while (size >= kOldKey + 2 && u32(event, kOldProcess) != (uint32_t)getpid());
        CHECK(size >= kOldKey + 2 && u32(event, kEventType) == kTypeVendor &&
              u16(event, kVendorPage) == 0xff00 && u16(event, kVendorUsage) == kUsageOldEvent);
        CHECK(u32(event, kOldType) == types[i] && u16(event, kOldKey) == key);
    }
    CHECK(io_service_close(other) == KERN_SUCCESS);
    CHECK(io_service_close(server.events) == KERN_SUCCESS);
    printf("input: posted a key\n");
}

/* The time for five reports of a device with `fields` array fields of two bits, all of
   which change each time, in nanoseconds; 0 when something fails. They are buttons: for a
   keyboard the value 1 is an error and ends the work early. */
static uint64_t array_report_time(mach_port_t resource, uint32_t product, uint16_t fields)
{
    const uint8_t low = (uint8_t)fields, high = (uint8_t)(fields >> 8);
    const uint8_t descriptor[] = {
        0x06, 0x00, 0xff, 0x09, 0x01, 0xa1, 0x01, 0x05, 0x09, 0x19, 0x01, 0x29, 0x02,
        0x15, 0x01, 0x25, 0x02, 0x75, 0x02, 0x96, low,  high, 0x81, 0x00, 0xc0,
    };
    static uint8_t bytes[4096];
    struct device device = {0};
    uint64_t total = 0;
    int refused = 0;

    CHECK(open_connection(resource, 0, &device.maker) == KERN_SUCCESS);
    CHECK(create(&device, product, descriptor, sizeof(descriptor)) == KERN_SUCCESS);
    for (int i = 0; i < 5; i++) {
        uint64_t from, took;

        memset(bytes, i % 2 ? 0xaa : 0x55, sizeof(bytes)); /* every field 2, or every field 1 */
        from = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        refused |= report(&device, bytes, fields / 4) != KERN_SUCCESS;
        took = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - from;
        total += took;
        printf("input: %u fields, report %d: %llu us\n", fields, i, took / 1000);
    }
    CHECK(io_service_close(device.maker) == KERN_SUCCESS);
    CHECK(mach_port_deallocate(mach_task_self(), device.maker) == KERN_SUCCESS);
    return refused ? 0 : total;
}

/* Sixteen times the fields may take sixteen times as long, but not 256 times. */
static void long_arrays(mach_port_t resource)
{
    const uint64_t some = array_report_time(resource, 200, 1000);
    const uint64_t many = array_report_time(resource, 201, 16000);

    printf("input: five reports of 1000 fields take %llu us, of 16000 fields %llu us\n",
           some / 1000, many / 1000);
    CHECK(some > 0 && many < 64 * some);
}

/* Descriptors that no honest device has. The kernel refuses them or lives with them. */
static void hostile_descriptors(mach_port_t resource)
{
    static const uint8_t cut[] = {0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05};
    static const uint8_t open_collection[] = {0x05, 0x01, 0x09, 0x06, 0xa1, 0x01};
    static const uint8_t closed_twice[] = {0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0xc0, 0xc0};
    static const uint8_t pop[] = {0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0xb4, 0xb4, 0xc0};
    static const uint8_t huge[] = {0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x77, 0xff, 0xff, 0xff,
                                   0xff, 0x97, 0xff, 0xff, 0xff, 0xff, 0x81, 0x02, 0xc0};
    static const uint8_t many[] = {0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x07, 0x19, 0x00, 0x2a,
                                   0xff, 0xff, 0x75, 0x01, 0x96, 0xff, 0xff, 0x81, 0x02, 0xc0};
    /* Twice every usage of a page: more elements than a device may have (ADR-623). */
    static const uint8_t too_many[] = {0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x07, 0x19, 0x00,
                                       0x2a, 0xff, 0xff, 0x75, 0x01, 0x96, 0xff, 0xff, 0x81, 0x02,
                                       0x19, 0x00, 0x2a, 0xff, 0xff, 0x81, 0x02, 0xc0};
    /* A mouse with a physical range of 2^28 times 10^7, which is 0 in 32 bits. */
    static const uint8_t no_divisor[] = {
        0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x30, 0x15, 0x81, 0x25, 0x7f, 0x35, 0x00,
        0x47, 0x00, 0x00, 0x00, 0x10, 0x55, 0x07, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06, 0xc0,
    };
    /* One field of 8 KB, and a usage range that makes 65536 of it: 550 MB. */
    static const uint8_t large[] = {
        0x06, 0x00, 0xff, 0x09, 0x01, 0xa1, 0x01, 0x19, 0x00, 0x2a, 0xff, 0xff, 0x15,
        0x00, 0x25, 0x7f, 0x77, 0x00, 0x00, 0x01, 0x00, 0x95, 0x01, 0x81, 0x02, 0xc0,
    };
    /* A mouse with a key and a button, and an empty collection for a game pad that is held. */
    static const uint8_t held[] = {
        0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01,
        0x95, 0x08, 0x05, 0x07, 0x09, 0x04, 0x81, 0x02, 0x05, 0x09, 0x09, 0x01,
        0x81, 0x02, 0xc0, 0x05, 0x05, 0x09, 0x3a, 0xa1, 0x01, 0xc0,
    };
    static const uint8_t noise[] = {0xff, 0xfe, 0xfd, 0xfc, 0xfb, 0xfa, 0xf9, 0xf8};
    static const struct {
        const char *name;
        const uint8_t *bytes;
        uint32_t size;
        int works;
    } all[] = {
        {"empty", cut, 0, 0},
        {"cut", cut, sizeof(cut), 0},
        {"open", open_collection, sizeof(open_collection), 0},
        {"closed twice", closed_twice, sizeof(closed_twice), 0},
        {"pop", pop, sizeof(pop), 0},
        {"huge", huge, sizeof(huge), 0},
        {"many", many, sizeof(many), 1},
        {"too many", too_many, sizeof(too_many), 0},
        {"no divisor", no_divisor, sizeof(no_divisor), 1},
        {"large", large, sizeof(large), 0},
        {"held", held, sizeof(held), 1},
        {"noise", noise, sizeof(noise), 0},
    };
    uint8_t zeros[64] = {0};

    for (uint32_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        struct device device = {0};
        kern_return_t kr;

        CHECK(open_connection(resource, 0, &device.maker) == KERN_SUCCESS);
        printf("input: descriptor: %s\n", all[i].name);
        fflush(stdout);
        kr = create(&device, 100 + i, all[i].bytes, all[i].size);
        printf("input: descriptor: %s: %#x\n", all[i].name, kr);
        CHECK((kr == KERN_SUCCESS) == all[i].works);
        if (all[i].bytes == held ||
            all[i].bytes == no_divisor) /* its driver has read the descriptor too */
            CHECK(find_events(100 + i, 200) != MACH_PORT_NULL);
        /* A report longer than the device said, and one with nothing in it. */
        (void)report(&device, zeros, sizeof(zeros));
        (void)report(&device, zeros, 0);
        CHECK(io_service_close(device.maker) == KERN_SUCCESS);
        CHECK(mach_port_deallocate(mach_task_self(), device.maker) == KERN_SUCCESS);
    }
}

/* The device goes while its events are open: the connection says so and closes. */
static void unplug(struct device *device, uint32_t product)
{
    static const uint8_t keys[8] = {0};
    int tries = 200;

    CHECK(call(device->maker, kTerminateDevice, 0, 0, NULL, 0) == KERN_SUCCESS);
    CHECK(report(device, keys, sizeof(keys)) != KERN_SUCCESS);
    CHECK(io_service_close(device->events) == KERN_SUCCESS);
    CHECK(mach_port_deallocate(mach_task_self(), device->events) == KERN_SUCCESS);
    CHECK(mach_port_deallocate(mach_task_self(), device->service) == KERN_SUCCESS);
    CHECK(io_service_close(device->maker) == KERN_SUCCESS);
    CHECK(mach_port_deallocate(mach_task_self(), device->maker) == KERN_SUCCESS);
    while (tries-- > 0) {
        const mach_port_t left = find_events(product, 1);

        if (left == MACH_PORT_NULL)
            break;
        mach_port_deallocate(mach_task_self(), left);
        usleep(50000);
    }
    CHECK(tries > 0);
}

kern_return_t set(mach_port_t entry, int is_connection, const char *properties)
{
    char *const text = (char *)(uintptr_t)properties;
    const mach_msg_type_number_t size = (mach_msg_type_number_t)strlen(properties) + 1;
    kern_return_t result = KERN_FAILURE, kr;

    kr = is_connection ? io_connect_set_properties(entry, text, size, &result)
                       : io_registry_entry_set_properties(entry, text, size, &result);
    return kr != KERN_SUCCESS ? kr : result;
}

/* Without entitlements: neither events nor devices nor the server's memory. A connection that
   refuses to start is what xnu and IOHIDSystem have these errors for. */
static int denied(void)
{
    static const uint32_t types[] = {kServerConnect, kEventSystemConnect};
    mach_port_t service, connection;
    kern_return_t kr;

    service = find_class("IOHIDResource");
    CHECK(service != MACH_PORT_NULL);
    kr = open_connection(service, 0, &connection);
    CHECK(kr == kIOReturnBadArgument);
    service = find_class("IOHIDSystem");
    CHECK(service != MACH_PORT_NULL);
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        kr = open_connection(service, types[i], &connection);
        CHECK(kr == kIOReturnNoMemory);
    }
    service = find_events(1, 200);
    CHECK(service != MACH_PORT_NULL);
    kr = open_connection(service, 0, &connection);
    CHECK(kr == kIOReturnBadArgument);
    return finish("denied");
}

/* The user at the console, without entitlements and without having been asked: may open a
   device, but neither listen to the keyboard or the mouse nor act in the user's place. */
static int console_user(void)
{
    static const struct {
        uint32_t selector, scalars;
    } acts[] = {
        {kPostEvent, 1},    {kSetMouseLocation, 1}, {kSetState, 1},         {kAddScreen, 0},
        {kRemoveScreen, 1}, {kSetScreen, 5},        {kContinuousCursor, 1},
    };
    static const char modifiers[] = "<dict><key>HIDKeyboardGlobalModifiers</key>"
                                    "<integer>131072</integer></dict>";
    static const char allowed[] = "<dict><key>HIDParameters</key><dict>"
                                  "<key>HIDRMDeviceState</key><string>Allowed</string>"
                                  "</dict></dict>";
    static const char setting[] = "<dict><key>HIDKeyRepeat</key>"
                                  "<integer>83333333</integer></dict>";
    io_struct_inband_t data;
    io_scalar_inband64_t values;
    mach_msg_type_number_t size = 0, count = 1;
    mach_vm_size_t none = 0;
    uint64_t caps_lock = 1;
    mach_port_t connection;

    for (uint32_t product = 1; product <= 5; product++) {
        const kern_return_t expected = product == 4 ? kIOReturnSuccess : kIOReturnNotPermitted;
        const mach_port_t device = find_part("IOHIDDevice", product, 200);

        CHECK(device != MACH_PORT_NULL);
        CHECK(open_connection(device, kDeviceConnect, &connection) == KERN_SUCCESS);
        CHECK(call(connection, kOpenDevice, 0, 1, NULL, 0) == expected);
        /* To hold up the reports of a device is for those who may listen to all. */
        CHECK(call(connection, kCloseDevice, 0, 0, NULL, 0) == KERN_SUCCESS);
        CHECK(call(connection, kOpenDevice, kNoDroppedReports, 1, NULL, 0) ==
              kIOReturnNotPrivileged);
        CHECK(io_service_close(connection) == KERN_SUCCESS);
    }
    CHECK(open_connection(find_class("IOHIDSystem"), kParamConnect, &connection) == KERN_SUCCESS);
    CHECK(io_connect_method(connection, kGetState, &caps_lock, 1, NULL, 0, 0, 0, data, &size,
                            values, &count, 0, &none) == KERN_SUCCESS);
    for (size_t i = 0; i < sizeof(acts) / sizeof(acts[0]); i++)
        CHECK(call(connection, acts[i].selector, 1, acts[i].scalars, NULL, 0) ==
              kIOReturnNotPermitted);
    /* The same by property, at the connection and at the registry entries. */
    CHECK(set(connection, 1, modifiers) == kIOReturnNotPermitted);
    CHECK(set(connection, 1, allowed) == kIOReturnNotPermitted);
    CHECK(set(connection, 1, setting) == KERN_SUCCESS);
    CHECK(set(find_class("IOHIDSystem"), 0, modifiers) == kIOReturnNotPermitted);
    CHECK(set(find_class("IOHIDSystem"), 0, allowed) == kIOReturnNotPermitted);
    CHECK(set(find_events(1, 200), 0, setting) == kIOReturnNotPermitted);
    return finish("console user");
}

/* What loginwindow says after a login: user 501 is at the console. */
static void log_in(void)
{
    static const char users[] = "<dict><key>IOConsoleUsers</key><array><dict>"
                                "<key>kCGSSessionUserIDKey</key><integer>501</integer>"
                                "<key>kCGSSessionOnConsoleKey</key><true/>"
                                "<key>kCGSessionLoginDoneKey</key><true/>"
                                "</dict></array></dict>";
    kern_return_t result = KERN_FAILURE;

    CHECK(io_registry_entry_set_properties(find_class("IOResources"), (char *)(uintptr_t)users,
                                           sizeof(users), &result) == KERN_SUCCESS);
    CHECK(result == KERN_SUCCESS);
}

/* The exit status of a program that `user` runs without arguments, or -1. */
static int run(const char *program, uid_t user)
{
    int status = 1;
    const pid_t child = fork();

    if (child == 0) {
        char *const arguments[] = {(char *)(uintptr_t)program, NULL};
        char *const environment[] = {NULL};

        if (setuid(user) == 0)
            execve(program, arguments, environment);
        _exit(127);
    }
    if (child < 0 || waitpid(child, &status, 0) != child || !WIFEXITED(status))
        return -1;
    return WEXITSTATUS(status);
}

/* A program without entitlements that `user` runs beside this one. */
struct helper {
    pid_t pid;
    int go, ready;
};

static void start(struct helper *helper, const char *mode, uid_t user)
{
    int go[2] = {-1, -1}, ready[2] = {-1, -1};

    helper->pid = -1;
    CHECK(pipe(go) == 0 && pipe(ready) == 0);
    fflush(stdout);
    helper->pid = fork();
    if (helper->pid == 0) {
        char in[12], out[12];
        char *const arguments[] = {(char *)(uintptr_t) "/bin/denied", (char *)(uintptr_t)mode, in,
                                   out, NULL};
        char *const environment[] = {NULL};

        close(go[1]);
        close(ready[0]);
        snprintf(in, sizeof(in), "%d", go[0]);
        snprintf(out, sizeof(out), "%d", ready[1]);
        if (setuid(user) == 0)
            execve(arguments[0], arguments, environment);
        _exit(127);
    }
    close(go[0]);
    close(ready[1]);
    helper->go = go[1];
    helper->ready = ready[0];
    CHECK(helper->pid > 0);
}

/* It has come as far as it says with a byte. */
static int heard(const struct helper *helper)
{
    char byte;

    return read(helper->ready, &byte, 1) == 1;
}

static int tell(const struct helper *helper)
{
    return write(helper->go, "g", 1) == 1;
}

/* Its exit status, or -1. */
static int ended(const struct helper *helper)
{
    int status = -1;

    close(helper->go);
    close(helper->ready);
    if (waitpid(helper->pid, &status, 0) != helper->pid || !WIFEXITED(status))
        return -1;
    return WEXITSTATUS(status);
}

/* A program that may not listen to the keyboard gets none of its keys, whatever it calls; the
   same calls at a device that it may open get the report. */
static void listener(struct device *keyboard, struct device *vendor)
{
    static const uint8_t seven = 7;
    struct helper helper;

    start(&helper, "listen", 501);
    CHECK(heard(&helper));
    CHECK(report(vendor, &seven, 1) == KERN_SUCCESS);
    type_keys(keyboard);
    CHECK(tell(&helper));
    CHECK(ended(&helper) == 0);
}

/* Keyboards that a program tries to open from the moment each is in the registry. */
static void early_keyboards(mach_port_t resource)
{
    const int before = failures;
    struct helper helper;
    uint32_t made = 0;

    start(&helper, "early", 501);
    CHECK(heard(&helper));
    for (; made < kEarlyRounds && failures == before; made++) {
        struct device device = {0};

        CHECK(open_connection(resource, 0, &device.maker) == KERN_SUCCESS);
        /* It looks for the next keyboard from now on. The last one is gone before that, so
           that every device it finds is the new one. */
        CHECK(tell(&helper));
        CHECK(create(&device, kEarlyProduct + made, keyboard_descriptor,
                     sizeof(keyboard_descriptor)) == KERN_SUCCESS);
        CHECK(heard(&helper));
        CHECK(io_service_close(device.maker) == KERN_SUCCESS);
        CHECK(mach_port_deallocate(mach_task_self(), device.maker) == KERN_SUCCESS);
        for (int tries = 1200;
             find_part("IOHIDDevice", kEarlyProduct + made, 1) != MACH_PORT_NULL && tries > 0;
             tries--)
            usleep(50000);
    }
    CHECK(ended(&helper) == 0);
    printf("input: %u keyboards, and none was opened before it had started\n", made);
}

/* A keyboard's driver starts when kernelmanagerd has checked in, and not before. */
static void check_in(void)
{
    CHECK(run("/bin/unentitled", 0) == 1);
    CHECK(find_events(1, 10) == MACH_PORT_NULL);
    CHECK(run("/usr/libexec/kernelmanagerd", 0) == 0);
    CHECK(run("/usr/libexec/kernelmanagerd", 0) == 0); /* as after a restart */
}

static int open_console(void)
{
    const int console = open("/dev/console", O_RDWR);

    return console >= 0 && dup2(console, 0) == 0 && dup2(console, 1) == 1 && dup2(console, 2) == 2;
}

/* "usb=<events>,<plugs>" in the boot-args asks for the devices of a USB controller. */
static int asked_for_usb(void)
{
    char args[1024] = "";
    size_t size = sizeof(args);
    unsigned events, plugs;
    const char *word;

    if (sysctlbyname("kern.bootargs", args, &size, NULL, 0) != 0 ||
        (word = strstr(args, "usb=")) == NULL || sscanf(word, "usb=%u,%u", &events, &plugs) != 2)
        return 0;
    CHECK(run("/usr/libexec/kernelmanagerd", 0) == 0);
    usb(events, plugs);
    return 1;
}

static void stay(void)
{
    for (;;)
        pause();
}

int main(int argc, char **argv)
{
    struct device keyboard = {0}, mouse = {0}, keypad = {0}, vendor = {0}, remote = {0};
    mach_port_t resource, system, server;

    if (argc < 1 || host_get_io_main(mach_host_self(), &io_main) != KERN_SUCCESS)
        return 1;
    if (strcmp(argv[0], "/bin/denied") == 0 && argc == 4) {
        const int go = atoi(argv[2]), ready = atoi(argv[3]);

        return strcmp(argv[1], "listen") == 0 ? refused_listener(go, ready)
                                              : early_opener(go, ready);
    }
    if (strcmp(argv[0], "/bin/denied") == 0)
        return getuid() == 0 ? denied() : console_user();
    if (!open_console())
        return 1;
    if (asked_for_usb())
        stay();
    resource = find_class("IOHIDResource");
    CHECK(resource != MACH_PORT_NULL);
    system = find_class("IOHIDSystem");
    CHECK(system != MACH_PORT_NULL);
    CHECK(open_connection(system, kServerConnect, &server) == KERN_SUCCESS);
    printf("input: IOHIDResource and IOHIDSystem are there\n");
    fflush(stdout);

    CHECK(open_connection(resource, 0, &keyboard.maker) == KERN_SUCCESS);
    CHECK(create(&keyboard, 1, keyboard_descriptor, sizeof(keyboard_descriptor)) == KERN_SUCCESS);
    CHECK(open_connection(resource, 0, &mouse.maker) == KERN_SUCCESS);
    CHECK(create(&mouse, 2, mouse_descriptor, sizeof(mouse_descriptor)) == KERN_SUCCESS);
    CHECK(open_connection(resource, 0, &keypad.maker) == KERN_SUCCESS);
    CHECK(create(&keypad, 3, keypad_descriptor, sizeof(keypad_descriptor)) == KERN_SUCCESS);
    CHECK(open_connection(resource, 0, &vendor.maker) == KERN_SUCCESS);
    CHECK(create(&vendor, 4, vendor_descriptor, sizeof(vendor_descriptor)) == KERN_SUCCESS);
    CHECK(open_connection(resource, 0, &remote.maker) == KERN_SUCCESS);
    CHECK(create(&remote, 5, remote_descriptor, sizeof(remote_descriptor)) == KERN_SUCCESS);
    CHECK(call(server, kCreateShmem, kShmemVersion, 1, NULL, 0) == KERN_SUCCESS);
    CHECK(call(server, kSetEventsEnable, 1, 1, NULL, 0) == KERN_SUCCESS);
    check_in();
    if (failures == 0 && open_events(&keyboard, 1) && open_events(&mouse, 2)) {
        CHECK(run("/bin/denied", 0) == 0);
        log_in();
        CHECK(run("/bin/denied", 501) == 0);
        listener(&keyboard, &vendor);
        early_keyboards(resource);
        type_keys(&keyboard);
        hold_keys(&keyboard);
        overflow(&keyboard);
        move_mouse(&mouse);
        ask_mouse(&mouse);
        post_keys(system, server);
        hostile_events(&keyboard);
        lift_pens(resource);
        unplug(&keyboard, 1);
        unplug(&mouse, 2);
    }
    CHECK(hostile_clients(resource) == 0);
    long_arrays(resource);
    hostile_descriptors(resource);
    (void)finish("input");
    printf("input: done\n");
    fflush(stdout);
    stay();
}
