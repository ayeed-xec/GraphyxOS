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
#include <sys/wait.h>
#include <unistd.h>

#include <IOKit/IODataQueueShared.h>
#include <IOKit/IOReturn.h>
#include <IOKit/IOTypes.h>

#include "../userland/check.h"
#include "device.h"

#define KEYS 10000
#define BATCH 32
#define VENDOR 0x1209 /* pid.codes, the vendor number for open source devices */

/* IOHIDResourceUserClient.h, IOHIDEventServiceUserClient.h, IOHIDShared.h,
   IOHIDLibUserClient.h, IOHIDUserClient.cpp */
enum { kCreateDevice = 0, kTerminateDevice = 1, kHandleReport = 2 };
enum { kOpenEvents = 0, kCloseEvents = 1 };
enum { kServerConnect = 0, kParamConnect = 1, kEventSystemConnect = 3 };
enum { kCreateShmem = 0, kSetEventsEnable = 1, kShmemVersion = 4 };
enum { kPostEvent = 3, kSetMouseLocation = 4, kGetState = 5, kSetState = 6 };
enum { kDeviceConnect = 0x00484944, kOpenDevice = 1 };

/* A keyboard and a mouse as the HID specification describes them (appendix B and E). */
static const uint8_t keyboard_descriptor[] = {
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25,
    0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x06,
    0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xc0,
};
static const uint8_t mouse_descriptor[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19,
    0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x05, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15,
    0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0xc0, 0xc0,
};

static const uint8_t keypad_descriptor[] = {
    0x05, 0x01, 0x09, 0x07, 0xa1, 0x01, 0x05, 0x07, 0x19, 0x53, 0x29, 0x63,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x11, 0x81, 0x02, 0xc0,
};
/* One byte of a kind nobody knows: a device that every program of the user may open. */
static const uint8_t vendor_descriptor[] = {
    0x06, 0x00, 0xff, 0x09, 0x01, 0xa1, 0x01, 0x09, 0x02, 0x15,
    0x00, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, 0xc0,
};

/* What stands at which byte of an event in the queue (Docs/spec/iohid.md, S5). */
enum { kPrefix = 28, kEventType = kPrefix + 4 };
enum { kKeyboardPage = 44, kKeyboardUsage = 46, kKeyboardDown = 48 };
enum { kPointerX = 44, kPointerY = 48, kPointerButtons = 56 };
enum { kTypeKeyboard = 3, kTypePointer = 17 };

struct device {
    mach_port_t maker;
    mach_port_t service;
    mach_port_t events;
    mach_port_t port;
    IODataQueueMemory *queue;
};

static mach_port_t io_main;

static uint32_t u32(const uint8_t *event, uint32_t at)
{
    uint32_t value;

    memcpy(&value, event + at, sizeof(value));
    return value;
}

static uint16_t u16(const uint8_t *event, uint32_t at)
{
    uint16_t value;

    memcpy(&value, event + at, sizeof(value));
    return value;
}

static kern_return_t call(mach_port_t connection, uint32_t selector, uint64_t scalar,
                          uint32_t scalars, const void *in, uint32_t in_size)
{
    io_struct_inband_t data;
    io_scalar_inband64_t values;
    mach_msg_type_number_t size = 0, count = 0;
    mach_vm_size_t none = 0;

    return io_connect_method(connection, selector, &scalar, scalars, (char *)(uintptr_t)in, in_size,
                             0, 0, data, &size, values, &count, 0, &none);
}

static kern_return_t open_connection(mach_port_t service, uint32_t type, mach_port_t *connection)
{
    kern_return_t result = KERN_FAILURE, kr;

    *connection = MACH_PORT_NULL;
    kr = io_service_open_extended(service, mach_task_self(), type, NDR_record, NULL, 0, &result,
                                  connection);
    return kr != KERN_SUCCESS ? kr : result;
}

/* The service that `matching` describes; it may come later. */
static mach_port_t find(const char *matching, int tries)
{
    kern_return_t result = KERN_FAILURE;
    mach_port_t service = MACH_PORT_NULL;

    while (tries-- > 0) {
        if (io_service_get_matching_service_ool(io_main, (char *)(uintptr_t)matching,
                                                (mach_msg_type_number_t)strlen(matching) + 1,
                                                &result, &service) == KERN_SUCCESS &&
            result == KERN_SUCCESS && service != MACH_PORT_NULL)
            return service;
        usleep(50000);
    }
    return MACH_PORT_NULL;
}

static mach_port_t find_class(const char *name)
{
    char matching[160];

    snprintf(matching, sizeof(matching),
             "<dict><key>IOProviderClass</key><string>%s</string></dict>", name);
    return find(matching, 1200);
}

/* What there is of our device with this number: the device itself, or its events. */
static mach_port_t find_part(const char *class_name, uint32_t product, int tries)
{
    char matching[320];

    snprintf(matching, sizeof(matching),
             "<dict><key>IOProviderClass</key><string>%s</string>"
             "<key>IOPropertyMatch</key><dict><key>VendorID</key><integer>%u</integer>"
             "<key>ProductID</key><integer>%u</integer></dict></dict>",
             class_name, VENDOR, product);
    return find(matching, tries);
}

static mach_port_t find_events(uint32_t product, int tries)
{
    return find_part("IOHIDEventService", product, tries);
}

/* A device with this descriptor. A refusal comes back; the connection stays. */
static kern_return_t create(struct device *device, uint32_t product, const uint8_t *descriptor,
                            uint32_t size)
{
    static char text[4096];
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

static int open_events(struct device *device, uint32_t product)
{
    mach_vm_address_t address = 0;
    mach_vm_size_t size = 0;

    device->service = find_events(product, 1200);
    CHECK(device->service != MACH_PORT_NULL);
    CHECK(open_connection(device->service, 0, &device->events) == KERN_SUCCESS);
    CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &device->port) ==
          KERN_SUCCESS);
    CHECK(mach_port_insert_right(mach_task_self(), device->port, device->port,
                                 MACH_MSG_TYPE_MAKE_SEND) == KERN_SUCCESS);
    CHECK(io_connect_set_notification_port(device->events, 0, device->port, 0) == KERN_SUCCESS);
    CHECK(io_connect_map_memory_into_task(device->events, 0, mach_task_self(), &address, &size,
                                          kIOMapAnywhere) == KERN_SUCCESS);
    device->queue = (IODataQueueMemory *)(uintptr_t)address;
    CHECK(call(device->events, kOpenEvents, 0, 1, NULL, 0) == KERN_SUCCESS);
    return failures == 0;
}

/* The next event, copied to `event`; 0 when none comes for ten seconds. */
static uint32_t next(struct device *device, uint8_t *event, uint32_t room)
{
    IODataQueueMemory *queue = device->queue;
    struct {
        mach_msg_header_t header;
        uint8_t rest[64];
    } message;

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
            if (mach_msg(&message.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(message),
                         device->port, 10000, MACH_PORT_NULL) != MACH_MSG_SUCCESS)
                return 0;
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

static kern_return_t report(struct device *device, const uint8_t *bytes, uint32_t size)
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
            const uint32_t size = next(keyboard, event, sizeof(event));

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

static void move_mouse(struct device *mouse)
{
    static const int8_t moves[][3] = {{0, 5, -3}, {0, -127, 127}, {1, 0, 0}, {1, 1, 1}, {0, 0, 0}};
    uint8_t event[512];

    for (size_t i = 0; i < sizeof(moves) / sizeof(moves[0]); i++) {
        uint32_t size;

        CHECK(report(mouse, (const uint8_t *)moves[i], 3) == KERN_SUCCESS);
        size = next(mouse, event, sizeof(event));
        CHECK(size >= kPointerButtons + 4 && u32(event, kEventType) == kTypePointer);
        if (failures)
            return;
        const int32_t x = (int32_t)u32(event, kPointerX), y = (int32_t)u32(event, kPointerY);
        const uint32_t buttons = u32(event, kPointerButtons);

        CHECK(x == moves[i][1] * 65536 && y == moves[i][2] * 65536 &&
              buttons == (uint32_t)moves[i][0]);
        printf("input: moved by %.3f, %.3f with buttons %x\n", x / 65536.0, y / 65536.0, buttons);
    }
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
    static const uint8_t noise[] = {0xff, 0xfe, 0xfd, 0xfc, 0xfb, 0xfa, 0xf9, 0xf8};
    static const struct {
        const char *name;
        const uint8_t *bytes;
        uint32_t size;
    } all[] = {
        {"empty", cut, 0},
        {"cut", cut, sizeof(cut)},
        {"open", open_collection, sizeof(open_collection)},
        {"closed twice", closed_twice, sizeof(closed_twice)},
        {"pop", pop, sizeof(pop)},
        {"huge", huge, sizeof(huge)},
        {"many", many, sizeof(many)},
        {"noise", noise, sizeof(noise)},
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

/* Without entitlements: neither events nor devices nor the server's memory. */
static int denied(void)
{
    static const uint32_t types[] = {kServerConnect, kEventSystemConnect};
    mach_port_t service, connection;

    service = find_class("IOHIDResource");
    CHECK(service != MACH_PORT_NULL);
    CHECK(open_connection(service, 0, &connection) != KERN_SUCCESS);
    service = find_class("IOHIDSystem");
    CHECK(service != MACH_PORT_NULL);
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++)
        CHECK(open_connection(service, types[i], &connection) != KERN_SUCCESS);
    service = find_events(1, 200);
    CHECK(service != MACH_PORT_NULL);
    CHECK(open_connection(service, 0, &connection) != KERN_SUCCESS);
    return finish("denied");
}

/* The user at the console, without entitlements and without having been asked: may open a
   device, but neither listen to the keyboard or the mouse nor act in the user's place. */
static int console_user(void)
{
    static const uint32_t acts[] = {kPostEvent, kSetMouseLocation, kSetState};
    io_struct_inband_t data;
    io_scalar_inband64_t values;
    mach_msg_type_number_t size = 0, count = 1;
    mach_vm_size_t none = 0;
    uint64_t caps_lock = 1;
    mach_port_t connection;

    for (uint32_t product = 1; product <= 4; product++) {
        const kern_return_t expected = product == 4 ? kIOReturnSuccess : kIOReturnNotPermitted;
        const mach_port_t device = find_part("IOHIDDevice", product, 200);

        CHECK(device != MACH_PORT_NULL);
        CHECK(open_connection(device, kDeviceConnect, &connection) == KERN_SUCCESS);
        CHECK(call(connection, kOpenDevice, 0, 1, NULL, 0) == expected);
        CHECK(io_service_close(connection) == KERN_SUCCESS);
    }
    CHECK(open_connection(find_class("IOHIDSystem"), kParamConnect, &connection) == KERN_SUCCESS);
    CHECK(io_connect_method(connection, kGetState, &caps_lock, 1, NULL, 0, 0, 0, data, &size,
                            values, &count, 0, &none) == KERN_SUCCESS);
    for (size_t i = 0; i < sizeof(acts) / sizeof(acts[0]); i++)
        CHECK(call(connection, acts[i], 1, 1, NULL, 0) == kIOReturnNotPermitted);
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

int main(int argc, char **argv)
{
    struct device keyboard = {0}, mouse = {0}, keypad = {0}, vendor = {0};
    mach_port_t resource, system, server;

    if (argc < 1 || host_get_io_main(mach_host_self(), &io_main) != KERN_SUCCESS)
        return 1;
    if (strcmp(argv[0], "/bin/denied") == 0)
        return getuid() == 0 ? denied() : console_user();
    if (!open_console())
        return 1;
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
    CHECK(call(server, kCreateShmem, kShmemVersion, 1, NULL, 0) == KERN_SUCCESS);
    CHECK(call(server, kSetEventsEnable, 1, 1, NULL, 0) == KERN_SUCCESS);
    check_in();
    if (failures == 0 && open_events(&keyboard, 1) && open_events(&mouse, 2)) {
        CHECK(run("/bin/denied", 0) == 0);
        log_in();
        CHECK(run("/bin/denied", 501) == 0);
        type_keys(&keyboard);
        move_mouse(&mouse);
        unplug(&keyboard, 1);
        unplug(&mouse, 2);
    }
    hostile_descriptors(resource);
    (void)finish("input");
    printf("input: done\n");
    fflush(stdout);
    for (;;)
        pause();
}
