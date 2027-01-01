/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* A keyboard and a mouse on a USB controller (ADR-634). Tests/boot/smoke-usb.sh types, moves and
   pulls plugs on the other side of it, and goes on when this program says on the console what it
   has read. Every event has to be here, in order; the kernel has to have back what a device used
   once its plug is out. */

#include <mach/mach_host.h>
#include <mach/mach_time.h>
#include <mach_debug/zone_info.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../userland/check.h"
#include "input.h"

enum { kKeyboardUse = 6, kMouseUse = 2 }; /* HID usage tables, generic desktop */
enum { kAcknowledged = 8 };               /* events; smoke-usb.sh has the same number */
enum { kWarm = 10 };                      /* plugs pulled before memory is counted */
enum { kMore = 4 };                       /* times as many, before growth is called a leak */
enum { kZones = 4096 };

static uint32_t times[1 << 16];
static uint32_t count;

static int by_size(const void *a, const void *b)
{
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;

    return x < y ? -1 : x > y;
}

static mach_port_t find_use(uint32_t use, int tries)
{
    char matching[320];

    snprintf(matching, sizeof(matching),
             "<dict><key>IOProviderClass</key><string>IOHIDEventService</string>"
             "<key>IOPropertyMatch</key><dict><key>Transport</key><string>USB</string>"
             "<key>PrimaryUsagePage</key><integer>1</integer>"
             "<key>PrimaryUsage</key><integer>%u</integer></dict></dict>",
             use);
    return find(matching, tries);
}

static int open_use(struct device *device, uint32_t use)
{
    memset(device, 0, sizeof(*device));
    device->service = find_use(use, 1200);
    CHECK(device->service != MACH_PORT_NULL);
    if (device->service == MACH_PORT_NULL)
        return 0;
    CHECK(open_connection(device->service, 0, &device->events) == KERN_SUCCESS);
    map_queue(device, 0);
    CHECK(call(device->events, kOpenEvents, 0, 1, NULL, 0) == KERN_SUCCESS);
    return failures == 0;
}

/* The queue stays mapped after its device has gone, until the last right to the connection does. */
static void close_use(struct device *device)
{
    CHECK(device->queue->head == device->queue->tail);
    CHECK(io_service_close(device->events) == KERN_SUCCESS);
    CHECK(mach_port_deallocate(mach_task_self(), device->events) == KERN_SUCCESS);
    CHECK(mach_port_deallocate(mach_task_self(), device->service) == KERN_SUCCESS);
    CHECK(mach_port_mod_refs(mach_task_self(), device->port, MACH_PORT_RIGHT_RECEIVE, -1) ==
          KERN_SUCCESS);
}

/* The key event that has to be next: the letters in order, each down and then up. */
static int read_key(struct device *keyboard, uint32_t at)
{
    uint8_t event[512];
    const uint32_t size = next(keyboard, event, sizeof(event), 10000);
    const uint64_t now = mach_absolute_time();
    uint64_t then;

    if (size >= kKeyboardDown + 4 && u32(event, kEventType) == kTypeKeyboard &&
        u16(event, kKeyboardPage) == 7 && u16(event, kKeyboardUsage) == 4 + at / 2 % 26 &&
        (u32(event, kKeyboardDown) & 1) == 1 - at % 2) {
        memcpy(&then, event, sizeof(then));
        if (count < sizeof(times) / sizeof(times[0]))
            times[count++] = (uint32_t)(now - then);
        return 1;
    }
    printf("usb: event %u of %u bytes: type %u, usage %u, down %u\n", at, size,
           size ? u32(event, kEventType) : 0, size ? u16(event, kKeyboardUsage) : 0,
           size ? u32(event, kKeyboardDown) : 0);
    return 0;
}

static void say(const char *what, uint32_t number)
{
    printf("usb: %s %u\n", what, number);
    fflush(stdout);
}

/* Adds up how far the mouse went, until it is at `x`, `y` or says nothing for so long. */
static void follow(struct device *mouse, int32_t at[2], int32_t x, int32_t y, uint32_t wait)
{
    uint8_t event[512];

    while (at[0] != x || at[1] != y) {
        const uint32_t size = next(mouse, event, sizeof(event), wait);

        if (size < kPointerButtons + 4 || u32(event, kEventType) != kTypePointer)
            return;
        at[0] += (int32_t)u32(event, kPointerX) / 65536;
        at[1] += (int32_t)u32(event, kPointerY) / 65536;
    }
}

/* `events` key events, and for each eight of them the mouse goes 3 to the right and 2 up. */
static void listen(struct device *keyboard, struct device *mouse, uint32_t events)
{
    const int32_t moves = (int32_t)(events / kAcknowledged);
    int32_t at[2] = {0};
    uint32_t got = 0;

    say("listening to", events);
    while (got < events && read_key(keyboard, got)) {
        if (++got % kAcknowledged == 0) {
            say("read", got);
            follow(mouse, at, 3 * moves, -2 * moves, 0);
        }
    }
    CHECK(got == events);
    follow(mouse, at, 3 * moves, -2 * moves, 10000);
    CHECK(at[0] == 3 * moves && at[1] == -2 * moves);
    printf("usb: %u key events in order, the mouse went %d, %d\n", got, at[0], at[1]);
}

/* From the interrupt of the controller, which gives an event its time, to this program. */
static void how_long(void)
{
    mach_timebase_info_data_t base;

    CHECK(count > 0 && mach_timebase_info(&base) == KERN_SUCCESS);
    if (count == 0)
        return;
    qsort(times, count, sizeof(times[0]), by_size);
    for (uint32_t i = 0; i < count; i++)
        times[i] = (uint32_t)((uint64_t)times[i] * base.numer / base.denom / 1000);
    printf("usb: microseconds to the program: least %u, half %u, 99 of 100 %u, most %u\n", times[0],
           times[count / 2], times[count - 1 - count / 100], times[count - 1]);
}

/* How many elements every zone of the kernel has in use. */
static uint32_t zones(uint64_t *used, mach_zone_name_t *names)
{
    mach_zone_name_array_t name = NULL;
    mach_zone_info_array_t info = NULL;
    mach_msg_type_number_t name_count = 0, info_count = 0;
    const kern_return_t kr =
        mach_zone_info(mach_host_self(), &name, &name_count, &info, &info_count);

    if (kr != KERN_SUCCESS)
        printf("usb: mach_zone_info: %#x\n", kr);
    CHECK(kr == KERN_SUCCESS && info_count <= kZones);
    if (kr != KERN_SUCCESS || info_count > kZones)
        return 0;
    for (uint32_t i = 0; i < info_count; i++) {
        used[i] = info[i].mzi_count;
        names[i] = name[i];
    }
    vm_deallocate(mach_task_self(), (vm_address_t)name, name_count * sizeof(*name));
    vm_deallocate(mach_task_self(), (vm_address_t)info, info_count * sizeof(*info));
    return info_count;
}

/* What grew with each of `times` rounds since `before`: something that is never given back. */
static uint64_t used_before[kZones];
static mach_zone_name_t zone_names[kZones];
static uint32_t known;

static void remember(void)
{
    known = zones(used_before, zone_names);
}

/* Each processor keeps some freed elements to itself, which looks like growth over a few rounds and
   does not go on. So a caller that gets a number may do more rounds and ask again. */
static uint32_t compare(const char *what, uint32_t rounds)
{
    static uint64_t after[kZones];
    uint32_t leaks = 0;

    known = zones(after, zone_names) == known ? known : 0;
    CHECK(known != 0);
    for (uint32_t i = 0; i < known; i++) {
        /* The pmap of x86_64 keeps entries that it had for a mapping, and when its reserve for the
           kernel is exactly full it takes a new one from this zone for the next all the same. */
        if (strcmp(zone_names[i].mzn_name, "pv_list") == 0)
            continue;
        /* A zone goes up and down by a few for other reasons. Every second plug is in a hub, so
           what is lost there alone is half as many. */
        if (after[i] > used_before[i] + rounds / 4) {
            printf("usb: %s: zone %.80s: %llu in use, %llu more\n", what, zone_names[i].mzn_name,
                   (unsigned long long)after[i], (unsigned long long)(after[i] - used_before[i]));
            leaks++;
        }
    }
    return leaks;
}

/* The events of a device that stays, opened and closed. */
static void open_again(uint32_t use, uint32_t rounds)
{
    struct device device;

    uint32_t done = 0, leaks;

    for (; done < kWarm && open_use(&device, use); done++)
        close_use(&device);
    remember();
    done = 0;
    do {
        for (uint32_t i = 0; i < rounds && open_use(&device, use); i++, done++)
            close_use(&device);
        leaks = compare("opened", done);
    } while (leaks != 0 && failures == 0 && done < kMore * rounds);
    CHECK(leaks == 0);
}

/* The plug of the keyboard is pulled while it types, and put back. */
static void pull_plugs(struct device *keyboard, uint32_t plugs)
{
    const uint32_t most = plugs > kWarm ? kWarm + kMore * (plugs - kWarm) : plugs;
    uint32_t until = plugs, leaks = 0;

    for (uint32_t i = 0; i < until && failures == 0; i++) {
        uint8_t event[512];
        int tries = 1000;

        if (i == kWarm)
            remember();
        say("pull plug", i);
        for (;;) {
            mach_port_t left;

            while (next(keyboard, event, sizeof(event), 10) != 0)
                ;
            left = find_use(kKeyboardUse, 1);
            if (left == MACH_PORT_NULL || --tries == 0)
                break;
            mach_port_deallocate(mach_task_self(), left);
        }
        CHECK(tries > 0);
        close_use(keyboard);
        say("put back plug", i);
        if (!open_use(keyboard, kKeyboardUse))
            return;
        say("plugged in", i);
        for (uint32_t key = 0; key < kAcknowledged; key++)
            CHECK(read_key(keyboard, key));
        if (i + 1 == until && until > kWarm) {
            leaks = compare("plugged in", until - kWarm);
            if (leaks != 0 && until < most)
                until += plugs - kWarm;
        }
    }
    CHECK(leaks == 0);
    if (plugs > 0 && plugs <= kWarm)
        printf("usb: with %u plugs the memory was not counted\n", plugs);
}

void usb(uint32_t events, uint32_t plugs)
{
    struct device keyboard, mouse;

    if (open_use(&keyboard, kKeyboardUse) && open_use(&mouse, kMouseUse)) {
        listen(&keyboard, &mouse, events);
        how_long();
        if (failures == 0)
            open_again(kMouseUse, 30);
        if (failures == 0)
            pull_plugs(&keyboard, plugs);
    }
    (void)finish("usb");
    printf("usb: done\n");
    fflush(stdout);
}
