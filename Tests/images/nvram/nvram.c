/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Stores NVRAM variables and sets the clock the way nvram(8) and date(1) do, as
 * process 1 (Tests/boot/smoke-nvram.sh): through the /options entry of the
 * registry, and settimeofday(2). The word after "nvram=" in the boot-args says
 * what is expected:
 *
 *   store   On a machine with none of this program's variables: store them, set
 *           the clock to SET_CLOCK and restart the machine. The start after it
 *           finds them, checks the clock went on from SET_CLOCK, changes some
 *           and ends.
 *   check   On a machine switched off and on since: the variables are as the
 *           second start left them.
 *
 * "clock=" in the boot-args is the time the machine's clock was started with, in
 * seconds since 1970; the kernel's time has to be within CLOCK_SLACK after it.
 * The lines "nvram: uptime" give the kernel's time at the first program and at
 * the restart, for the boot-time figures of Docs/design/platform-nvram.md. On
 * x86_64 the counter starts again with the machine; QEMU's arm64 machine lets
 * it run on through a restart, so there the time a start took is the time at
 * its first program less the time at the restart before it.
 */

#include <device/device_types.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <mach/mach_time.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <unistd.h>

#include "../userland/check.h"
#include "device.h"

/* iokit/IOKit/IOReturn.h and IOKitKeys.h. */
#define NO_RESOURCES ((kern_return_t)0xe00002be)
#define DELETE_KEY "IONVRAM-DELETE-PROPERTY"
#define SYNC_KEY "IONVRAM-FORCESYNCNOW-PROPERTY"

#define SET_CLOCK 2000000000 /* 2033-05-18 03:33:20 UTC */
#define CLOCK_SLACK 900      /* a start under emulation, with room */

/* Names xnu has no type for are data. test-bool and test-num are its own
 * names for a boolean and a number, oem-banner is a string. */
#define STAGE "test-stage"
#define DATA "test-data"
#define LARGE "test-large"
#define GONE "test-gone"
#define OTHER "3A1B2C3D-4E5F-4A6B-8C7D-9E0F1A2B3C4D:test-other"
#define LARGE_SIZE 3000
/*
 * How often the large variable is written again. On arm64 that is more bytes
 * than a bank of the board's flash holds, so the kernel has to move the store
 * to the other bank on the way. On x86_64 it has to stay inside the firmware's
 * store: firmware built from edk2 frees the room of replaced values only when
 * it starts (its variable driver does not reclaim after ExitBootServices), and
 * until then refuses the write, which the kernel reports as no space.
 */
#if defined(__arm64__)
#define CHURN 100
#else
#define CHURN 20
#endif

static mach_port_t io_main;
static mach_port_t options;

static const uint8_t data_value[] = {0x00, 0x01, 0xff, 0x80, 'a', 0x00, 0x7f, 0xfe};
static const uint8_t other_value[] = {0xde, 0xad, 0xbe, 0xef};

static int open_console(void)
{
    for (int fd = 0; fd <= 2; fd++)
        close(fd);
    return open("/dev/console", O_RDWR | O_NOCTTY) == 0 && dup(0) == 1 && dup(0) == 2;
}

/* One <key>..</key>value pair, the whole plist around it, to /options. */
static kern_return_t set(const char *name, const char *value)
{
    static char plist[8192];
    kern_return_t result = KERN_FAILURE;
    kern_return_t kr;
    int length;

    length = snprintf(plist, sizeof(plist),
                      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                      "<plist version=\"1.0\"><dict><key>%s</key>%s</dict></plist>\n",
                      name, value);
    if (length < 0 || (size_t)length >= sizeof(plist))
        return KERN_NO_SPACE;
    kr = io_registry_entry_set_properties(options, plist, (mach_msg_type_number_t)length + 1,
                                          &result);
    return kr != KERN_SUCCESS ? kr : result;
}

static kern_return_t set_data(const char *name, const uint8_t *bytes, size_t size)
{
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static char value[6000];
    size_t at = 0;

    if (size > 4000)
        return KERN_NO_SPACE;
    at += (size_t)snprintf(value, sizeof(value), "<data>");
    for (size_t i = 0; i < size; i += 3) {
        uint32_t group = (uint32_t)bytes[i] << 16;

        if (i + 1 < size)
            group |= (uint32_t)bytes[i + 1] << 8;
        if (i + 2 < size)
            group |= bytes[i + 2];
        value[at++] = digits[group >> 18];
        value[at++] = digits[group >> 12 & 63];
        value[at++] = i + 1 < size ? digits[group >> 6 & 63] : '=';
        value[at++] = i + 2 < size ? digits[group & 63] : '=';
    }
    memcpy(value + at, "</data>", sizeof("</data>"));
    return set(name, value);
}

static kern_return_t set_string(const char *name, const char *text)
{
    char value[256];

    snprintf(value, sizeof(value), "<string>%s</string>", text);
    return set(name, value);
}

/* The bytes of a variable and how many, or -1 when there is none. */
static long get(const char *name, void *bytes, size_t size)
{
    static io_struct_inband_t buffer;
    static io_name_t key;
    mach_msg_type_number_t count = sizeof(buffer);
    kern_return_t kr;

    strlcpy(key, name, sizeof(key));
    kr = io_registry_entry_get_property_bytes(options, key, buffer, &count);
    if (kr != KERN_SUCCESS) {
        if (kr != NO_RESOURCES)
            printf("nvram: reading %s: error 0x%x\n", name, kr);
        return -1;
    }
    memcpy(bytes, buffer, count < size ? count : size);
    return (long)count;
}

static int is(const char *name, const void *want, size_t size)
{
    static uint8_t got[4096];

    return get(name, got, sizeof(got)) == (long)size && memcmp(got, want, size) == 0;
}

/* A number is as wide as it was made: 64 bits from a property list, 32 once
 * the kernel has read it back from the store. */
static int is_number(const char *name, uint64_t want)
{
    uint64_t wide = 0;
    uint32_t narrow = 0;
    long size = get(name, &wide, sizeof(wide));

    memcpy(&narrow, &wide, sizeof(narrow));
    return (size == 4 && narrow == want) || (size == 8 && wide == want);
}

static int absent(const char *name)
{
    uint8_t byte;

    return get(name, &byte, 1) == -1;
}

static void large(uint8_t *bytes, uint8_t salt)
{
    for (size_t i = 0; i < LARGE_SIZE; i++)
        bytes[i] = (uint8_t)(i * 131u + (i >> 8) + salt);
}

static long now(void)
{
    struct timeval time;

    return gettimeofday(&time, NULL) == 0 ? (long)time.tv_sec : -1;
}

static void uptime(const char *when)
{
    mach_timebase_info_data_t base;
    uint64_t ms;

    mach_timebase_info(&base);
    ms = mach_continuous_time() / 1000000u * base.numer / base.denom;
    printf("nvram: uptime %s %llu.%03llu s\n", when, ms / 1000, ms % 1000);
}

/* What a program finds when the kernel's waits were answered. */
static void resources(void)
{
    static io_struct_inband_t buffer;
    static io_string_t path = "IOService:/IOResources";
    static io_name_t nvram = "IONVRAM";
    static io_name_t rtc = "IORTC";
    mach_msg_type_number_t count = sizeof(buffer);
    mach_port_t entry = MACH_PORT_NULL;

    CHECK(io_registry_entry_from_path(io_main, path, &entry) == KERN_SUCCESS &&
          entry != MACH_PORT_NULL);
    /* A resource published with no value has the name of the plane as its value
     * (IOService::publishResource). */
    CHECK(io_registry_entry_get_property_bytes(entry, nvram, buffer, &count) == KERN_SUCCESS &&
          strcmp(buffer, "IOService") == 0);
    /* The clock's is the driver itself, which has no bytes: any answer but "none". */
    count = sizeof(buffer);
    CHECK(io_registry_entry_get_property_bytes(entry, rtc, buffer, &count) != NO_RESOURCES);
}

static void sync_variables(void)
{
    CHECK(set_string(SYNC_KEY, STAGE) == KERN_SUCCESS);
}

static void first_start(long clock)
{
    static uint8_t bytes[LARGE_SIZE];
    struct timeval time = {.tv_sec = SET_CLOCK};
    long seconds = now();

    printf("nvram: the first start\n");
    printf("nvram: clock %ld, started at %ld\n", seconds, clock);
    CHECK(clock > 0 && seconds >= clock && seconds <= clock + CLOCK_SLACK);

    CHECK(absent(DATA) && absent(LARGE) && absent(GONE) && absent(OTHER));
    CHECK(set_data(DATA, data_value, sizeof(data_value)) == KERN_SUCCESS);
    large(bytes, 0);
    CHECK(set_data(LARGE, bytes, sizeof(bytes)) == KERN_SUCCESS);
    CHECK(set_data(GONE, other_value, sizeof(other_value)) == KERN_SUCCESS);
    CHECK(set_data(OTHER, other_value, sizeof(other_value)) == KERN_SUCCESS);
    CHECK(set("test-bool", "<true/>") == KERN_SUCCESS);
    CHECK(set("test-num", "<integer>305419896</integer>") == KERN_SUCCESS);
    CHECK(set_string("oem-banner", "kept over a restart") == KERN_SUCCESS);
    /* A value of the wrong type for its name is refused, and nothing is stored. */
    CHECK(set("test-num", "<true/>") != KERN_SUCCESS);

    /* Read back at once, in the types xnu gives them. */
    CHECK(is(DATA, data_value, sizeof(data_value)));
    CHECK(is(LARGE, bytes, sizeof(bytes)));
    CHECK(is(OTHER, other_value, sizeof(other_value)));
    CHECK(is("test-bool", "Yes", sizeof("Yes")));
    CHECK(is_number("test-num", 305419896));
    CHECK(is("oem-banner", "kept over a restart", sizeof("kept over a restart")));

    CHECK(is(GONE, other_value, sizeof(other_value)));
    CHECK(set_string(DELETE_KEY, GONE) == KERN_SUCCESS);
    CHECK(absent(GONE));

    CHECK(set_data(STAGE, (const uint8_t *)"1", 1) == KERN_SUCCESS);
    sync_variables();

    CHECK(settimeofday(&time, NULL) == 0);
    seconds = now();
    CHECK(seconds >= SET_CLOCK && seconds <= SET_CLOCK + 5);
    (void)finish("nvram");
    if (failures != 0)
        return;
    uptime("at the restart");
    printf("nvram: restarting\n");
    fflush(stdout);
    sync();
    reboot(RB_AUTOBOOT);
    CHECK(!"the machine restarted");
}

static void kept(uint8_t salt)
{
    static uint8_t bytes[LARGE_SIZE];

    CHECK(is(DATA, data_value, sizeof(data_value)));
    CHECK(is(OTHER, other_value, sizeof(other_value)));
    CHECK(is("test-bool", "Yes", sizeof("Yes")));
    CHECK(is("oem-banner", "kept over a restart", sizeof("kept over a restart")));
    CHECK(absent(GONE));
    large(bytes, salt);
    CHECK(is(LARGE, bytes, sizeof(bytes)));
}

static void second_start(void)
{
    static uint8_t bytes[LARGE_SIZE];
    long seconds = now();

    printf("nvram: the start after the restart\n");
    printf("nvram: clock %ld, set to %d\n", seconds, SET_CLOCK);
    /* The kernel wrote the time it was given to the machine's clock, and this
     * start read it there. */
    CHECK(seconds >= SET_CLOCK && seconds <= SET_CLOCK + CLOCK_SLACK);
    kept(0);
    CHECK(is_number("test-num", 305419896));

    /* A value changed, one grown in place of the old, one deleted. */
    CHECK(set("test-num", "<integer>19088743</integer>") == KERN_SUCCESS);
    /* Written again and again (see CHURN): nothing else may be lost. */
    for (int round = 0; round < CHURN && failures == 0; round++) {
        large(bytes, (uint8_t)(100 + round));
        CHECK(set_data(LARGE, bytes, sizeof(bytes)) == KERN_SUCCESS);
        sync_variables();
    }
    large(bytes, 7);
    CHECK(set_data(LARGE, bytes, sizeof(bytes)) == KERN_SUCCESS);
    CHECK(set_string(DELETE_KEY, "test-bool") == KERN_SUCCESS);
    CHECK(set("test-bool", "<false/>") == KERN_SUCCESS);
    CHECK(set_data(STAGE, (const uint8_t *)"2", 1) == KERN_SUCCESS);
    sync_variables();
    CHECK(is("test-bool", "No", sizeof("No")));
}

static void later_start(long clock)
{
    static uint8_t bytes[LARGE_SIZE];
    long seconds = now();

    printf("nvram: a start after the machine was off\n");
    printf("nvram: clock %ld, started at %ld\n", seconds, clock);
    CHECK(clock > 0 && seconds >= clock && seconds <= clock + CLOCK_SLACK);
    CHECK(is(DATA, data_value, sizeof(data_value)));
    CHECK(is(OTHER, other_value, sizeof(other_value)));
    CHECK(is("test-bool", "No", sizeof("No")));
    CHECK(is_number("test-num", 19088743));
    CHECK(is("oem-banner", "kept over a restart", sizeof("kept over a restart")));
    CHECK(absent(GONE));
    large(bytes, 7);
    CHECK(is(LARGE, bytes, sizeof(bytes)));
}

int main(void)
{
    static char args[1024];
    static io_string_t path = "IODeviceTree:/options";
    size_t size = sizeof(args) - 1;
    const char *plan, *clock;
    char stage = 0;

    if (!open_console() || sysctlbyname("kern.bootargs", args, &size, NULL, 0) != 0)
        return 1;
    printf("nvram: begin\n");
    uptime("at the first program");
    plan = strstr(args, "nvram=");
    plan = plan ? plan + strlen("nvram=") : "";
    clock = strstr(args, "clock=");

    CHECK(host_get_io_main(mach_host_self(), &io_main) == KERN_SUCCESS);
    CHECK(io_registry_entry_from_path(io_main, path, &options) == KERN_SUCCESS &&
          options != MACH_PORT_NULL);
    if (failures == 0) {
        resources();
        if (get(STAGE, &stage, 1) != 1)
            stage = 0;
        if (strncmp(plan, "store", 5) == 0 && stage == 0)
            first_start(clock ? atol(clock + strlen("clock=")) : 0);
        else if (strncmp(plan, "store", 5) == 0 && stage == '1')
            second_start();
        else if (strncmp(plan, "check", 5) == 0 && stage == '2')
            later_start(clock ? atol(clock + strlen("clock=")) : 0);
        else
            CHECK(!"a plan in the boot-args that fits the stage the variables are at");
    }
    (void)finish("nvram");
    printf("nvram: done\n");
    fflush(stdout);
    for (;;)
        pause();
}
