// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Connections: opening, calling in every form, shared memory, and the end of one.

#include "test.h"

#include <mach/mach_vm.h>
#include <mach/vm_statistics.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

static void opening(void)
{
    io_connect_t connection = IO_OBJECT_NULL;
    io_service_t service = IO_OBJECT_NULL;
    const int64_t before = number_of(device(), CFSTR(kTestClientsKey));

    CHECK_IS(before, 0);
    CHECK_IS(IOServiceOpen(device(), mach_task_self(), kTestTypeRefused, &connection),
             kIOReturnNotPrivileged);
    CHECK_IS(connection, IO_OBJECT_NULL);
    CHECK(IOServiceOpen(device(), mach_task_self(), 77, &connection) != KERN_SUCCESS);
    // The one that was refused had started, and ends in its own time.
    CHECK(eventually(^bool {
      return number_of(device(), CFSTR(kTestClientsKey)) == 0;
    }));
    CHECK_IS(IOServiceOpen(device(), mach_task_self(), kTestTypeEntitled, &connection),
             KERN_SUCCESS);
    CHECK_IS(number_of(device(), CFSTR(kTestClientsKey)), 1);
    CHECK_IS(IOConnectGetService(connection, &service), KERN_SUCCESS);
    CHECK(IOObjectIsEqualTo(service, device()));
    IOObjectRelease(service);
    CHECK_IS(IOServiceClose(connection), KERN_SUCCESS);
    CHECK(eventually(^bool {
      return number_of(device(), CFSTR(kTestClientsKey)) == 0;
    }));

    connection = connect_to(kTestTypeOpen);
    CHECK_IS(IOConnectAddRef(connection), KERN_SUCCESS);
    CHECK_IS(IOConnectRelease(connection), KERN_SUCCESS);
    CHECK_IS(number_of(device(), CFSTR(kTestClientsKey)), 1);
    CHECK_IS(IOServiceClose(connection), KERN_SUCCESS);
    CHECK(eventually(^bool {
      return number_of(device(), CFSTR(kTestClientsKey)) == 0;
    }));

    // A service that no program can open.
    service = IORegistryGetRootEntry(kIOMainPortDefault);
    CHECK(IOServiceOpen(service, mach_task_self(), 0, &connection) != KERN_SUCCESS);
    IOObjectRelease(service);
}

static void scalars(io_connect_t connection)
{
    uint64_t in[16], out[4] = {0};
    uint32_t count = 2;

    for (int i = 0; i < 16; i++)
        in[i] = 0x100000000ull + i;
    for (uint32_t given = 0; given <= 16; given += 8) {
        CHECK_IS(IOConnectCallScalarMethod(connection, kTestScalars, in, given, out, &count),
                 KERN_SUCCESS);
        CHECK_IS(count, 2);
        CHECK_IS(out[0], given * 0x100000000ull + given * (given - 1ull) / 2 * (given != 0));
        CHECK_IS(out[1], given);
    }
    CHECK(IOConnectCallScalarMethod(connection, kTestScalars, in, 17, out, &count) != KERN_SUCCESS);
    count = 1;
    CHECK_IS(IOConnectCallScalarMethod(connection, kTestScalars, in, 1, out, &count),
             kIOReturnBadArgument);
    count = 0;
    CHECK_IS(IOConnectCallScalarMethod(connection, kTestSelectors, NULL, 0, NULL, &count),
             kIOReturnBadArgument);
    CHECK(IOConnectCallScalarMethod(device(), kTestScalars, in, 1, out, &count) != KERN_SUCCESS);
    CHECK_IS(IOConnectTrap6(connection, kTestTrapArguments, 1, 2, 4, 8, 16, 32), 63);
    CHECK_IS(IOConnectTrap0(connection, kTestTrapArguments), 0);
    // The kernel calls nothing for a trap that a driver does not have, and reports no error.
    CHECK_IS(IOConnectTrap0(connection, kTestTrapArguments + 1), KERN_SUCCESS);
    CHECK_IS(IOConnectTrap0(IO_OBJECT_NULL, kTestTrapArguments), kIOReturnBadArgument);
}

// Up to 4 KiB a structure is in the message, and above that beside it.
static void structures(io_connect_t connection)
{
    static const size_t sizes[] = {1, 7, 4095, 4096, 4097, 16384, 300001};

    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        const size_t size = sizes[i];
        uint8_t *in = malloc(size), *out = calloc(1, size + 1);
        size_t given = size, wrong = 0;

        for (size_t j = 0; j < size; j++)
            in[j] = (uint8_t)(j * 31 + 1);
        CHECK_IS(IOConnectCallStructMethod(connection, kTestReverse, in, size, out, &given),
                 KERN_SUCCESS);
        CHECK_IS(given, size);
        for (size_t j = 0; j < size; j++)
            wrong += out[j] != in[size - 1 - j];
        CHECK_IS(wrong, 0);
        CHECK_IS(out[size], 0);
        if (size > 1) { // no room for the answer
            given = size - 1;
            CHECK_IS(IOConnectCallStructMethod(connection, kTestReverse, in, size, out, &given),
                     kIOReturnNoSpace);
        }
        free(in);
        free(out);
    }

    // Less than there is room for, and numbers and a structure in one call.
    const uint64_t numbers[] = {5000, 0xab};
    uint8_t *out = calloc(1, 20000);
    size_t given = 20000;
    CHECK_IS(IOConnectCallMethod(connection, kTestScalarsToData, numbers, 2, NULL, 0, NULL, NULL,
                                 out, &given),
             KERN_SUCCESS);
    CHECK_IS(given, 5000);
    CHECK(out[0] == 0xab && out[4999] == 0xab && out[5000] == 0);
    free(out);
}

struct answer {
    int calls;
    IOReturn result;
    uint32_t count;
    uint64_t values[16];
};

static void answered(void *context, IOReturn result, void **values, uint32_t count)
{
    struct answer *answer = context;

    answer->calls++;
    answer->result = result;
    answer->count = count;
    if (count <= 16)
        memcpy(answer->values, values, count * sizeof(values[0]));
}

static void answered_alone(void *context, IOReturn result)
{
    answered(context, result, NULL, 0);
}

static void answered_one(void *context, IOReturn result, void *value)
{
    answered(context, result, &value, 1);
}

static void answered_two(void *context, IOReturn result, void *first, void *second)
{
    void *values[] = {first, second};

    answered(context, result, values, 2);
}

// The library calls a function of another form for none, one and two values.
static void asynchronous(io_connect_t connection)
{
    IONotificationPortRef port = IONotificationPortCreate(kIOMainPortDefault);
    CFRunLoopSourceRef source = IONotificationPortGetRunLoopSource(port);

    CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopDefaultMode);
    for (uint32_t count = 0; count <= 16; count++) {
        __block struct answer answer = {0};
        struct answer *where = &answer;
        uint64_t reference[kOSAsyncRef64Count] = {0};
        const uint64_t in[] = {(uint32_t)kIOReturnAborted + count, count};
        void *function = count == 0   ? (void *)answered_alone
                         : count == 1 ? (void *)answered_one
                         : count == 2 ? (void *)answered_two
                                      : (void *)answered;

        reference[kIOAsyncCalloutFuncIndex] = (uint64_t)(uintptr_t)function;
        reference[kIOAsyncCalloutRefconIndex] = (uint64_t)(uintptr_t)where;
        CHECK_IS(IOConnectCallAsyncScalarMethod(connection, kTestAsync,
                                                IONotificationPortGetMachPort(port), reference,
                                                kIOAsyncCalloutCount, in, 2, NULL, NULL),
                 KERN_SUCCESS);
        CHECK(eventually(^bool {
          return answer.calls != 0;
        }));
        CHECK_IS(answer.calls, 1);
        CHECK_IS((uint32_t)answer.result, (uint32_t)in[0]);
        CHECK_IS(answer.count, count);
        for (uint32_t i = 0; i < count; i++)
            CHECK_IS(answer.values[i], i);
    }
    // The same call without a port to answer to.
    const uint64_t in[] = {0, 0};
    CHECK_IS(IOConnectCallScalarMethod(connection, kTestAsync, in, 2, NULL, NULL),
             kIOReturnBadArgument);
    IONotificationPortDestroy(port);
}

static void memory(io_connect_t connection)
{
    mach_vm_address_t address = 0, second = 0;
    mach_vm_size_t size = 0;
    uint64_t sum = 0, expected = 0;
    uint32_t count = 1;
    uint8_t *bytes;

    CHECK_IS(IOConnectMapMemory64(connection, kTestMemoryShared, mach_task_self(), &address, &size,
                                  kIOMapAnywhere),
             KERN_SUCCESS);
    CHECK_IS(size, kTestSharedSize);
    if (address == 0)
        return;
    bytes = (uint8_t *)address;
    for (size_t i = 0; i < size; i++) {
        CHECK(i % 4096 != 0 || bytes[i] == 0);
        bytes[i] = (uint8_t)(i * 13);
        expected += bytes[i];
    }
    CHECK_IS(IOConnectCallScalarMethod(connection, kTestSharedSum, NULL, 0, &sum, &count),
             KERN_SUCCESS);
    CHECK_IS(sum, expected);
    CHECK_IS(IOConnectMapMemory64(connection, kTestMemoryShared, mach_task_self(), &second, &size,
                                  kIOMapAnywhere),
             KERN_SUCCESS);
    CHECK(second != 0 && *(uint8_t *)(second + 5) == bytes[5]);
    CHECK_IS(IOConnectUnmapMemory64(connection, kTestMemoryShared, mach_task_self(), address),
             KERN_SUCCESS);
    if (second != address)
        CHECK_IS(IOConnectUnmapMemory64(connection, kTestMemoryShared, mach_task_self(), second),
                 KERN_SUCCESS);

    address = 0;
    CHECK_IS(IOConnectMapMemory64(connection, kTestMemoryReadOnly, mach_task_self(), &address,
                                  &size, kIOMapAnywhere),
             KERN_SUCCESS);
    if (address != 0) {
        mach_vm_address_t region = address;
        mach_vm_size_t length = 0;
        vm_region_basic_info_data_64_t info;
        mach_msg_type_number_t words = VM_REGION_BASIC_INFO_COUNT_64;
        mach_port_t object = MACH_PORT_NULL;

        CHECK_IS(*(uint8_t *)address, kTestReadOnlyByte);
        CHECK_IS(mach_vm_region(mach_task_self(), &region, &length, VM_REGION_BASIC_INFO_64,
                                (vm_region_info_t)&info, &words, &object),
                 KERN_SUCCESS);
        CHECK_IS(info.protection, VM_PROT_READ);
        CHECK(mach_vm_protect(mach_task_self(), address, size, false,
                              VM_PROT_READ | VM_PROT_WRITE) != KERN_SUCCESS);
        CHECK_IS(IOConnectUnmapMemory64(connection, kTestMemoryReadOnly, mach_task_self(), address),
                 KERN_SUCCESS);
    }
    address = 0;
    CHECK_IS(
        IOConnectMapMemory64(connection, 99, mach_task_self(), &address, &size, kIOMapAnywhere),
        kIOReturnBadArgument);
    CHECK_IS(address, 0);
}

static void between_connections(io_connect_t connection)
{
    io_connect_t second = connect_to(kTestTypeOpen);
    CFTypeRef written;

    CHECK(second != IO_OBJECT_NULL);
    CHECK_IS(number_of(device(), CFSTR(kTestClientsKey)), 2);
    CHECK_IS(IOConnectAddClient(connection, second), KERN_SUCCESS);
    CHECK_IS(IOConnectAddClient(connection, connection), kIOReturnBadArgument);
    CHECK_IS(IOConnectSetCFProperty(second, CFSTR("From"), CFSTR("a connection")), KERN_SUCCESS);
    written = IORegistryEntryCreateCFProperty(device(), CFSTR(kTestWrittenKey), NULL, 0);
    CHECK(written != NULL && CFGetTypeID(written) == CFDictionaryGetTypeID() &&
          CFDictionaryContainsKey(written, CFSTR("From")));
    if (written != NULL)
        CFRelease(written);
    CHECK_IS(IOServiceClose(second), KERN_SUCCESS);
}

// Its connection ends with it.
int other(void)
{
    return connect_to(kTestTypeOpen) != IO_OBJECT_NULL &&
                   number_of(device(), CFSTR(kTestClientsKey)) == 1
               ? 42
               : 1;
}

static void end_of_a_process(void)
{
    char *const arguments[] = {"/sbin/launchd", "other", NULL};
    char *const environment[] = {NULL};
    int status = 0;
    pid_t process;

    CHECK(eventually(^bool {
      return number_of(device(), CFSTR(kTestClientsKey)) == 0;
    }));
    CHECK_IS(posix_spawn(&process, arguments[0], NULL, NULL, arguments, environment), 0);
    CHECK_IS(waitpid(process, &status, 0), process);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 42);
    CHECK(eventually(^bool {
      return number_of(device(), CFSTR(kTestClientsKey)) == 0;
    }));
}

void calls(void)
{
    io_connect_t connection;

    opening();
    CHECK(eventually(^bool {
      return number_of(device(), CFSTR(kTestClientsKey)) == 0;
    }));
    connection = connect_to(kTestTypeOpen);
    CHECK(connection != IO_OBJECT_NULL);
    if (connection == IO_OBJECT_NULL)
        return;
    scalars(connection);
    structures(connection);
    asynchronous(connection);
    memory(connection);
    between_connections(connection);
    CHECK_IS(IOServiceClose(connection), KERN_SUCCESS);
    end_of_a_process();
}
