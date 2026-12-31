// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_port_device.h"

#include <IOKit/IOMessage.h>
#include <IOKit/IOReturn.h>
#include <IOKit/IOTypes.h>
#include <IOKit/OSMessageNotification.h>
#include <IOKit/graphics/IOGraphicsTypes.h>
#include <IOKit/graphics/IOGraphicsTypesPrivate.h>
#include <mach/mach_host.h>
#include <mach/mach_vm.h>
#include <mach/ndr.h>
#include <stdlib.h>
#include <string.h>

#include "IOFramebufferSwap.h"
#include "device.h"

// The methods of the family's server connection (IOFramebufferUserClient.cpp).
enum {
    PIXEL_INFORMATION = 1,
    CURRENT_MODE = 2,
    SET_MODE = 4,
    MODE_INFORMATION = 5,
    MODE_COUNT = 6,
    MODES = 7,
    ACKNOWLEDGE = 14,
    GET_ATTRIBUTE = 18,
};
#define SERVICE_INACTIVE 1u // kIOServiceInactiveState, of io_service_get_state
#define MODES_MAX 256u
#define REFRESH_UNKNOWN_MHZ 60000u

_Static_assert(sizeof(struct ws_device_rect) == sizeof(struct IOFBSwapRect) &&
                   WS_DEVICE_RECTS_MAX == kIOFBSwapMaxRects &&
                   WS_SWAP_BUFFERS_MAX == kIOFBSwapMaxBuffers,
               "one is given as the other");

// struct OSNotificationHeader64, whose contents follow it.
struct notice {
    mach_msg_size_t size;
    natural_t type;
    io_user_reference_t reference[kOSAsyncRef64Count];
};

struct mapping {
    mach_vm_address_t address;
    mach_vm_size_t size;
};

struct ws_devices {
    mach_port_t io;
    mach_port_t port;
    io_object_t arrivals; // the notification, which is also the list of those that came
};

struct ws_device {
    io_object_t service;
    mach_port_t port;
    io_object_t interest;
    mach_port_t server; // Apple's connection
    mach_port_t swap;   // ours; null when the driver has none, or it is to be opened again
    bool swaps;         // the driver has one
    uint32_t generation;
    struct mapping buffers[WS_SWAP_BUFFERS_MAX];
    struct mapping screen; // without a swap connection: what is seen
    void *copy;            // and what is drawn in
    struct ws_device_picture picture;
};

// ---- calls ----

static kern_return_t call(mach_port_t connection, uint32_t selector, const uint64_t *in,
                          uint32_t in_count, void *out, size_t out_size, uint64_t *value)
{
    io_struct_inband_t data;
    io_scalar_inband64_t scalars = {0};
    mach_msg_type_number_t size = (mach_msg_type_number_t)out_size;
    mach_msg_type_number_t count = value != NULL;
    mach_vm_size_t none = 0;
    kern_return_t kr = io_connect_method(connection, selector, (uint64_t *)(uintptr_t)in, in_count,
                                         NULL, 0, 0, 0, data, &size, scalars, &count, 0, &none);
    if (kr != KERN_SUCCESS)
        return kr;
    if (size != out_size || count != (value != NULL))
        return kIOReturnUnderrun;
    if (out_size != 0)
        memcpy(out, data, out_size);
    if (value != NULL)
        *value = scalars[0];
    return KERN_SUCCESS;
}

static kern_return_t attribute(const struct ws_device *device, uint64_t which)
{
    uint64_t value;
    return call(device->server, GET_ATTRIBUTE, &which, 1, NULL, 0, &value);
}

static kern_return_t connection_open(io_object_t service, uint32_t type, mach_port_t *out)
{
    kern_return_t result = KERN_FAILURE;
    mach_port_t connection = MACH_PORT_NULL;
    const kern_return_t kr = io_service_open_extended(service, mach_task_self(), type, NDR_record,
                                                      NULL, 0, &result, &connection);
    if (kr == KERN_SUCCESS && result == KERN_SUCCESS)
        *out = connection;
    return kr != KERN_SUCCESS ? kr : result;
}

static void connection_close(mach_port_t connection)
{
    if (connection == MACH_PORT_NULL)
        return;
    io_service_close(connection);
    mach_port_deallocate(mach_task_self(), connection);
}

static void object_release(io_object_t object)
{
    if (object != MACH_PORT_NULL)
        mach_port_deallocate(mach_task_self(), object);
}

static mach_port_t port_create(void)
{
    mach_port_t port = MACH_PORT_NULL;
    return mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port) == KERN_SUCCESS
               ? port
               : MACH_PORT_NULL;
}

static void port_destroy(mach_port_t port)
{
    if (port != MACH_PORT_NULL)
        mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1);
}

static bool map(mach_port_t connection, uint32_t type, uint32_t options, uint64_t least,
                struct mapping *out)
{
    struct mapping got = {0, 0};
    if (io_connect_map_memory_into_task(connection, type, mach_task_self(), &got.address, &got.size,
                                        kIOMapAnywhere | options) != KERN_SUCCESS)
        return false;
    *out = got;
    return got.size >= least;
}

// A mapping is the connection's: whatever is at its address goes when the connection ends, so
// nobody else may free that. The kernel finds it by the buffer of now. When that is another one
// already this fails, and the mapping stays as long as the connection.
static bool unmap(mach_port_t connection, uint32_t type, struct mapping *mapping)
{
    const mach_vm_address_t address = mapping->address;
    const bool mapped = mapping->size != 0;
    *mapping = (struct mapping){0, 0};
    return !mapped || io_connect_unmap_memory_from_task(connection, type, mach_task_self(),
                                                        address) == KERN_SUCCESS;
}

// ---- which there are ----

struct ws_devices *ws_devices_create(void)
{
    static char matching[] =
        "<dict><key>IOProviderClass</key><string>IOFramebuffer</string></dict>";
    static char kind[] = "IOServiceFirstMatch"; // kIOFirstMatchNotification
    io_async_ref64_t reference = {0};
    kern_return_t result = KERN_FAILURE;
    struct ws_devices *devices = calloc(1, sizeof *devices);
    if (devices == NULL)
        return NULL;
    const mach_port_t host = mach_host_self();
    host_get_io_main(host, &devices->io);
    mach_port_deallocate(mach_task_self(), host);
    devices->port = port_create();
    if (devices->port == MACH_PORT_NULL ||
        io_service_add_notification_ool(devices->io, kind, matching, sizeof matching, devices->port,
                                        reference, 1, &result,
                                        &devices->arrivals) != KERN_SUCCESS ||
        result != KERN_SUCCESS) {
        ws_devices_destroy(devices);
        return NULL;
    }
    return devices;
}

void ws_devices_destroy(struct ws_devices *devices)
{
    if (devices == NULL)
        return;
    object_release(devices->arrivals);
    object_release(devices->io);
    port_destroy(devices->port);
    free(devices);
}

mach_port_t ws_devices_port(const struct ws_devices *devices)
{
    return devices->port;
}

bool ws_devices_next(struct ws_devices *devices, struct ws_device **out)
{
    *out = NULL;
    // All that can fail comes before one is taken off the list.
    struct ws_device *device = calloc(1, sizeof *device);
    if (device == NULL)
        return false;
    device->port = port_create();
    if (device->port == MACH_PORT_NULL) {
        free(device);
        return false;
    }
    if (io_iterator_next(devices->arrivals, &device->service) != KERN_SUCCESS ||
        device->service == MACH_PORT_NULL)
        ws_device_close(device);
    else
        *out = device;
    return true;
}

static bool passes(kern_return_t result)
{
    return result == kIOReturnExclusiveAccess || result == kIOReturnBusy ||
           result == kIOReturnNoMemory || result == kIOReturnNoResources ||
           result == KERN_RESOURCE_SHORTAGE || result == KERN_NO_SPACE;
}

enum ws_device_opening ws_device_open(struct ws_device *device)
{
    static char interest[] = "IOGeneralInterest"; // kIOGeneralInterest
    const io_object_t service = device->service;
    io_async_ref64_t reference = {0};
    // The interest first, so that nothing that happens after the opening is missed.
    if ((device->interest != MACH_PORT_NULL ||
         io_service_add_interest_notification(service, interest, device->port, reference, 1,
                                              &device->interest) == KERN_SUCCESS) &&
        connection_open(service, kIOFBServerConnectType, &device->server) == KERN_SUCCESS &&
        io_connect_set_notification_port(device->server, IOGRAPHICSTYPES_REV, device->port, 0) ==
            KERN_SUCCESS) {
        const kern_return_t result = connection_open(service, kIOFBSwapConnectType, &device->swap);
        // A driver that has none says so for good. Without this difference a screen would be
        // copied to for as long as the server runs.
        if (!passes(result)) {
            device->swaps = result == KERN_SUCCESS;
            attribute(device, kIOFBWSStartAttribute); // the family may wait for this after a wake
            // The family has no memory of the screen to give before somebody sets a mode. This one
            // stays as it is. Without a display it fails, and the mode set for the next one does
            // it.
            const uint64_t current[2] = {kIODisplayModeIDCurrent, 0};
            if (!device->swaps)
                call(device->server, SET_MODE, current, 2, NULL, 0, NULL);
            return WS_DEVICE_OPENED;
        }
    }
    connection_close(device->server);
    device->server = MACH_PORT_NULL;
    uint64_t state = 0, busy_time = 0;
    uint32_t busy = 0;
    return io_service_get_state(service, &state, &busy, &busy_time) == KERN_SUCCESS &&
                   (state & SERVICE_INACTIVE) == 0
               ? WS_DEVICE_HELD
               : WS_DEVICE_LOST;
}

// ---- pictures ----

static void picture_drop(struct ws_device *device)
{
    bool all = true;
    for (uint32_t i = 0; i < WS_SWAP_BUFFERS_MAX; i++)
        all = unmap(device->swap, i, &device->buffers[i]) && all;
    if (!all) { // the driver let go of them first: the next picture has a new connection
        connection_close(device->swap);
        device->swap = MACH_PORT_NULL;
    }
    unmap(device->server, kIOFBSystemAperture, &device->screen); // else it is no memory of ours
    free(device->copy);
    device->copy = NULL;
    device->picture = (struct ws_device_picture){0};
}

static bool picture_swapped(struct ws_device *device, struct ws_device_picture *picture)
{
    struct IOFBSwapInfo info;
    if (device->swap == MACH_PORT_NULL)
        connection_open(device->service, kIOFBSwapConnectType, &device->swap);
    if (call(device->swap, kIOFBSwapGetInfo, NULL, 0, &info, sizeof info, NULL) != KERN_SUCCESS ||
        info.version != 1 || info.bufferCount == 0 || info.bufferCount > kIOFBSwapMaxBuffers ||
        info.width == 0 || info.height == 0 || info.bitsPerPixel != 32 ||
        strncmp(info.pixelFormat, IO32BitDirectPixels, sizeof info.pixelFormat) != 0 ||
        info.bytesPerRow / 4 < info.width ||
        info.bytesPerBuffer < (uint64_t)info.bytesPerRow * info.height)
        return false;
    device->generation = info.generation;
    picture->width = info.width;
    picture->height = info.height;
    picture->row_bytes = info.bytesPerRow;
    picture->count = info.bufferCount;
    picture->seen = info.onScreen < info.bufferCount ? info.onScreen : info.bufferCount;
    for (uint32_t i = 0; i < info.bufferCount; i++) {
        if (!map(device->swap, i, 0, info.bytesPerBuffer, &device->buffers[i]))
            return false;
        picture->pixels[i] = (void *)(uintptr_t)device->buffers[i].address;
    }
    return true;
}

// The screen's own memory is slow to read and seen at any moment, so a frame is drawn elsewhere and
// only its result is copied there.
static bool picture_copied(struct ws_device *device, struct ws_device_picture *picture,
                           const uint64_t mode[2])
{
    IOPixelInformation info;
    const uint64_t in[3] = {mode[0], mode[1], kIOFBSystemAperture};
    if (call(device->server, PIXEL_INFORMATION, in, 3, &info, sizeof info, NULL) != KERN_SUCCESS ||
        info.activeWidth == 0 || info.activeHeight == 0 || info.bitsPerPixel != 32 ||
        strncmp(info.pixelFormat, IO32BitDirectPixels, sizeof info.pixelFormat) != 0 ||
        info.bytesPerRow / 4 < info.activeWidth)
        return false;
    const uint64_t size = (uint64_t)info.bytesPerRow * info.activeHeight;
    if (!map(device->server, kIOFBSystemAperture, kIOMapWriteCombineCache, size, &device->screen))
        return false;
    device->copy = malloc(size);
    picture->width = info.activeWidth;
    picture->height = info.activeHeight;
    picture->row_bytes = info.bytesPerRow;
    picture->count = picture->seen = 1;
    picture->pixels[0] = device->copy;
    return device->copy != NULL;
}

enum ws_device_state ws_device_picture(struct ws_device *device, struct ws_device_picture *out)
{
    struct ws_device_picture picture = {0};
    IODisplayModeInformation about = {0};
    io_struct_inband_t none;
    io_scalar_inband64_t mode = {0};
    mach_msg_type_number_t size = 0, count = 2;
    mach_vm_size_t nothing = 0;
    picture_drop(device);
    // It has an answer only when a display is there.
    if (io_connect_method(device->server, CURRENT_MODE, NULL, 0, NULL, 0, 0, 0, none, &size, mode,
                          &count, 0, &nothing) != KERN_SUCCESS ||
        count != 2)
        return WS_DEVICE_OFF;
    if (device->swaps ? !picture_swapped(device, &picture)
                      : !picture_copied(device, &picture, mode)) {
        picture_drop(device);
        return WS_DEVICE_TROUBLE;
    }
    picture.refresh_mhz = REFRESH_UNKNOWN_MHZ;
    if (call(device->server, MODE_INFORMATION, mode, 1, &about, sizeof about, NULL) ==
            KERN_SUCCESS &&
        about.refreshRate > 0) // 16.16 Hz
        picture.refresh_mhz = (uint32_t)(((uint64_t)(uint32_t)about.refreshRate * 1000) >> 16);
    if (picture.refresh_mhz == 0)
        picture.refresh_mhz = REFRESH_UNKNOWN_MHZ;
    device->picture = picture;
    *out = picture;
    return WS_DEVICE_ON;
}

static void copy_rect(const struct ws_device *device, struct ws_device_rect rect)
{
    const size_t row = device->picture.row_bytes;
    for (uint32_t y = rect.y; y < rect.y + rect.height; y++) {
        const size_t at = y * row + rect.x * (size_t)4;
        memcpy((uint8_t *)(uintptr_t)device->screen.address + at, (uint8_t *)device->copy + at,
               rect.width * (size_t)4);
    }
}

enum ws_device_result ws_device_present(struct ws_device *device, uint32_t buffer, uint64_t number,
                                        const struct ws_device_rect *rects, uint32_t count)
{
    if (device->picture.count == 0)
        return WS_DEVICE_STALE;
    if (!device->swaps) {
        for (uint32_t i = 0; i < count; i++)
            copy_rect(device, rects[i]);
        return WS_DEVICE_DONE;
    }
    const uint64_t in[3] = {buffer, device->generation, number};
    io_async_ref64_t reference = {0};
    io_struct_inband_t out;
    io_scalar_inband64_t values;
    mach_msg_type_number_t size = 0, value_count = 0;
    mach_vm_size_t none = 0;
    kern_return_t kr = io_connect_async_method(
        device->swap, device->port, reference, 1, kIOFBSwapPresent, (uint64_t *)(uintptr_t)in, 3,
        (char *)(uintptr_t)rects, (mach_msg_type_number_t)(count * sizeof rects[0]), 0, 0, out,
        &size, values, &value_count, 0, &none);
    switch (kr) {
    case kIOReturnSuccess:
        return WS_DEVICE_TAKEN;
    case kIOReturnBusy:
        return WS_DEVICE_LATER;
    default:
        return WS_DEVICE_STALE;
    }
}

// ---- what happens ----

mach_port_t ws_device_port(const struct ws_device *device)
{
    return device->port;
}

struct ws_device_event ws_device_read(const struct ws_device *device,
                                      const mach_msg_header_t *message)
{
    const struct ws_device_event nothing = {WS_DEVICE_NOTHING, 0};
    // IOKit/OSMessageNotification.h; the kernel puts no holes between its parts.
    struct __attribute__((packed)) {
        mach_msg_header_t header;
        struct notice notice;
        kern_return_t result;
        uint64_t arguments[2];
    } answer;
    struct __attribute__((packed)) {
        mach_msg_header_t header;
        mach_msg_body_t body;
        mach_msg_port_descriptor_t service;
        struct notice notice;
        natural_t type;
    } interest;
    (void)device;
    if (message->msgh_id != kOSNotificationMessageID) {
        // The family's own: only a header, whose id is what it says. The first two say which
        // family it is.
        if (message->msgh_size != sizeof *message || message->msgh_id < 0)
            return nothing;
        const uint32_t id = (uint32_t)message->msgh_id;
        return (struct ws_device_event){
            (id & kIOFBNS_MessageMask) == kIOFBNS_Wake ? WS_DEVICE_WAKE : WS_DEVICE_SLEEP, id};
    }
    if ((message->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0) {
        if (message->msgh_size < sizeof answer)
            return nothing;
        memcpy(&answer, message, sizeof answer);
        if (answer.notice.type != kIOAsyncCompletionNotificationType)
            return nothing;
        return (struct ws_device_event){answer.result == kIOReturnSuccess ? WS_DEVICE_SHOWN
                                                                          : WS_DEVICE_FAILED,
                                        answer.arguments[0]};
    }
    if (message->msgh_size < sizeof interest)
        return nothing;
    memcpy(&interest, message, sizeof interest);
    if (interest.type == kIOMessageServiceIsTerminated)
        return (struct ws_device_event){WS_DEVICE_GONE, 0};
    if (interest.type == kIOMessageServiceIsSuspended)
        return (struct ws_device_event){WS_DEVICE_PLUG, 0};
    return nothing;
}

void ws_device_acknowledge(struct ws_device *device, uint64_t number)
{
    // Places of saved pictures could go before it; we have none.
    call(device->server, ACKNOWLEDGE, &number, 1, NULL, 0, NULL);
}

// The first mode of that size, or the one its driver likes best when `width` is 0.
static bool mode_find(const struct ws_device *device, uint32_t width, uint32_t height,
                      uint32_t *found)
{
    uint32_t modes[MODES_MAX];
    uint64_t count = 0;
    if (call(device->server, MODE_COUNT, NULL, 0, NULL, 0, &count) != KERN_SUCCESS || count == 0 ||
        count > MODES_MAX ||
        call(device->server, MODES, NULL, 0, modes, count * sizeof modes[0], NULL) != KERN_SUCCESS)
        return false;
    for (uint64_t i = 0; i < count; i++) {
        IODisplayModeInformation about;
        const uint64_t mode = modes[i];
        if (call(device->server, MODE_INFORMATION, &mode, 1, &about, sizeof about, NULL) ==
                KERN_SUCCESS &&
            (width == 0 ? (about.flags & kDisplayModeDefaultFlag) != 0
                        : about.nominalWidth == width && about.nominalHeight == height)) {
            *found = modes[i];
            return true;
        }
    }
    return false;
}

bool ws_device_set_mode(struct ws_device *device, uint32_t width, uint32_t height)
{
    uint32_t mode;
    if (!mode_find(device, width, height, &mode))
        return false;
    picture_drop(device);
    const uint64_t in[2] = {mode, 0};
    call(device->server, SET_MODE, in, 2, NULL, 0, NULL);
    return true; // whatever came of it: the buffers are to be asked for again
}

void ws_device_plugged(struct ws_device *device)
{
    picture_drop(device);
    attribute(device, kIOFBProcessConnectChangeAttribute);
    ws_device_set_mode(device, 0, 0);
    attribute(device, kIOFBEndConnectChangeAttribute);
}

void ws_device_close(struct ws_device *device)
{
    picture_drop(device);
    connection_close(device->swap);
    connection_close(device->server);
    object_release(device->interest);
    object_release(device->service);
    port_destroy(device->port);
    free(device);
}
