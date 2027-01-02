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

/* One byte in and one byte out, of a kind nobody knows. */
static const uint8_t in_out_descriptor[] = {
    0x06, 0x00, 0xff, 0x09, 0x01, 0xa1, 0x01, 0x09, 0x02, 0x15, 0x00, 0x25,
    0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, 0x09, 0x03, 0x91, 0x02, 0xc0,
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

/* A queue for all elements there are among the first of a device, started and mapped; the
   number of elements in `*elements`. */
static IODataQueueMemory *queue_of(mach_port_t connection, uint32_t *elements)
{
    const uint64_t options[] = {0, 8};
    mach_vm_address_t address = 0;
    mach_vm_size_t size = 0;
    uint64_t token = 0;

    *elements = 0;
    CHECK(ask(connection, kCreateQueue, options, 2, &token) == KERN_SUCCESS);
    for (uint64_t cookie = 1; cookie < 64; cookie++) {
        const uint64_t element[] = {token, cookie, 0};
        uint64_t changed;

        *elements += ask(connection, kAddElement, element, 3, &changed) == KERN_SUCCESS;
    }
    CHECK(call(connection, kStartQueue, token, 1, NULL, 0) == KERN_SUCCESS);
    CHECK(io_connect_map_memory_into_task(connection, (uint32_t)token, mach_task_self(), &address,
                                          &size, kIOMapAnywhere) == KERN_SUCCESS);
    /* The queue of a device's client has a word of state before it (IOHIDQueueHeader). */
    return (IODataQueueMemory *)(uintptr_t)(address + sizeof(uint64_t));
}

static uint64_t seconds_from(uint64_t start)
{
    return (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start) / 1000000000;
}

/* As the user at the console without entitlements: a queue at the keyboard, which it may not
   open, and one at a device that it may. Then the test types. */
int refused_listener(int go, int ready)
{
    const uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    const uint64_t values[] = {0, 4096, 0}, input_report[] = {0, 0, 0};
    const uint32_t cookie = 2;
    io_scalar_inband64_t numbers;
    io_struct_inband_t data;
    mach_port_t keyboard, vendor;
    IODataQueueMemory *keys = NULL, *bytes = NULL;
    uint32_t key_elements = 0, byte_elements = 0;
    mach_msg_type_number_t size = 64, count = 0;
    mach_vm_size_t none = 0;
    char byte;

    CHECK(open_connection(find_part("IOHIDDevice", 1, 200), kDeviceConnect, &keyboard) ==
          KERN_SUCCESS);
    CHECK(call(keyboard, kOpenDevice, 0, 1, NULL, 0) == kIOReturnNotPermitted);
    CHECK(open_connection(find_part("IOHIDDevice", 4, 200), kDeviceConnect, &vendor) ==
          KERN_SUCCESS);
    CHECK(call(vendor, kOpenDevice, 0, 1, NULL, 0) == KERN_SUCCESS);
    if (failures == 0) {
        keys = queue_of(keyboard, &key_elements);
        bytes = queue_of(vendor, &byte_elements);
        CHECK(key_elements > 8 && byte_elements > 0);
    }
    if (failures || write(ready, "r", 1) != 1 || read(go, &byte, 1) != 1)
        return finish("refused listener") || 1;
    /* The test has seen its keys arrive. The report of the other device comes on its own way. */
    while (bytes->head == bytes->tail && seconds_from(start) < 60)
        usleep(1000);
    CHECK(bytes->head != bytes->tail);
    CHECK(keys->head == keys->tail);
    CHECK(io_connect_method(keyboard, kUpdateValues, (uint64_t *)(uintptr_t)values, 3,
                            (char *)(uintptr_t)&cookie, sizeof(cookie), 0, 0, data, &size, numbers,
                            &count, 0, &none) == kIOReturnNotOpen);
    size = 64;
    count = 0;
    CHECK(io_connect_method(keyboard, kGetReport, (uint64_t *)(uintptr_t)input_report, 3, NULL, 0,
                            0, 0, data, &size, numbers, &count, 0, &none) == kIOReturnNotOpen);
    return finish("refused listener");
}

/* The devices that programs have made and that are newer than `after`, whether they have
   started or not: the registry shows them from the moment they are attached. */
static uint32_t made_devices(mach_port_t parent, int depth, uint64_t after, mach_port_t *devices,
                             uint32_t room)
{
    mach_port_t iterator = MACH_PORT_NULL, entry = MACH_PORT_NULL;
    io_name_t plane = "IOService", name;
    uint32_t count = 0;

    if (io_registry_entry_get_child_iterator(parent, plane, &iterator) != KERN_SUCCESS)
        return 0;
    while (io_iterator_next(iterator, &entry) == KERN_SUCCESS && entry != MACH_PORT_NULL) {
        uint64_t id = 0;

        if (count < room && io_object_get_class(entry, name) == KERN_SUCCESS &&
            strcmp(name, "IOHIDUserDevice") == 0 &&
            io_registry_entry_get_registry_entry_id(entry, &id) == KERN_SUCCESS && id > after) {
            devices[count++] = entry;
        }
        else {
            if (depth > 0)
                count += made_devices(entry, depth - 1, after, devices + count, room - count);
            mach_port_deallocate(mach_task_self(), entry);
        }
        entry = MACH_PORT_NULL;
    }
    mach_port_deallocate(mach_task_self(), iterator);
    return count;
}

/* As the same user: open each new keyboard as often as there is time for, from the moment it
   is in the registry until its driver is there. */
int early_opener(int go, int ready)
{
    enum { room = 16 };
    const mach_port_t resource = find_class("IOHIDResource");
    uint32_t seen = 0, tried = 0, opened = 0, early = 0;
    mach_port_t devices[room];
    uint64_t newest = 0;
    char byte;

    /* The devices of the test so far; one of them every program may open. */
    for (uint32_t i = made_devices(resource, 1, 0, devices, room); i-- > 0;) {
        uint64_t id = 0;

        (void)io_registry_entry_get_registry_entry_id(devices[i], &id);
        newest = id > newest ? id : newest;
        mach_port_deallocate(mach_task_self(), devices[i]);
    }
    CHECK(resource != MACH_PORT_NULL && newest != 0);
    if (write(ready, "r", 1) != 1 || read(go, &byte, 1) != 1)
        return finish("early opener") || 1;
    for (uint32_t product = kEarlyProduct; product < kEarlyProduct + kEarlyRounds; product++) {
        const uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        uint64_t latest = newest;
        uint32_t found = 0;
        int started = 0;

        while (!started && seconds_from(start) < 60) {
            /* Looked at before the tries, so that the last tries are at a device that has
               started, and the ones before at one that may not have. */
            started = found > 0 && find_events(product, 1) != MACH_PORT_NULL;
            found = made_devices(resource, 1, newest, devices, room);
            for (uint32_t i = 0; i < found; i++) {
                mach_port_t connection;
                uint64_t id = 0;

                (void)io_registry_entry_get_registry_entry_id(devices[i], &id);
                latest = id > latest ? id : latest;
                if (open_connection(devices[i], kDeviceConnect, &connection) == KERN_SUCCESS) {
                    const kern_return_t kr = call(connection, kOpenDevice, 0, 1, NULL, 0);

                    tried++;
                    opened += kr == KERN_SUCCESS;
                    early += kr == kIOReturnNotReady;
                    (void)io_service_close(connection);
                    (void)mach_port_deallocate(mach_task_self(), connection);
                }
                mach_port_deallocate(mach_task_self(), devices[i]);
            }
        }
        seen += started;
        newest = latest; /* what is left of this one is not the next */
        if (write(ready, "r", 1) != 1 || read(go, &byte, 1) != 1)
            break;
    }
    CHECK(seen == kEarlyRounds);
    CHECK(tried >= kEarlyRounds);
    CHECK(opened == 0);
    printf("early opener: %u tries at %u keyboards, %u of them before one had started\n", tried,
           seen, early);
    return finish("early opener");
}

/* A client has 256 queues and no more, and the name of a queue that is gone goes to the next
   new one, with no other queue moved. */
static void queue_names(mach_port_t connection)
{
    const uint64_t options[] = {0, 1};
    static uint64_t tokens[kMaxQueues];
    uint64_t token = 0;
    uint32_t made = 0, distinct = 0, gone = 0;

    for (; made < kMaxQueues; made++)
        if (ask(connection, kCreateQueue, options, 2, &tokens[made]) != KERN_SUCCESS)
            break;
    CHECK(made == kMaxQueues);
    for (uint32_t i = 0; i < made; i++) {
        uint32_t same = 0;

        for (uint32_t j = 0; j < made; j++)
            same += tokens[i] == tokens[j];
        distinct += same == 1;
    }
    CHECK(distinct == made);
    CHECK(ask(connection, kCreateQueue, options, 2, &token) == kIOReturnNoResources);
    /* To dispose of a queue without elements is done and is an error to IOHIDDevice, so what
       counts is that the name is no queue afterwards. */
    (void)call(connection, kDisposeQueue, tokens[10], 1, NULL, 0);
    CHECK(call(connection, kDisposeQueue, tokens[10], 1, NULL, 0) == kIOReturnBadArgument);
    CHECK(call(connection, kStartQueue, tokens[10], 1, NULL, 0) == kIOReturnBadArgument);
    CHECK(call(connection, kStartQueue, tokens[9], 1, NULL, 0) == KERN_SUCCESS);
    CHECK(call(connection, kStartQueue, tokens[11], 1, NULL, 0) == KERN_SUCCESS);
    CHECK(call(connection, kStartQueue, tokens[made - 1], 1, NULL, 0) == KERN_SUCCESS);
    CHECK(ask(connection, kCreateQueue, options, 2, &token) == KERN_SUCCESS);
    CHECK(token == tokens[10]);
    CHECK(ask(connection, kCreateQueue, options, 2, &token) == kIOReturnNoResources);
    for (uint32_t i = 0; i < made; i++) {
        (void)call(connection, kDisposeQueue, tokens[i], 1, NULL, 0);
        gone += call(connection, kStartQueue, tokens[i], 1, NULL, 0) == kIOReturnBadArgument;
    }
    CHECK(gone == made);
    printf("input: %u queues for one client, and no more\n", made);
}

/* Values to send that end in the middle of a header, or name no element, are refused. */
static void cut_transactions(mach_port_t connection)
{
    const uint64_t options[] = {0, 1};
    uint32_t words[8] = {0};
    uint64_t token = 0, changed;
    uint32_t cookie = 0, refused = 0, sent = 0;

    CHECK(ask(connection, kCreateQueue, options, 2, &token) == KERN_SUCCESS);
    for (uint32_t i = 1; i < 64 && cookie == 0; i++) {
        const uint64_t element[] = {token, i, 0};

        if (ask(connection, kAddElement, element, 3, &changed) == KERN_SUCCESS)
            cookie = i;
    }
    CHECK(cookie != 0);
    CHECK(call(connection, kDisposeQueue, token, 1, NULL, 0) == KERN_SUCCESS);
    /* A part of a header; then a whole one, without data, for an element that is there, and a
       part of the next. */
    words[0] = cookie;
    for (uint32_t size = 1; size < 16; size++) {
        if (size == 8)
            continue;
        sent++;
        refused += call(connection, kPostValues, 0, 1, words, size) == kIOReturnAborted;
    }
    words[0] = 0xffffffff;
    sent++;
    refused += call(connection, kPostValues, 0, 1, words, 8) == kIOReturnAborted;
    words[0] = cookie;
    words[1] = 0xfffffff8;
    sent++;
    refused += call(connection, kPostValues, 0, 1, words, 12) != KERN_SUCCESS;
    CHECK(refused == sent);
    printf("input: %u transactions that were cut short were refused\n", refused);
}

static void one_client(mach_port_t resource)
{
    struct device device = {0};
    mach_port_t connection;

    make(resource, &device, 307, in_out_descriptor, sizeof(in_out_descriptor));
    device.service = find_part("IOHIDDevice", 307, 200);
    CHECK(device.service != MACH_PORT_NULL);
    CHECK(open_connection(device.service, kDeviceConnect, &connection) == KERN_SUCCESS);
    CHECK(call(connection, kOpenDevice, 0, 1, NULL, 0) == KERN_SUCCESS);
    if (failures == 0) {
        queue_names(connection);
        cut_transactions(connection);
    }
    CHECK(io_service_close(connection) == KERN_SUCCESS);
    unmake(&device);
}

/* Devices that are gone again while their first reports still wait for them to start. */
static void short_lives(mach_port_t resource)
{
    enum { rounds = 64, first = 500 };
    uint32_t sent = 0, gone = 0;

    for (uint32_t i = 0; i < rounds; i++) {
        struct device device = {0};

        make(resource, &device, first + i, vendor_descriptor, sizeof(vendor_descriptor));
        for (uint8_t value = 1; value <= 8; value++)
            sent += report(&device, &value, 1) == KERN_SUCCESS;
        unmake(&device);
    }
    for (uint32_t i = 0; i < rounds; i++) {
        int tries = 1200;

        while (find_part("IOHIDDevice", first + i, 1) != MACH_PORT_NULL && --tries > 0)
            usleep(50000);
        gone += tries > 0;
    }
    CHECK(gone == rounds);
    printf("input: %u devices came and went with %u reports on their way\n", gone, sent);
}

int hostile_clients(mach_port_t resource)
{
    one_client(resource);
    short_lives(resource);
    many_collections(resource);
    lamps(resource);
    failed_calls(resource);
    stopped_listener(resource, 302, 0);
    stopped_listener(resource, 303, 1);
    return finish("clients");
}
