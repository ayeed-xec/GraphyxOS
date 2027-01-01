/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Draws on the display, as process 1 (Tests/boot/smoke-display.sh). The word after
 * "display=" in the boot-args says what: "single" with the firmware's framebuffer,
 * "modes" with a device that changes modes and swaps buffers, "speed" for the time
 * of a frame, "text" for more lines than the kernel's console shows at once,
 * "panic" to end the machine with a picture on the screen, "change" to end it while the mode
 * changes.
 *
 * A line "display: look ..." tells the host what the screen must show from then
 * until the line "display: next". Nothing comes back from the host, so a picture
 * stays for some seconds.
 */

#include <device/device_types.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <mach/mach_time.h>
#include <mach/ndr.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <IOKit/IOReturn.h>
#include <IOKit/IOTypes.h>
#include <IOKit/graphics/IOGraphicsTypes.h>

#include "../userland/check.h"
#include "IOFramebufferSwap.h"
#include "device.h"
#include "pattern.h"

/* The methods of the family's server connection (IOFramebufferUserClient.cpp). */
enum {
    kCreateSharedCursor = 0,
    kGetPixelInformation = 1,
    kGetCurrentDisplayMode = 2,
    kSetDisplayMode = 4,
    kGetInformationForDisplayMode = 5,
    kGetDisplayModeCount = 6,
    kGetDisplayModes = 7,
    kSetNewCursor = 10,
    kSetCursorVisible = 12,
    kSetCursorPosition = 13,
    kAcknowledgeNotification = 14,
};

#define PICTURE_SECONDS 4
#define MAX_MODES 64

struct picture {
    uint8_t *base;
    mach_vm_size_t size;
    uint32_t width, height, row;
};

static mach_port_t io_main, service, server;

static uint64_t microseconds(void)
{
    static mach_timebase_info_data_t base;

    if (base.denom == 0)
        mach_timebase_info(&base);
    return mach_absolute_time() * base.numer / base.denom / 1000;
}

/* A call of a method; `out` and `values` may be NULL. */
static kern_return_t call(mach_port_t connection, uint32_t selector, const uint64_t *in,
                          uint32_t in_count, void *out, uint32_t *out_size, uint64_t *values,
                          uint32_t *value_count)
{
    io_struct_inband_t data;
    io_scalar_inband64_t scalars;
    mach_msg_type_number_t size = out_size ? *out_size : 0;
    mach_msg_type_number_t count = value_count ? *value_count : 0;
    mach_vm_size_t none = 0;
    kern_return_t kr;

    kr = io_connect_method(connection, selector, (uint64_t *)(uintptr_t)in, in_count, NULL, 0, 0, 0,
                           data, &size, scalars, &count, 0, &none);
    if (kr != KERN_SUCCESS)
        return kr;
    if (out_size) {
        memcpy(out, data, size);
        *out_size = size;
    }
    if (value_count) {
        memcpy(values, scalars, count * sizeof(values[0]));
        *value_count = count;
    }
    return kr;
}

static kern_return_t open_connection(uint32_t type, mach_port_t *connection)
{
    kern_return_t result = KERN_FAILURE, kr;

    *connection = MACH_PORT_NULL;
    kr = io_service_open_extended(service, mach_task_self(), type, NDR_record, NULL, 0, &result,
                                  connection);
    return kr != KERN_SUCCESS ? kr : result;
}

static kern_return_t map(mach_port_t connection, uint32_t type, uint32_t flags,
                         struct picture *picture)
{
    mach_vm_address_t address = 0;
    mach_vm_size_t size = 0;
    kern_return_t kr;

    kr = io_connect_map_memory_into_task(connection, type, mach_task_self(), &address, &size,
                                         kIOMapAnywhere | flags);
    picture->base = (uint8_t *)(uintptr_t)address;
    picture->size = size;
    return kr;
}

static void draw(const struct picture *to, uint32_t number, const struct IOFBSwapRect *part)
{
    const struct IOFBSwapRect all = {0, 0, to->width, to->height};

    if (!part)
        part = &all;
    for (uint32_t y = part->y; y < part->y + part->height; y++) {
        uint32_t *row = (uint32_t *)(void *)(to->base + (size_t)y * to->row);

        for (uint32_t x = part->x; x < part->x + part->width; x++)
            row[x] = pattern_pixel(number, x, y);
    }
}

static void looked_at(void)
{
    fflush(stdout);
    sleep(PICTURE_SECONDS);
    printf("display: next\n");
}

static void show(const struct picture *picture, uint32_t number)
{
    printf("display: look %u %u %u\n", number, picture->width, picture->height);
    looked_at();
}

/* The driver starts while the root is mounted, so the display may come later. */
static int find_display(void)
{
    static char matching[] =
        "<dict><key>IOProviderClass</key><string>IOFramebuffer</string></dict>";
    kern_return_t result = KERN_FAILURE;

    if (host_get_io_main(mach_host_self(), &io_main) != KERN_SUCCESS)
        return 0;
    for (int tries = 0; tries < 600; tries++) {
        if (io_service_get_matching_service_ool(io_main, matching, sizeof(matching), &result,
                                                &service) == KERN_SUCCESS &&
            result == KERN_SUCCESS && service != MACH_PORT_NULL)
            return 1;
        usleep(100000);
    }
    return 0;
}

static int current_mode(uint32_t *mode)
{
    uint64_t values[2] = {0, 1};
    uint32_t count = 2;

    if (call(server, kGetCurrentDisplayMode, NULL, 0, NULL, NULL, values, &count) != KERN_SUCCESS)
        return 0;
    *mode = (uint32_t)values[0];
    return count == 2 && values[1] == 0;
}

static kern_return_t set_mode(uint32_t mode)
{
    const uint64_t in[2] = {mode, 0};

    return call(server, kSetDisplayMode, in, 2, NULL, NULL, NULL, NULL);
}

static uint32_t list_modes(uint32_t *modes, IODisplayModeInformation *infos)
{
    uint32_t size = MAX_MODES * sizeof(modes[0]), one = 1;
    uint64_t count = 0;

    CHECK(call(server, kGetDisplayModeCount, NULL, 0, NULL, NULL, &count, &one) == KERN_SUCCESS);
    CHECK(call(server, kGetDisplayModes, NULL, 0, modes, &size, NULL, NULL) == KERN_SUCCESS);
    CHECK(count > 0 && count <= MAX_MODES && size == count * sizeof(modes[0]));
    if (count > MAX_MODES)
        return 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint64_t in = modes[i];

        size = sizeof(infos[i]);
        CHECK(call(server, kGetInformationForDisplayMode, &in, 1, &infos[i], &size, NULL, NULL) ==
              KERN_SUCCESS);
        printf("display: mode %#x: %u x %u, %u Hz\n", modes[i], (unsigned)infos[i].nominalWidth,
               (unsigned)infos[i].nominalHeight, (unsigned)infos[i].refreshRate >> 16);
    }
    return (uint32_t)count;
}

/* The framebuffer of the current mode, as the family describes and maps it. */
static int open_picture(struct picture *picture)
{
    IOPixelInformation info;
    uint32_t size = sizeof(info), mode = 0;
    uint64_t in[3] = {0, 0, kIOFBSystemAperture};

    CHECK(current_mode(&mode));
    in[0] = mode;
    memset(&info, 0, sizeof(info));
    CHECK(call(server, kGetPixelInformation, in, 3, &info, &size, NULL, NULL) == KERN_SUCCESS);
    CHECK(info.bitsPerPixel == 32 && info.pixelType == kIORGBDirectPixels);
    CHECK(info.componentCount == 3 && info.bitsPerComponent == 8);
    CHECK(info.componentMasks[0] == 0xff0000 && info.componentMasks[1] == 0xff00 &&
          info.componentMasks[2] == 0xff);
    CHECK(strcmp(info.pixelFormat, IO32BitDirectPixels) == 0);
    picture->width = info.activeWidth;
    picture->height = info.activeHeight;
    picture->row = info.bytesPerRow;
    CHECK(map(server, kIOFBSystemAperture, kIOMapWriteCombineCache, picture) == KERN_SUCCESS);
    CHECK(picture->size >= (uint64_t)picture->row * picture->height);
    CHECK(picture->row >= picture->width * 4);
    return failures == 0;
}

static void close_picture(struct picture *picture)
{
    CHECK(io_connect_unmap_memory_from_task(server, kIOFBSystemAperture, mach_task_self(),
                                            (uintptr_t)picture->base) == KERN_SUCCESS);
}

/* What every display does. */
static int first_picture(struct picture *picture)
{
    mach_port_t second;

    CHECK(open_connection(kIOFBServerConnectType, &server) == KERN_SUCCESS);
    if (failures)
        return 0;
    CHECK(open_connection(kIOFBServerConnectType, &second) != KERN_SUCCESS);
    CHECK(open_connection(99, &second) != KERN_SUCCESS);
    /* Without kIODisplayModeIDAliasBase, which asks the family for something else. */
    CHECK(set_mode(0x3fffffff) != KERN_SUCCESS);
    if (!open_picture(picture))
        return 0;
    draw(picture, 1, NULL);
    show(picture, 1);
    return 1;
}

/* Whoever hears of sleep and wake answers with the number of the message. An answer
 * without one made the kernel read before the numbers it was given. */
static void acknowledgements(void)
{
    const uint64_t in[6] = {0};
    mach_port_t port;

    CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port) == KERN_SUCCESS);
    CHECK(mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND) ==
          KERN_SUCCESS);
    CHECK(io_connect_set_notification_port(server, IOGRAPHICSTYPES_REV, port, 0) == KERN_SUCCESS);
    CHECK(call(server, kAcknowledgeNotification, in, 0, NULL, NULL, NULL, NULL) ==
          kIOReturnBadArgument);
    CHECK(call(server, kAcknowledgeNotification, in, 6, NULL, NULL, NULL, NULL) ==
          kIOReturnBadArgument);
}

/* One mode, the firmware's. */
static void single(void)
{
    uint32_t modes[MAX_MODES], mode = 0;
    IODisplayModeInformation infos[MAX_MODES];
    struct picture picture;
    mach_port_t swap;

    if (!first_picture(&picture))
        return;
    CHECK(list_modes(modes, infos) == 1);
    CHECK(current_mode(&mode) && mode == modes[0]);
    CHECK(infos[0].nominalWidth == picture.width && infos[0].nominalHeight == picture.height);
    CHECK(set_mode(mode) == KERN_SUCCESS);
    CHECK(open_connection(kIOFBSwapConnectType, &swap) != KERN_SUCCESS);
    draw(&picture, 2, NULL);
    show(&picture, 2);
}

/* Swapping. */

struct swap {
    mach_port_t connection, port;
    struct IOFBSwapInfo info;
    struct picture buffers[kIOFBSwapMaxBuffers];
};

static int swap_buffers(struct swap *swap)
{
    uint32_t size = sizeof(swap->info);

    if (call(swap->connection, kIOFBSwapGetInfo, NULL, 0, &swap->info, &size, NULL, NULL) !=
        KERN_SUCCESS)
        return 0;
    if (size != sizeof(swap->info) || swap->info.version != 1 ||
        swap->info.bufferCount != kIOFBSwapMaxBuffers)
        return 0;
    for (uint32_t i = 0; i < swap->info.bufferCount; i++) {
        struct picture *buffer = &swap->buffers[i];

        if (map(swap->connection, i, 0, buffer) != KERN_SUCCESS)
            return 0;
        buffer->width = swap->info.width;
        buffer->height = swap->info.height;
        buffer->row = swap->info.bytesPerRow;
        if (buffer->size < (uint64_t)buffer->row * buffer->height)
            return 0;
    }
    return 1;
}

static int swap_open(struct swap *swap)
{
    if (mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &swap->port) != KERN_SUCCESS)
        return 0;
    return open_connection(kIOFBSwapConnectType, &swap->connection) == KERN_SUCCESS &&
           swap_buffers(swap);
}

static kern_return_t present(struct swap *swap, uint32_t buffer, uint32_t generation,
                             uint64_t cookie, const struct IOFBSwapRect *rects, uint32_t count)
{
    uint64_t in[3] = {buffer, generation, cookie};
    io_async_ref64_t reference = {0};
    io_struct_inband_t out;
    io_scalar_inband64_t values;
    mach_msg_type_number_t size = 0, value_count = 0;
    mach_vm_size_t none = 0;

    return io_connect_async_method(swap->connection, swap->port, reference, 1, kIOFBSwapPresent, in,
                                   3, (char *)(uintptr_t)rects,
                                   (mach_msg_type_number_t)(count * sizeof(rects[0])), 0, 0, out,
                                   &size, values, &value_count, 0, &none);
}

/* The answer to a present: IOKit/OSMessageNotification.h, then two numbers. */
static kern_return_t presented(struct swap *swap, uint64_t *cookie, uint64_t *when)
{
    struct {
        mach_msg_header_t header;
        uint32_t size, type;
        uint64_t reference[8];
        kern_return_t result;
        uint64_t arguments[2];
        mach_msg_max_trailer_t trailer;
    } __attribute__((packed, aligned(8))) message;
    kern_return_t kr;

    kr = mach_msg(&message.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(message), swap->port,
                  10000, MACH_PORT_NULL);
    if (kr != KERN_SUCCESS)
        return kr;
    *cookie = message.arguments[0];
    if (when)
        *when = message.arguments[1];
    return message.result;
}

static int flip(struct swap *swap, uint32_t buffer, const struct IOFBSwapRect *rects,
                uint32_t count)
{
    static uint64_t number = 100;
    uint64_t cookie = 0;
    kern_return_t kr = present(swap, buffer, swap->info.generation, ++number, rects, count);

    if (kr != KERN_SUCCESS) {
        printf("display: present: %#x\n", (unsigned)kr);
        return 0;
    }
    kr = presented(swap, &cookie, NULL);
    if (kr != KERN_SUCCESS)
        printf("display: presented: %#x\n", (unsigned)kr);
    return kr == KERN_SUCCESS && cookie == number;
}

static void refusals(struct swap *swap)
{
    const uint32_t w = swap->info.width, h = swap->info.height, g = swap->info.generation;
    const struct IOFBSwapRect outside[] = {{0, 0, w + 1, 1}, {0, 0, 1, h + 1},     {w, 0, 1, 1},
                                           {0, h, 1, 1},     {0, 0, 0, 1},         {0, 0, 1, 0},
                                           {1, 0, w, 1},     {UINT32_MAX, 0, 2, 1}};
    struct IOFBSwapRect many[kIOFBSwapMaxRects + 1];
    struct picture none;

    /* Buffer 0 is on the screen here. */
    CHECK(present(swap, 0, g, 1, NULL, 0) == kIOReturnBadArgument);
    CHECK(present(swap, kIOFBSwapMaxBuffers, g, 1, NULL, 0) == kIOReturnBadArgument);
    CHECK(present(swap, UINT32_MAX, g, 1, NULL, 0) == kIOReturnBadArgument);
    CHECK(present(swap, 1, g + 1, 1, NULL, 0) == kIOReturnNotReady);
    for (size_t i = 0; i < sizeof(outside) / sizeof(outside[0]); i++) {
        CHECK(present(swap, 1, g, 1, &outside[i], 1) == kIOReturnBadArgument);
        CHECK(present(swap, 2, g, 1, &outside[i], 1) == kIOReturnBadArgument);
    }
    for (size_t i = 0; i < sizeof(many) / sizeof(many[0]); i++)
        many[i] = (struct IOFBSwapRect){0, 0, 1, 1};
    CHECK(present(swap, 1, g, 1, many, kIOFBSwapMaxRects + 1) == kIOReturnBadArgument);
    CHECK(map(swap->connection, kIOFBSwapMaxBuffers, 0, &none) != KERN_SUCCESS);
    CHECK(call(swap->connection, 77, NULL, 0, NULL, NULL, NULL, NULL) != KERN_SUCCESS);
}

/* Two pictures in turn, as fast as they go: the host sees one or the other. */
static void swap_quickly(struct swap *swap)
{
    const struct IOFBSwapRect all = {0, 0, swap->info.width, swap->info.height};
    const uint64_t from = microseconds();
    uint64_t now;
    uint32_t count = 0, buffer = 2;
    int good = 1;

    /* Buffer 1 is on the screen here, and nobody draws in what is shown. */
    draw(&swap->buffers[2], 7, NULL);
    good = flip(swap, 2, &all, 1);
    draw(&swap->buffers[1], 6, NULL);
    good = good && flip(swap, 1, &all, 1);
    printf("display: either 6 7 %u %u\n", swap->info.width, swap->info.height);
    fflush(stdout);
    do {
        good = good && flip(swap, buffer, &all, 1);
        buffer = 3 - buffer;
        count++;
        now = microseconds();
    } while (good && now - from < PICTURE_SECONDS * 1000000ull);
    printf("display: next\n");
    CHECK(good);
    printf("display: %u pictures in %u ms\n", count, (unsigned)((now - from) / 1000));
}

/* Only a program that was signed for it swaps, whoever it runs as (ADR-616). */
#define WITHOUT_RIGHT "/bin/display-without-right"

static int without_right(void)
{
    mach_port_t swap;

    return find_display() && open_connection(kIOFBSwapConnectType, &swap) == kIOReturnNotPrivileged
               ? 0
               : 1;
}

static void rights(void)
{
    int status = -1;
    mach_port_t swap;
    pid_t child;

    fflush(stdout);
    child = fork();
    if (child == 0) {
        execl(WITHOUT_RIGHT, WITHOUT_RIGHT, "without-right", (char *)NULL);
        _exit(2);
    }
    CHECK(waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0); /* 1: not refused, 2: not run */
    child = fork();
    if (child == 0) { /* as the window server */
        service = MACH_PORT_NULL;
        if (setgid(88) != 0 || setuid(88) != 0 || geteuid() != 88 || !find_display())
            _exit(2);
        _exit(open_connection(kIOFBSwapConnectType, &swap) != KERN_SUCCESS);
    }
    CHECK(waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static void swapping(const struct picture *picture)
{
    static struct swap swap, second;
    const struct IOFBSwapRect part = {17, 33, 211, 97};
    int status = 0;
    pid_t child;

    rights();
    CHECK(swap_open(&swap));
    if (failures)
        return;
    CHECK(swap.info.width == picture->width && swap.info.height == picture->height);
    CHECK(swap.info.onScreen == kIOFBSwapNoBuffer);
    CHECK(open_connection(kIOFBSwapConnectType, &second.connection) == kIOReturnExclusiveAccess);

    draw(&swap.buffers[1], 4, NULL);
    CHECK(flip(&swap, 1, NULL, 0));
    draw(&swap.buffers[0], 3, NULL);
    CHECK(flip(&swap, 0, NULL, 0));
    show(&swap.buffers[0], 3);
    refusals(&swap);

    /* Only the rectangle goes: what else changed in the buffer stays unseen. */
    draw(&swap.buffers[1], 9, NULL);
    draw(&swap.buffers[1], 5, &part);
    CHECK(flip(&swap, 1, &part, 1));
    printf("display: look 4 %u %u 5 %u %u %u %u\n", swap.info.width, swap.info.height, part.x,
           part.y, part.width, part.height);
    looked_at();
    swap_quickly(&swap);

    /* The framebuffer is there again when the connection closes, */
    draw(picture, 8, NULL);
    CHECK(io_service_close(swap.connection) == KERN_SUCCESS);
    mach_port_deallocate(mach_task_self(), swap.connection);
    show(picture, 8);

    /* and when a process dies with a frame of its own on the screen. */
    fflush(stdout);
    child = fork();
    if (child == 0) {
        service = MACH_PORT_NULL;
        if (!find_display() || !swap_open(&second))
            _exit(1);
        draw(&second.buffers[0], 10, NULL);
        if (!flip(&second, 0, NULL, 0))
            _exit(2);
        draw(&second.buffers[1], 11, NULL);
        (void)present(&second, 1, second.info.generation, 1, NULL, 0);
        kill(getpid(), SIGKILL);
    }
    CHECK(waitpid(child, &status, 0) == child);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
    show(picture, 8);
}

/* The pointer. The memory shared with the family starts like this, and ends with
 * the sizes, the hot spots and the images (IOFramebufferShared.h, StdFBShmem_t). */
struct pointer_memory {
    int32_t lock, frame;
    char hidden, obscured, shield, shielded;
    IOGBounds saved, shield_at;
    IOGPoint at;
    IOGBounds now, before, screen;
    int32_t version, size;
};

#define POINTER_MEMORY 100
#define POINTER_VERSION 3
#define POINTER_SIZE 32

static kern_return_t pointer_call(uint32_t method, uint64_t a, uint64_t b, uint64_t c,
                                  uint32_t count)
{
    const uint64_t in[3] = {a, b, c};

    return call(server, method, in, count, NULL, NULL, NULL, NULL);
}

/* The host draws the pointer, so it is on no screenshot. The script reads in QEMU's
 * trace what the device was told: smoke-display.sh has these places too. */
static void pointer(void)
{
    const uint32_t image = POINTER_SIZE * POINTER_SIZE * 4;
    volatile struct pointer_memory *memory;
    struct picture shared;
    IOGPoint *hot_spot;
    uint32_t *pixels;

    CHECK(pointer_call(kCreateSharedCursor, POINTER_VERSION | 1 << 16, POINTER_SIZE, POINTER_SIZE,
                       3) == KERN_SUCCESS);
    CHECK(map(server, POINTER_MEMORY, 0, &shared) == KERN_SUCCESS);
    if (failures)
        return;
    memory = (volatile struct pointer_memory *)(void *)shared.base;
    CHECK(memory->version == POINTER_VERSION);
    CHECK((uint32_t)memory->size > 2 * image && (uint32_t)memory->size <= shared.size);
    if (failures)
        return;
    /* One image, and room for what is under it. */
    pixels = (uint32_t *)(void *)(shared.base + memory->size - 2 * image);
    hot_spot = (IOGPoint *)(void *)pixels - 4;
    hot_spot->x = 2;
    hot_spot->y = 3;
    for (uint32_t i = 0; i < POINTER_SIZE * POINTER_SIZE; i++)
        pixels[i] = 0xff000000 | pattern_pixel(20, i % POINTER_SIZE, i / POINTER_SIZE);
    CHECK(pointer_call(kSetNewCursor, 0, 0, 0, 3) == KERN_SUCCESS);
    CHECK(pointer_call(kSetCursorPosition, 301, 207, 0, 3) == KERN_SUCCESS);
    memory->hidden = 0;
    CHECK(pointer_call(kSetCursorVisible, 1, 0, 0, 1) == KERN_SUCCESS);
    usleep(200000);
    CHECK(pointer_call(kSetCursorPosition, 643, 411, 0, 3) == KERN_SUCCESS);
    usleep(200000);
    /* Outside of the screen there is no place for it. */
    CHECK(pointer_call(kSetCursorPosition, 5000, 411, 0, 3) == kIOReturnBadArgument);
    memory->hidden = 1;
    CHECK(pointer_call(kSetCursorVisible, 0, 0, 0, 1) == KERN_SUCCESS);
    CHECK(pointer_call(kSetNewCursor, 0, 99, 0, 3) != KERN_SUCCESS);
    CHECK(io_connect_unmap_memory_from_task(server, POINTER_MEMORY, mach_task_self(),
                                            (uintptr_t)shared.base) == KERN_SUCCESS);
}

static uint32_t find_mode(const uint32_t *modes, const IODisplayModeInformation *infos,
                          uint32_t count, uint32_t width, uint32_t height)
{
    for (uint32_t i = 0; i < count; i++) {
        if (infos[i].nominalWidth == width && infos[i].nominalHeight == height)
            return modes[i];
    }
    return 0;
}

/* A mapping is found by the framebuffer of now, so it goes before the change. One
 * that stays is still memory of the old mode, and never of anybody else. */
static void change(struct picture *picture, uint32_t mode, uint32_t width, uint32_t height,
                   int keep)
{
    uint32_t now = 0;

    if (!keep)
        close_picture(picture);
    CHECK(set_mode(mode) == KERN_SUCCESS);
    CHECK(current_mode(&now) && now == mode);
    if (keep)
        draw(picture, 12, NULL);
    CHECK(open_picture(picture));
    CHECK(picture->width == width && picture->height == height);
}

static void modes(void)
{
    static struct swap swap;
    uint32_t list[MAX_MODES], count, generation;
    IODisplayModeInformation infos[MAX_MODES];
    struct picture picture;

    if (!first_picture(&picture))
        return;
    count = list_modes(list, infos);
    CHECK(count > 4);
    acknowledgements();
    swapping(&picture);
    pointer();

    /* A mode change while another connection has the screen. */
    CHECK(swap_open(&swap));
    draw(&swap.buffers[0], 13, NULL);
    CHECK(flip(&swap, 0, NULL, 0));
    generation = swap.info.generation;
    CHECK(find_mode(list, infos, count, 1920, 1080) != 0);
    CHECK(find_mode(list, infos, count, 800, 600) != 0);
    if (failures)
        return;
    change(&picture, find_mode(list, infos, count, 1920, 1080), 1920, 1080, 1);
    draw(&picture, 14, NULL);
    show(&picture, 14);
    CHECK(present(&swap, 1, generation, 1, NULL, 0) == kIOReturnNotReady);
    draw(&swap.buffers[0], 12, NULL);
    CHECK(swap_buffers(&swap) && swap.info.generation != generation);
    CHECK(swap.info.width == 1920 && swap.info.height == 1080);
    draw(&swap.buffers[2], 15, NULL);
    CHECK(flip(&swap, 2, NULL, 0));
    show(&swap.buffers[2], 15);
    CHECK(io_service_close(swap.connection) == KERN_SUCCESS);

    change(&picture, find_mode(list, infos, count, 800, 600), 800, 600, 0);
    draw(&picture, 16, NULL);
    show(&picture, 16);
    /* Back and forth: nothing is left behind that the next change trips over. */
    for (int i = 0; i < 20 && !failures; i++) {
        const uint32_t *size = (const uint32_t[2][2]){{1920, 1080}, {800, 600}}[i % 2];

        change(&picture, find_mode(list, infos, count, size[0], size[1]), size[0], size[1], 0);
    }
    draw(&picture, 17, NULL);
    show(&picture, 17);
}

static int compare(const void *a, const void *b)
{
    const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;

    return x < y ? -1 : x > y;
}

/* A full frame at 1920 x 1080, from the call to the picture on the screen. */
static void speed(void)
{
    static struct swap swap;
    static uint64_t times[200];
    const struct IOFBSwapRect all = {0, 0, 1920, 1080};
    uint32_t list[MAX_MODES], count, mode;
    IODisplayModeInformation infos[MAX_MODES];
    struct picture picture;
    uint64_t from;

    if (!first_picture(&picture))
        return;
    count = list_modes(list, infos);
    mode = find_mode(list, infos, count, 1920, 1080);
    CHECK(mode != 0);
    if (failures)
        return;
    change(&picture, mode, 1920, 1080, 0);
    CHECK(swap_open(&swap));
    for (uint32_t i = 0; i < kIOFBSwapMaxBuffers && !failures; i++) {
        draw(&swap.buffers[i], i, NULL);
        CHECK(flip(&swap, i, NULL, 0));
    }
    for (uint32_t i = 0; i < 200 && !failures; i++) {
        from = microseconds();
        CHECK(flip(&swap, i % kIOFBSwapMaxBuffers, &all, 1));
        times[i] = microseconds() - from;
    }
    qsort(times, 200, sizeof(times[0]), compare);
    printf(
        "display: a frame of 1920 x 1080: median %llu us, 95 of 100 under %llu us, worst %llu us\n",
        times[100], times[190], times[199]);
    from = microseconds();
    for (int i = 0; i < 20; i++)
        memset(swap.buffers[0].base, i, 1920 * 1080 * 4);
    printf("display: filling one: %llu us\n", (microseconds() - from) / 20);
}

/* The machine ends with process 1, while another process still has the display, as
 * a window server would. If process 1 had it, its end would give it back first. */
static void panic_under_a_picture(int changing)
{
    uint32_t list[MAX_MODES], count;
    IODisplayModeInformation infos[MAX_MODES];
    struct picture picture;
    int ready[2];
    char byte = 0;

    CHECK(pipe(ready) == 0);
    if (fork() == 0) {
        service = MACH_PORT_NULL;
        CHECK(find_display());
        if (failures || !first_picture(&picture)) {
            (void)finish("display");
            fflush(stdout);
            _exit(1);
        }
        (void)!write(ready[1], &byte, 1);
        count = changing ? list_modes(list, infos) : 0;
        /* Large ones, for all of the report. */
        for (int i = 0; count != 0; i++) {
            const uint32_t *size = (const uint32_t[2][2]){{1920, 1080}, {1280, 800}}[i % 2];

            change(&picture, find_mode(list, infos, count, size[0], size[1]), size[0], size[1], 0);
        }
        for (;;)
            pause();
    }
    /* Ours is closed, so a child that ends without a picture ends the wait too. */
    close(ready[1]);
    CHECK(read(ready[0], &byte, 1) == 1);
    if (failures) {
        /* The report of the panic takes the place of what the child said. */
        sleep(PICTURE_SECONDS);
    }
    else if (changing) {
        /* The host has seen the picture. Any moment will do now. */
        usleep(500000 + mach_absolute_time() % 500000);
    }
}

/* More lines than the screen has, for the kernel's console to scroll. */
static void text(void)
{
    for (int line = 1; line <= 200; line++)
        printf("display: line %d of 200\n", line);
    fflush(stdout);
    for (;;)
        pause();
}

static int open_console(void)
{
    for (int fd = 0; fd <= 2; fd++)
        close(fd);
    return open("/dev/console", O_RDWR | O_NOCTTY) == 0 && dup(0) == 1 && dup(0) == 2;
}

int main(int argc, char **argv)
{
    static char args[1024];
    size_t size = sizeof(args) - 1;
    const char *plan;

    if (argc == 2 && strcmp(argv[1], "without-right") == 0)
        return without_right();
    if (!open_console() || sysctlbyname("kern.bootargs", args, &size, NULL, 0) != 0)
        return 1;
    plan = strstr(args, "display=");
    plan = plan ? plan + strlen("display=") : "";
    CHECK(find_display());
    if (failures == 0) {
        if (strncmp(plan, "single", 6) == 0) {
            single();
        }
        else if (strncmp(plan, "modes", 5) == 0) {
            modes();
        }
        else if (strncmp(plan, "speed", 5) == 0) {
            speed();
        }
        else if (strncmp(plan, "text", 4) == 0) {
            text();
        }
        else if (strncmp(plan, "panic", 5) == 0) {
            panic_under_a_picture(0);
            return 1;
        }
        else if (strncmp(plan, "change", 6) == 0) {
            panic_under_a_picture(1);
            return 1;
        }
        else {
            CHECK(!"a plan in the boot-args");
        }
    }
    (void)finish("display");
    printf("display: done\n");
    fflush(stdout);
    for (;;)
        pause();
}
