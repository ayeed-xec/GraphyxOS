// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "IOSurfaceConnection.h"

#include <IOKit/IOReturn.h>
#include <IOKit/IOTypes.h>
#include <mach/mach_host.h>
#include <mach/ndr.h>
#include <pthread.h>
#include <string.h>

#include "device.h"

// trap.S
extern kern_return_t iokit_user_client_trap(uintptr_t connection, uint32_t index, uintptr_t p1,
                                            uintptr_t p2, uintptr_t p3, uintptr_t p4, uintptr_t p5,
                                            uintptr_t p6);

static pthread_mutex_t opening = PTHREAD_MUTEX_INITIALIZER;
static _Atomic(mach_port_t) connection;

static mach_port_t open_new(void)
{
    static char matching[] =
        "<dict><key>IOProviderClass</key><string>IOSurfaceRoot</string></dict>";
    const mach_port_t self = mach_task_self(), host = mach_host_self();
    mach_port_t io = MACH_PORT_NULL, service = MACH_PORT_NULL, made = MACH_PORT_NULL;
    kern_return_t result = KERN_FAILURE;

    host_get_io_main(host, &io);
    mach_port_deallocate(self, host);
    if (io_service_get_matching_service_ool(io, matching, sizeof matching, &result, &service) ==
            KERN_SUCCESS &&
        result == KERN_SUCCESS && service != MACH_PORT_NULL) {
        if (io_service_open_extended(service, self, 0, NDR_record, NULL, 0, &result, &made) !=
                KERN_SUCCESS ||
            result != KERN_SUCCESS)
            made = MACH_PORT_NULL;
        mach_port_deallocate(self, service);
    }
    if (io != MACH_PORT_NULL)
        mach_port_deallocate(self, io);
    return made;
}

static mach_port_t connection_get(void)
{
    mach_port_t port = connection;
    if (port != MACH_PORT_NULL)
        return port;
    pthread_mutex_lock(&opening);
    port = connection;
    if (port == MACH_PORT_NULL) // one that failed is tried again the next time
        connection = port = open_new();
    pthread_mutex_unlock(&opening);
    return port;
}

struct in {
    const uint64_t *numbers;
    uint32_t count;
    const void *bytes;
    size_t size;
};
struct out {
    uint64_t *numbers;
    uint32_t count;
    void *bytes;
    size_t size; // the room, and then what came
};

static kern_return_t call(uint32_t method, struct in in, struct out *out)
{
    const mach_port_t port = connection_get();
    io_struct_inband_t bytes;
    io_scalar_inband64_t numbers = {0};
    mach_msg_type_number_t count = out->count;
    const bool far_in = in.size > sizeof bytes, far_out = out->size > sizeof bytes;
    mach_msg_type_number_t size = far_out ? 0 : (mach_msg_type_number_t)out->size;
    mach_vm_size_t far_size = far_out ? out->size : 0;

    if (port == MACH_PORT_NULL)
        return kIOReturnNoDevice;
    const kern_return_t result = io_connect_method(
        port, method, (uint64_t *)(uintptr_t)in.numbers, in.count,
        far_in ? NULL : (char *)(uintptr_t)in.bytes, far_in ? 0 : (mach_msg_type_number_t)in.size,
        far_in ? (uintptr_t)in.bytes : 0, far_in ? in.size : 0, bytes, &size, numbers, &count,
        far_out ? (uintptr_t)out->bytes : 0, &far_size);
    if (result != KERN_SUCCESS)
        return result;
    if (count != out->count || (!far_out && size > out->size))
        return kIOReturnUnderrun;
    if (count != 0)
        memcpy(out->numbers, numbers, count * sizeof numbers[0]);
    if (!far_out && size != 0)
        memcpy(out->bytes, bytes, size);
    out->size = far_out ? (size_t)far_size : size;
    return KERN_SUCCESS;
}

static kern_return_t call_info(uint32_t method, struct in in, struct IOSurfaceInfo *info)
{
    struct out out = {.bytes = info, .size = sizeof *info};
    const kern_return_t result = call(method, in, &out);
    return result == KERN_SUCCESS && out.size != sizeof *info ? kIOReturnUnderrun : result;
}

kern_return_t connection_create(const struct IOSurfaceCreateRequest *request,
                                struct IOSurfaceInfo *info)
{
    return call_info(kIOSurfaceMethodCreate, (struct in){.bytes = request, .size = sizeof *request},
                     info);
}

kern_return_t connection_look_up(uint32_t method, uint32_t name, struct IOSurfaceInfo *info)
{
    const uint64_t number = name;
    return call_info(method, (struct in){.numbers = &number, .count = 1}, info);
}

kern_return_t connection_call(uint32_t method, uint32_t surface, uint32_t in, uint32_t *out)
{
    const uint64_t numbers[2] = {surface, in};
    const bool two = method == kIOSurfaceMethodSetPurgeable;
    uint64_t number = 0;
    struct out answer = {.numbers = &number, .count = out != NULL};
    const kern_return_t result =
        call(method, (struct in){.numbers = numbers, .count = two ? 2 : 1}, &answer);
    if (result == KERN_SUCCESS && out != NULL)
        *out = (uint32_t)number;
    return result;
}

kern_return_t connection_trap(uint32_t trap, uint32_t surface, uint32_t in)
{
    const mach_port_t port = connection_get();
    return port != MACH_PORT_NULL ? iokit_user_client_trap(port, trap, surface, in, 0, 0, 0, 0)
                                  : kIOReturnNoDevice;
}

kern_return_t connection_set_values(uint32_t surface, uint32_t edition, const void *bytes,
                                    size_t size)
{
    const uint64_t numbers[2] = {surface, edition};
    struct out out = {0};
    return call(kIOSurfaceMethodSetValues,
                (struct in){.numbers = numbers, .count = 2, .bytes = bytes, .size = size}, &out);
}

kern_return_t connection_copy_values(uint32_t surface, void *bytes, size_t *size, uint32_t *edition)
{
    const uint64_t number = surface;
    const struct in in = {.numbers = &number, .count = 1};
    uint64_t numbers[2];
    // What fits in the reply needs no memory of ours mapped in the kernel.
    struct out out = {numbers, 2, bytes, sizeof(io_struct_inband_t)};
    kern_return_t result = call(kIOSurfaceMethodCopyValues, in, &out);
    if (result == kIOReturnNoSpace) {
        out.size = kIOSurfaceValuesMax;
        result = call(kIOSurfaceMethodCopyValues, in, &out);
    }
    if (result != KERN_SUCCESS)
        return result;
    if (numbers[0] > kIOSurfaceValuesMax)
        return kIOReturnUnderrun;
    *size = (size_t)numbers[0];
    *edition = (uint32_t)numbers[1];
    return KERN_SUCCESS;
}

void *connection_map(uint32_t surface, uint32_t kind)
{
    mach_vm_address_t address = 0;
    mach_vm_size_t size = 0;
    if (io_connect_map_memory_into_task(connection_get(), surface << 2 | kind, mach_task_self(),
                                        &address, &size, kIOMapAnywhere) != KERN_SUCCESS)
        return NULL;
    return (void *)(uintptr_t)address;
}

void connection_unmap(uint32_t surface, uint32_t kind, void *address)
{
    io_connect_unmap_memory_from_task(connection_get(), surface << 2 | kind, mach_task_self(),
                                      (uintptr_t)address);
}
