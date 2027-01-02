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
enum { kWarm = 12 };                      /* plugs pulled before memory is counted */
enum { kMore = 4 };                       /* times it has to grow to be called a leak */
enum { kZones = 4096 };

static uint32_t times[1 << 16];
static uint32_t count;
static mach_port_t slot; /* what the driver of the controller is on */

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

static int open_service(struct device *device, mach_port_t service)
{
    memset(device, 0, sizeof(*device));
    device->service = service;
    CHECK(device->service != MACH_PORT_NULL);
    if (device->service == MACH_PORT_NULL)
        return 0;
    CHECK(open_connection(device->service, 0, &device->events) == KERN_SUCCESS);
    map_queue(device, 0);
    CHECK(call(device->events, kOpenEvents, 0, 1, NULL, 0) == KERN_SUCCESS);
    return failures == 0;
}

static int open_use(struct device *device, uint32_t use)
{
    return open_service(device, find_use(use, 1200));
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

/* The PCI device that `service` is on, however many hubs are between them. */
static mach_port_t slot_of(mach_port_t service)
{
    mach_port_t at = service;
    boolean_t found = FALSE;

    while (io_object_conforms_to(at, (char *)(uintptr_t) "IOPCIDevice", &found) == KERN_SUCCESS &&
           !found) {
        mach_port_t parents = MACH_PORT_NULL, above = MACH_PORT_NULL;

        if (io_registry_entry_get_parent_iterator(at, (char *)(uintptr_t) "IOService", &parents) ==
            KERN_SUCCESS) {
            (void)io_iterator_next(parents, &above);
            mach_port_deallocate(mach_task_self(), parents);
        }
        if (at != service)
            mach_port_deallocate(mach_task_self(), at);
        if (above == MACH_PORT_NULL)
            return MACH_PORT_NULL;
        at = above;
    }
    return found ? at : MACH_PORT_NULL;
}

/* The system has no such device any more, but its driver may still be at work on the last reports.
   The port of a service dies when its end begins, and until that is over all that is above it is
   busy, so the slot of the controller, which stays, says when nothing more can come. What did come
   is here. Returns how many events that were. */
static uint32_t last_events(struct device *device)
{
    const mach_timespec_t most = {.tv_sec = 30};
    mach_port_type_t type = 0;
    uint8_t event[512];
    uint32_t events = 0;
    int tries = 1000;
    kern_return_t kr;

    while (mach_port_type(mach_task_self(), device->service, &type) == KERN_SUCCESS &&
           (type & MACH_PORT_TYPE_DEAD_NAME) == 0 && --tries > 0)
        usleep(10000);
    CHECK((type & MACH_PORT_TYPE_DEAD_NAME) != 0);
    kr = io_service_wait_quiet(slot, most);
    if (kr != KERN_SUCCESS)
        printf("usb: the driver of a pulled device has not stopped: %#x\n", kr);
    CHECK(kr == KERN_SUCCESS);
    while (next(device, event, sizeof(event), 0) != 0)
        events++;
    return events;
}

static mach_port_t find_tablet(int tries)
{
    return find("<dict><key>IOProviderClass</key><string>IOHIDEventService</string>"
                "<key>IOPropertyMatch</key><dict><key>Product</key>"
                "<string>QEMU USB Tablet</string></dict></dict>",
                tries);
}

/* A tablet says where the pointer is and not how far it went. Its range is the window of the host,
   so each place has to come out as it went in, at the edges too. */
static void point(void)
{
    enum { kLast = 32767, kWhole = 65536 }; /* the range of the tablet, and of an event */
    static const uint16_t places[][2] = {{16384, 16384}, {0, 0},        {kLast, 0}, {0, kLast},
                                         {kLast, kLast}, {6553, 26214}, {1, 32766}, {2457, 30310}};
    struct device tablet;
    uint8_t event[512];
    int tries = 1000;

    printf("usb: plug in a tablet\n");
    fflush(stdout);
    if (!open_service(&tablet, find_tablet(1200)))
        return;
    for (size_t i = 0; i < sizeof(places) / sizeof(places[0]) && failures == 0; i++) {
        uint32_t size;
        int good = 1;

        printf("usb: point at %u %u\n", places[i][0], places[i][1]);
        fflush(stdout);
        size = next(&tablet, event, sizeof(event), 10000);
        CHECK(size >= kPointerButtons + 4 && u32(event, kEventType) == kTypePointer);
        for (uint32_t axis = 0; axis < 2 && failures == 0; axis++) {
            const int32_t is = (int32_t)u32(event, kPointerX + 4 * axis);
            const int32_t want = (int32_t)((uint32_t)places[i][axis] * kWhole / kLast);

            good = good && is >= want - 3 && is <= want + 3;
        }
        if (!good)
            printf("usb: the tablet is at %d %d of %d\n", (int)u32(event, kPointerX),
                   (int)u32(event, kPointerY), kWhole);
        CHECK(good);
    }
    printf("usb: pull the tablet\n");
    fflush(stdout);
    for (;;) {
        const mach_port_t left = find_tablet(1);

        if (left == MACH_PORT_NULL || --tries == 0)
            break;
        mach_port_deallocate(mach_task_self(), left);
        usleep(10000);
    }
    CHECK(tries > 0);
    (void)last_events(&tablet);
    close_use(&tablet);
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

/* What is never given back shows as growth. A count is taken after every few rounds, and where the
   least of the last third is more than the most of the first third, the zone has grown. Much is
   freed a little later by another thread, so each of these is itself the least of a few looks. */
static mach_zone_name_t zone_names[kZones];
static uint64_t early[kZones], late[kZones], late_before[kZones];
static uint8_t grew[kZones]; /* times in turn */
static uint32_t known, taken, wanted, sets;

static void begin_set(uint32_t counts)
{
    taken = 0;
    wanted = counts;
    memset(early, 0, sizeof(early));
    memset(late, 0xff, sizeof(late));
}

static void begin_count(uint32_t counts)
{
    static uint64_t used[kZones];

    known = zones(used, zone_names);
    sets = 0;
    memset(grew, 0, sizeof(grew));
    memset(late_before, 0, sizeof(late_before));
    begin_set(counts);
}

static void take_count(void)
{
    static uint64_t least[kZones], used[kZones];
    const uint32_t third = (wanted + 2) / 3;

    memset(least, 0xff, sizeof(least));
    for (int look = 0; look < 8; look++) {
        if (look != 0)
            usleep(20000);
        CHECK(known != 0 && zones(used, zone_names) == known);
        for (uint32_t i = 0; i < known; i++)
            least[i] = used[i] < least[i] ? used[i] : least[i];
    }
    for (uint32_t i = 0; i < known; i++) {
        if (taken < third && least[i] > early[i])
            early[i] = least[i];
        if (taken >= wanted - third && least[i] < late[i])
            late[i] = least[i];
    }
    taken++;
}

/* How many zones have grown in every set of counts up to now, and ended each higher than the one
   before. Something may also come to stay once, or come and go with the sets, so a caller that gets
   a number takes another set: what grows kMore times in turn has a leak. */
static uint32_t grown(const char *what)
{
    uint32_t leaks = 0;

    CHECK(taken == wanted);
    sets++;
    for (uint32_t i = 0; i < known; i++) {
        const bool higher = late[i] > early[i] && late[i] > late_before[i];

        late_before[i] = late[i];
        /* The magazines hold what each processor keeps of the other zones: the allocator alone has
           them, and takes more while processors compete for a zone. */
        if (!higher || strcmp(zone_names[i].mzn_name, "zcc_magazine_zone") == 0) {
            grew[i] = 0;
            continue;
        }
        printf("usb: %s: zone %.80s: from %llu to %llu\n", what, zone_names[i].mzn_name,
               (unsigned long long)early[i], (unsigned long long)late[i]);
        if (++grew[i] == sets)
            leaks++;
    }
    begin_set(wanted);
    return leaks;
}

/* The events of a device that stays, opened and closed. */
static void open_again(uint32_t use, uint32_t rounds)
{
    struct device device;

    uint32_t leaks;

    for (uint32_t i = 0; i < kWarm && open_use(&device, use); i++)
        close_use(&device);
    begin_count(rounds / 3);
    do {
        for (uint32_t i = 1; i <= rounds && open_use(&device, use); i++) {
            close_use(&device);
            if (i % 3 == 0)
                take_count();
        }
        leaks = failures == 0 ? grown("opened") : 0;
    } while (leaks != 0 && sets < kMore);
    CHECK(leaks == 0);
}

/* Reads what is left of a device until the system has it no more, and says how many events. */
static uint32_t gone(struct device *device, uint32_t use)
{
    uint8_t event[512];
    uint32_t events = 0;
    int tries = 1000;

    for (;;) {
        mach_port_t left;

        while (next(device, event, sizeof(event), 10) != 0)
            events++;
        left = find_use(use, 1);
        if (left == MACH_PORT_NULL || --tries == 0)
            break;
        mach_port_deallocate(mach_task_self(), left);
    }
    CHECK(tries > 0);
    return events + last_events(device);
}

/* The plug of the keyboard is pulled while it types, and put back. The mouse moves before and after
   that, 48 to the right and 32 up in all, and nothing of it may be lost. */
static void pull_plugs(struct device *keyboard, struct device *mouse, uint32_t plugs)
{
    const uint32_t most = plugs > kWarm ? kWarm + kMore * (plugs - kWarm) : plugs;
    uint32_t until = plugs, leaks = 0;

    for (uint32_t i = 0; i < until && failures == 0; i++) {
        int32_t at[2] = {0};

        if (i == kWarm)
            begin_count((plugs - kWarm) / 4);
        say("pull plug", i);
        (void)gone(keyboard, kKeyboardUse);
        follow(mouse, at, 48, -32, 10000);
        CHECK(at[0] == 48 && at[1] == -32);
        close_use(keyboard);
        say("put back plug", i);
        if (!open_use(keyboard, kKeyboardUse))
            return;
        say("plugged in", i);
        for (uint32_t key = 0; key < kAcknowledged; key++)
            CHECK(read_key(keyboard, key));
        /* The same devices are there after each four, one of which was the hub. */
        if (i >= kWarm && i % 4 == 3)
            take_count();
        if (i + 1 == until && until > kWarm) {
            leaks = grown("plugged in");
            if (leaks != 0 && until < most)
                until += plugs - kWarm;
        }
    }
    CHECK(leaks == 0);
    if (plugs > 0 && plugs <= kWarm)
        printf("usb: with %u plugs the memory was not counted\n", plugs);
}

/* The driver of the controller stops while both devices are at work, and starts again. What was
   typed before is letters that the first key after that, an A, is not among. */
static void stop_driver(struct device *keyboard, struct device *mouse, uint32_t stops)
{
    const mach_port_t stop = find_class("USBStop");
    const uint32_t warm = stops / 3, most = warm + kMore * (stops - warm);
    uint32_t until = stops, leaks = 0, cut = 0;

    CHECK(stop != MACH_PORT_NULL);
    for (uint32_t i = 0; i < until && failures == 0; i++) {
        uint8_t event[512];
        uint32_t size;

        if (i == warm)
            begin_count(stops - warm);
        say("stop the driver", i);
        /* The first of eight key events is here, and each time a little later the driver stops. */
        CHECK(next(keyboard, event, sizeof(event), 10000) != 0);
        usleep(i % 16 * 500);
        CHECK(set(stop, 0, "<string>stop</string>") == KERN_SUCCESS);
        cut += 1 + gone(keyboard, kKeyboardUse) < kAcknowledged;
        (void)gone(mouse, kMouseUse);
        close_use(keyboard);
        close_use(mouse);
        CHECK(set(stop, 0, "<string>start</string>") == KERN_SUCCESS);
        if (!open_use(keyboard, kKeyboardUse) || !open_use(mouse, kMouseUse))
            return;
        say("started the driver", i);
        do {
            size = next(keyboard, event, sizeof(event), 10000);
        } while (size >= kKeyboardDown + 4 && u16(event, kKeyboardUsage) != 4);
        CHECK(size >= kKeyboardDown + 4 && (u32(event, kKeyboardDown) & 1) == 1);
        for (uint32_t key = 1; key < kAcknowledged; key++)
            CHECK(read_key(keyboard, key));
        CHECK(next(mouse, event, sizeof(event), 10000) != 0);
        while (next(mouse, event, sizeof(event), 200) != 0)
            ;
        if (i >= warm && stops >= kWarm)
            take_count();
        if (i + 1 == until && stops >= kWarm) {
            leaks = grown("stopped");
            if (leaks != 0 && until < most)
                until += stops - warm;
        }
    }
    CHECK(leaks == 0);
    /* Most of the time it was in the middle of the keys: the later ones never came. */
    CHECK(cut >= until / 2);
    printf("usb: the driver stopped and started %u times, %u of them while a key was typed\n",
           until, cut);
    if (stops > 0 && stops < kWarm)
        printf("usb: with %u stops the memory was not counted\n", stops);
}

void usb(uint32_t events, uint32_t plugs)
{
    struct device keyboard, mouse;

    if (open_use(&keyboard, kKeyboardUse) && open_use(&mouse, kMouseUse)) {
        slot = slot_of(keyboard.service);
        CHECK(slot != MACH_PORT_NULL);
        listen(&keyboard, &mouse, events);
        how_long();
        if (failures == 0)
            point();
        if (failures == 0)
            open_again(kMouseUse, 30);
        if (failures == 0)
            pull_plugs(&keyboard, &mouse, plugs);
        if (failures == 0)
            stop_driver(&keyboard, &mouse, plugs);
    }
    (void)finish("usb");
    printf("usb: done\n");
    fflush(stdout);
}
