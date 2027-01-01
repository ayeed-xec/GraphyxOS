/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Programs that use a device in ways no honest one does: leave calls that failed, hold up its
 * reports and then stop. Every wait is for an event.
 */

#include <mach/mach.h>
#include <signal.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <IOKit/IOReturn.h>

#include "../userland/check.h"
#include "input.h"

extern int pid_suspend(int pid);
extern int pid_resume(int pid);

static const uint8_t vendor_descriptor[] = {
    0x06, 0x00, 0xff, 0x09, 0x01, 0xa1, 0x01, 0x09, 0x02, 0x15,
    0x00, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, 0xc0,
};
/* A keyboard with 64 lamps, all in one report. */
static const uint8_t lamps_descriptor[] = {
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x07, 0x19, 0x04, 0x29,
    0x0b, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x05, 0x08, 0x19, 0x01, 0x29, 0x40, 0x95, 0x40, 0x91, 0x02, 0xc0,
};

/* A call with several numbers in and at most one out. */
static kern_return_t ask(mach_port_t connection, uint32_t selector, const uint64_t *in,
                         uint32_t count, uint64_t *out)
{
    io_scalar_inband64_t arguments = {0}, values = {0};
    io_struct_inband_t data;
    mach_msg_type_number_t size = 0, outs = out ? 1 : 0;
    mach_vm_size_t none = 0;
    kern_return_t kr;

    memcpy(arguments, in, count * sizeof(in[0]));
    kr = io_connect_method(connection, selector, arguments, count, NULL, 0, 0, 0, data, &size,
                           values, &outs, 0, &none);
    if (out)
        *out = values[0];
    return kr;
}

static void make(mach_port_t resource, struct device *device, uint32_t product,
                 const uint8_t *descriptor, uint32_t size)
{
    CHECK(open_connection(resource, 0, &device->maker) == KERN_SUCCESS);
    CHECK(create(device, product, descriptor, size) == KERN_SUCCESS);
}

static void unmake(struct device *device)
{
    CHECK(io_service_close(device->maker) == KERN_SUCCESS);
    CHECK(mach_port_deallocate(mach_task_self(), device->maker) == KERN_SUCCESS);
}

/* How many clients the registry still has for this device. */
static uint32_t clients_of(mach_port_t service)
{
    mach_port_t iterator = MACH_PORT_NULL, entry = MACH_PORT_NULL;
    uint32_t clients = 0;
    io_name_t plane = "IOService", name;

    CHECK(io_registry_entry_get_child_iterator(service, plane, &iterator) == KERN_SUCCESS);
    while (io_iterator_next(iterator, &entry) == KERN_SUCCESS && entry != MACH_PORT_NULL) {
        clients += io_object_get_class(entry, name) == KERN_SUCCESS &&
                   strcmp(name, "IOHIDLibUserClient") == 0;
        mach_port_deallocate(mach_task_self(), entry);
        entry = MACH_PORT_NULL;
    }
    mach_port_deallocate(mach_task_self(), iterator);
    return clients;
}

/* Reads of values that fail, because the device is not open, do not keep the client. */
static void failed_calls(mach_port_t resource)
{
    struct device device = {0};
    io_scalar_inband64_t arguments = {0, 4096, 0}, values;
    io_async_ref64_t reference = {0};
    io_struct_inband_t data;
    mach_port_t connection, port;
    const uint32_t cookie = 2;
    uint32_t refused = 0;
    int tries = 200;

    make(resource, &device, 301, vendor_descriptor, sizeof(vendor_descriptor));
    device.service = find_part("IOHIDDevice", 301, 200);
    CHECK(device.service != MACH_PORT_NULL);
    CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port) == KERN_SUCCESS);
    CHECK(open_connection(device.service, kDeviceConnect, &connection) == KERN_SUCCESS);
    for (int i = 0; i < 100; i++) {
        mach_msg_type_number_t size = 64, count = 0;
        mach_vm_size_t none = 0;

        refused += io_connect_async_method(connection, port, reference, 8, kUpdateValues, arguments,
                                           3, (const char *)&cookie, sizeof(cookie), 0, 0, data,
                                           &size, values, &count, 0, &none) == kIOReturnNotOpen;
    }
    CHECK(refused == 100);
    CHECK(clients_of(device.service) == 1);
    CHECK(io_service_close(connection) == KERN_SUCCESS);
    while (clients_of(device.service) != 0 && --tries > 0)
        usleep(50000);
    CHECK(tries > 0);
    printf("input: %u calls failed and left nothing\n", refused);
    unmake(&device);
}

/* Listen to a device so that no report is lost, say so, and never read one. When a report
   waits for space, leave its queue or have this process suspended. */
static void stop_listening(uint32_t product, int suspend, int ready)
{
    const uint64_t queue_options[] = {0, 1};
    mach_vm_address_t address = 0;
    mach_vm_size_t size = 0;
    const _Atomic uint64_t *status;
    mach_port_t connection;
    uint64_t token = 0;
    uint32_t elements = 0;

    CHECK(open_connection(find_part("IOHIDDevice", product, 200), kDeviceConnect, &connection) ==
          KERN_SUCCESS);
    CHECK(call(connection, kOpenDevice, kNoDroppedReports, 1, NULL, 0) == KERN_SUCCESS);
    CHECK(ask(connection, kCreateQueue, queue_options, 2, &token) == KERN_SUCCESS);
    for (uint64_t cookie = 1; cookie < 16; cookie++) {
        const uint64_t element[] = {token, cookie, 0};
        uint64_t changed;

        elements += ask(connection, kAddElement, element, 3, &changed) == KERN_SUCCESS;
    }
    CHECK(elements > 0);
    CHECK(call(connection, kStartQueue, token, 1, NULL, 0) == KERN_SUCCESS);
    CHECK(io_connect_map_memory_into_task(connection, (uint32_t)token, mach_task_self(), &address,
                                          &size, kIOMapAnywhere) == KERN_SUCCESS);
    if (failures)
        _exit(1);
    status = (const _Atomic uint64_t *)(uintptr_t)address;
    (void)write(ready, "r", 1);
    while ((atomic_load(status) & 1) == 0)
        usleep(1000);
    if (suspend) {
        (void)pid_suspend(getpid());
        for (;;)
            pause();
    }
    CHECK(call(connection, kDisposeQueue, token, 1, NULL, 0) == KERN_SUCCESS);
    CHECK(call(connection, kResumeReports, 0, 0, NULL, 0) == KERN_SUCCESS);
    _exit(failures != 0);
}

static void stopped_listener(mach_port_t resource, uint32_t product, int suspend)
{
    enum { reports = 4000 };
    const int before = failures;
    struct device device = {0};
    int ready[2], status = -1;
    uint32_t sent = 0;
    char byte;
    pid_t child;

    make(resource, &device, product, vendor_descriptor, sizeof(vendor_descriptor));
    CHECK(pipe(ready) == 0);
    fflush(stdout);
    child = fork();
    if (child == 0) {
        close(ready[0]);
        failures = 0; /* its own ones */
        io_main = MACH_PORT_NULL;
        if (host_get_io_main(mach_host_self(), &io_main) != KERN_SUCCESS)
            _exit(1);
        stop_listening(product, suspend, ready[1]);
    }
    close(ready[1]);
    CHECK(child > 0 && read(ready[0], &byte, 1) == 1);
    close(ready[0]);
    /* One of these waits, until the kernel sees that nobody listens any more. */
    for (uint8_t i = 0; failures == before && sent < reports; sent++, i ^= 1)
        if (report(&device, &i, 1) != KERN_SUCCESS)
            break;
    CHECK(sent == reports);
    if (suspend) {
        CHECK(pid_resume(child) == 0);
        CHECK(kill(child, SIGKILL) == 0);
    }
    CHECK(waitpid(child, &status, 0) == child);
    CHECK(suspend ? WIFSIGNALED(status) : WIFEXITED(status) && WEXITSTATUS(status) == 0);
    printf("input: %u reports went on after a listener %s\n", sent,
           suspend ? "was suspended" : "left its queue");
    unmake(&device);
}

/* A driver that starts turns its lamps off with one report, not with one for each. */
static void lamps(mach_port_t resource)
{
    struct device device = {0};
    uint8_t request[256];
    uint32_t requests = 0;

    CHECK(open_connection(resource, 0, &device.maker) == KERN_SUCCESS);
    device.events = device.maker;
    map_queue(&device, 0);
    CHECK(create(&device, 304, lamps_descriptor, sizeof(lamps_descriptor)) == KERN_SUCCESS);
    do {
        uint64_t answer[2] = {KERN_SUCCESS, 0};

        if (requests > 0 && device.queue->head == device.queue->tail) {
            usleep(1000);
            continue;
        }
        if (next(&device, request, sizeof(request), 10000) < 24)
            break;
        requests++;
        memcpy(&answer[1], request + 16, sizeof(answer[1])); /* the token of the request */
        CHECK(ask(device.maker, kReportResult, answer, 2, NULL) == KERN_SUCCESS);
    } while (find_events(304, 1) == MACH_PORT_NULL);
    printf("input: %u reports for 64 lamps\n", requests);
    CHECK(requests == 1);
    unmake(&device);
}

/* The time until a device with this many collections, each for something else, is made and its
   driver has started. */
static uint64_t collections_time(mach_port_t resource, uint32_t product, uint32_t count)
{
    static uint8_t descriptor[1 << 16];
    struct device device = {0};
    uint32_t size = 0;
    uint64_t from, took;

    for (uint32_t i = 1; i <= count; i++) {
        const uint8_t one[] = {0x0a, (uint8_t)i, (uint8_t)(i >> 8), 0xa1, 0x01, 0xc0};

        if (i == 1) {
            const uint8_t head[] = {0x06, 0x00, 0xff, 0x09, 0x01, 0xa1, 0x01, 0x09, 0x02, 0x15,
                                    0x00, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02};

            memcpy(descriptor, head, sizeof(head));
            size = sizeof(head);
        }
        memcpy(descriptor + size, one, sizeof(one));
        size += sizeof(one);
    }
    descriptor[size++] = 0xc0;
    CHECK(open_connection(resource, 0, &device.maker) == KERN_SUCCESS);
    from = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    CHECK(create(&device, product, descriptor, size) == KERN_SUCCESS);
    CHECK(find_events(product, 1200) != MACH_PORT_NULL);
    took = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - from;
    unmake(&device);
    return took;
}

static void many_collections(mach_port_t resource)
{
    const uint64_t some = collections_time(resource, 305, 680);
    const uint64_t many = collections_time(resource, 306, 10880);

    printf("input: a device of 680 collections takes %llu us, of 10880 %llu us\n", some / 1000,
           many / 1000);
    CHECK(many < 32 * some); /* sixteen times the collections, and not 256 times the work */
}

int hostile_clients(mach_port_t resource)
{
    many_collections(resource);
    lamps(resource);
    failed_calls(resource);
    stopped_listener(resource, 302, 0);
    stopped_listener(resource, 303, 1);
    return finish("clients");
}
