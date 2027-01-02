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
#include <sys/wait.h>
#include <unistd.h>

#include "../userland/check.h"
#include "device.h"

/* iokit/IOKit/IOReturn.h and IOKitKeys.h. */
#define NO_RESOURCES ((kern_return_t)0xe00002be)
#define NOT_PRIVILEGED ((kern_return_t)0xe00002c1)
#define NO_SPACE ((kern_return_t)0xe00002db)
#define DELETE_KEY "IONVRAM-DELETE-PROPERTY"
#define DELETE_RESULT_KEY "IONVRAM-DELETEWRET-PROPERTY"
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
/* Names xnu's own rules know (IONVRAM.cpp, gVariablePermissions). */
#define ROOT_ONLY "testRootReq"
#define USER_WRITE "testUserWrite"
#define KERNEL_ONLY "testKernelOnly"
/* Read and changed only with com.apple.private.security.nvram.fmm. */
#define OWN_ENTITLEMENT "fmm-mobileme-token-FMM"
#define ENTITLED "/bin/entitled"
#define NEVER_DELETED "testNeverDel"
#define RESET_ONLY "testResetOnlyDel"
#define PLAIN "test-plain"
#define RACE "test-race"
#define FILL "test-fill"
#define SETTERS 4
#define ROUNDS 25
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

static int connect_options(void)
{
    static io_string_t path = "IODeviceTree:/options";

    return host_get_io_main(mach_host_self(), &io_main) == KERN_SUCCESS &&
           io_registry_entry_from_path(io_main, path, &options) == KERN_SUCCESS &&
           options != MACH_PORT_NULL;
}

/* Run work in a child, as user 501 when asked, and return what it returned:
 * a bit for each thing that went wrong, or -1 when there was no child. */
static int in_child(int (*work)(int), int argument, int unprivileged)
{
    int status = 0;
    pid_t child = fork();

    if (child < 0)
        return -1;
    if (child == 0) {
        /* A child has none of its parent's port rights. */
        if (unprivileged && (setgid(501) != 0 || setuid(501) != 0))
            _exit(0x7e);
        if (!connect_options())
            _exit(0x7f);
        _exit(work(argument));
    }
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status))
        return -1;
    return WEXITSTATUS(status);
}

/* What a program that is not root may do, by xnu's rules. */
static int unprivileged(int unused)
{
    int wrong = 0;
    uint8_t byte;

    (void)unused;
    if (getuid() != 501 || geteuid() != 501)
        wrong |= 0x01;
    if (!is(DATA, data_value, sizeof(data_value)))
        wrong |= 0x02; /* a plain variable is read by anyone */
    if (set_data(DATA, other_value, sizeof(other_value)) != NOT_PRIVILEGED)
        wrong |= 0x04; /* and written by an administrator */
    if (set_string(DELETE_RESULT_KEY, DATA) != NOT_PRIVILEGED)
        wrong |= 0x08;
    if (get(ROOT_ONLY, &byte, 1) != -1)
        wrong |= 0x10; /* not there for this caller */
    if (set_data(USER_WRITE, other_value, sizeof(other_value)) != KERN_SUCCESS)
        wrong |= 0x20; /* the one kind any program writes */
    if (set_string("ResetNVRam", "1") != NOT_PRIVILEGED ||
        set_string("ObliterateNVRam", "1") != NOT_PRIVILEGED)
        wrong |= 0x40;
    return wrong;
}

/*
 * The program again as /bin/entitled, not root, with the entitlements of
 * entitled.plist: to read and to write variables, and the one of a variable
 * that has an entitlement of its own.
 */
static int entitled(void)
{
    int wrong = 0;

    if (getuid() != 501 || geteuid() != 501)
        wrong |= 0x01;
    if (set_data(DATA, other_value, sizeof(other_value)) != KERN_SUCCESS ||
        !is(DATA, other_value, sizeof(other_value)))
        wrong |= 0x02; /* written without being an administrator */
    if (!is(ROOT_ONLY, data_value, sizeof(data_value)))
        wrong |= 0x04; /* and what only root reads is read */
    if (set_data(OWN_ENTITLEMENT, other_value, sizeof(other_value)) != KERN_SUCCESS ||
        !is(OWN_ENTITLEMENT, other_value, sizeof(other_value)))
        wrong |= 0x08;
    if (set_data(KERNEL_ONLY, other_value, sizeof(other_value)) != NOT_PRIVILEGED)
        wrong |= 0x10; /* an entitlement does not make a program the kernel */
#if defined(__x86_64__)
    if (set_string("boot-args", "-v") != NOT_PRIVILEGED)
        wrong |= 0x20;
#endif
    return wrong;
}

/* Runs /bin/entitled as a user who is not root; what it reports, or -1. */
static int run_entitled(void)
{
    static char path[] = ENTITLED;
    char *const arguments[] = {path, NULL};
    int status = 0;
    pid_t child = fork();

    if (child < 0)
        return -1;
    if (child == 0) {
        if (setgid(501) != 0 || setuid(501) != 0)
            _exit(0x7e);
        execv(path, arguments);
        _exit(0x7d);
    }
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status))
        return -1;
    return WEXITSTATUS(status);
}

/* One of several programs that set variables at the same time. */
static int setter(int number)
{
    char own[32];
    uint8_t value[64];

    snprintf(own, sizeof(own), RACE "-%d", number);
    for (int round = 0; round < ROUNDS; round++) {
        memset(value, number * 16 + (round & 15), sizeof(value));
        value[0] = (uint8_t)round;
        if (set_data(own, value, sizeof(value)) != KERN_SUCCESS ||
            set_data(RACE, value, sizeof(value)) != KERN_SUCCESS)
            return 1;
        if (!is(own, value, sizeof(value)))
            return 2;
    }
    return 0;
}

static void access_rules(void)
{
    int wrong;

    CHECK(set_data(DATA, data_value, sizeof(data_value)) == KERN_SUCCESS);
    CHECK(set_data(ROOT_ONLY, data_value, sizeof(data_value)) == KERN_SUCCESS);
    wrong = in_child(unprivileged, 0, 1);
    if (wrong != 0)
        printf("nvram: the unprivileged program reports 0x%x\n", wrong);
    CHECK(wrong == 0);
    /* Nothing it was refused happened. */
    CHECK(is(DATA, data_value, sizeof(data_value)));
    CHECK(is(ROOT_ONLY, data_value, sizeof(data_value)));
    CHECK(is(USER_WRITE, other_value, sizeof(other_value)));
    CHECK(absent("ResetNVRam") && absent("ObliterateNVRam"));

    /* Entitlements: a program that has them does what root may not, and
     * root without them is refused the variable that asks for one. */
    wrong = run_entitled();
    if (wrong != 0)
        printf("nvram: the entitled program reports 0x%x\n", wrong);
    CHECK(wrong == 0);
    CHECK(is(DATA, other_value, sizeof(other_value)));
    CHECK(absent(OWN_ENTITLEMENT));
    CHECK(set_data(OWN_ENTITLEMENT, data_value, sizeof(data_value)) == NOT_PRIVILEGED);
    CHECK(set_string(DELETE_RESULT_KEY, OWN_ENTITLEMENT) == NOT_PRIVILEGED);
    CHECK(set_data(DATA, data_value, sizeof(data_value)) == KERN_SUCCESS);

    /* Root is not the kernel. */
    CHECK(set_data(KERNEL_ONLY, other_value, sizeof(other_value)) == NOT_PRIVILEGED);
    CHECK(set_data("krn.test", other_value, sizeof(other_value)) == NOT_PRIVILEGED);
    CHECK(absent(KERNEL_ONLY) && absent("krn.test"));
    CHECK(set_data(NEVER_DELETED, other_value, sizeof(other_value)) == KERN_SUCCESS);
    CHECK(set_string(DELETE_RESULT_KEY, NEVER_DELETED) == NOT_PRIVILEGED);
    CHECK(set_data(RESET_ONLY, other_value, sizeof(other_value)) == KERN_SUCCESS);
    CHECK(set_string(DELETE_RESULT_KEY, RESET_ONLY) == NOT_PRIVILEGED);
    CHECK(is(NEVER_DELETED, other_value, sizeof(other_value)));
    CHECK(is(RESET_ONLY, other_value, sizeof(other_value)));
#if defined(__x86_64__)
    /* The kernel's command line is not a program's to change while the
     * machine's integrity configuration is in force. */
    CHECK(set_string("boot-args", "-v") == NOT_PRIVILEGED);
    CHECK(absent("boot-args"));
#endif

    /* An obliterate leaves what only a reset may clear; a reset takes that
     * too. Neither makes a variable of its name, and what is never deleted
     * stays. */
    CHECK(set_data(OTHER, other_value, sizeof(other_value)) == KERN_SUCCESS);
    CHECK(set_string("ObliterateNVRam", "1") == KERN_SUCCESS);
    CHECK(absent(DATA) && absent(ROOT_ONLY) && absent(USER_WRITE) && absent("ObliterateNVRam"));
    CHECK(is(RESET_ONLY, other_value, sizeof(other_value)));
    CHECK(is(NEVER_DELETED, other_value, sizeof(other_value)));
    CHECK(set_data(PLAIN, data_value, sizeof(data_value)) == KERN_SUCCESS);
    CHECK(set_string("ResetNVRam", "1") == KERN_SUCCESS);
    CHECK(absent(PLAIN) && absent(RESET_ONLY) && absent("ResetNVRam"));
    CHECK(is(NEVER_DELETED, other_value, sizeof(other_value)));
#if defined(__x86_64__)
    /* Another vendor's variable is the firmware's, not NVRAM's to clear. */
    CHECK(is(OTHER, other_value, sizeof(other_value)));
#endif
    CHECK(set_string(DELETE_KEY, OTHER) == KERN_SUCCESS);
    CHECK(absent(OTHER));
}

static void setters(void)
{
    pid_t children[SETTERS];
    uint8_t last[64], got[64];

    for (int i = 0; i < SETTERS; i++) {
        children[i] = fork();
        if (children[i] == 0)
            _exit(connect_options() ? setter(i + 1) : 0x7f);
    }
    for (int i = 0; i < SETTERS; i++) {
        int status = -1;

        CHECK(children[i] > 0 && waitpid(children[i], &status, 0) == children[i] &&
              WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
    /* Each one's own variable holds what it wrote last, and the one they
     * shared holds one program's last value, whole. */
    for (int i = 1; i <= SETTERS; i++) {
        char own[32];

        snprintf(own, sizeof(own), RACE "-%d", i);
        memset(last, i * 16 + ((ROUNDS - 1) & 15), sizeof(last));
        last[0] = ROUNDS - 1;
        CHECK(is(own, last, sizeof(last)));
        CHECK(set_string(DELETE_RESULT_KEY, own) == KERN_SUCCESS);
    }
    CHECK(get(RACE, got, sizeof(got)) == (long)sizeof(got));
    memset(last, got[1], sizeof(last));
    last[0] = got[0];
    CHECK(got[0] == ROUNDS - 1 && memcmp(got, last, sizeof(got)) == 0);
    CHECK(set_string(DELETE_RESULT_KEY, RACE) == KERN_SUCCESS);
}

#if defined(__x86_64__)
/*
 * A program cannot use the firmware's store up: it is refused while room is
 * left for the kernel's own variables, what it stored before still reads and
 * it can still delete. Last before the restart, because the firmware gives
 * the room of replaced values back only when it starts.
 */
static void full_store(void)
{
    static uint8_t bytes[LARGE_SIZE];
    kern_return_t kr = KERN_SUCCESS;
    int writes = 0;

    /* A new value each time: the firmware does not store one it already has. */
    do {
        large(bytes, (uint8_t)(200 + writes));
        kr = set_data(FILL, bytes, sizeof(bytes));
    } while (kr == KERN_SUCCESS && ++writes < 400);
    printf("nvram: the store took %d more writes of %d bytes\n", writes, LARGE_SIZE);
    CHECK(kr == NO_SPACE && writes > 0 && writes < 400);
    /* The refused value was not stored: the one before it still is. */
    large(bytes, (uint8_t)(200 + writes - 1));
    CHECK(is(FILL, bytes, sizeof(bytes)));
    CHECK(is(DATA, data_value, sizeof(data_value)));
    CHECK(set_string(DELETE_RESULT_KEY, FILL) == KERN_SUCCESS);
    CHECK(absent(FILL));
}
#endif

#define VOLATILE "IONVRAMVolatile"

/*
 * A machine whose firmware is not called once the kernel runs (efi-runtime=0,
 * or firmware that does not describe its runtime pages): NVRAM is there at
 * once, says that it keeps nothing, and the rules hold as ever.
 */
static void volatile_start(void)
{
    printf("nvram: a start without the firmware's services\n");
    CHECK(is(VOLATILE, "Yes", sizeof("Yes")));
    CHECK(set(VOLATILE, "<false/>") != KERN_SUCCESS);
    CHECK(absent(DATA) && absent(NEVER_DELETED) && absent("oem-banner"));
    access_rules();
    setters();
    CHECK(set_data(DATA, data_value, sizeof(data_value)) == KERN_SUCCESS);
    CHECK(set_string("oem-banner", "not kept") == KERN_SUCCESS);
    CHECK(is(DATA, data_value, sizeof(data_value)));
    CHECK(is("oem-banner", "not kept", sizeof("not kept")));
    CHECK(set_string(SYNC_KEY, DATA) == KERN_SUCCESS);
}

/* The next start of that machine: nothing of it is left. */
static void volatile_after(void)
{
    printf("nvram: the start after one without the firmware's services\n");
    CHECK(is(VOLATILE, "Yes", sizeof("Yes")));
    CHECK(absent(DATA) && absent(NEVER_DELETED) && absent("oem-banner") && absent(STAGE));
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
    /* This machine's store is one that keeps what it is given. */
    CHECK(absent(VOLATILE));
    access_rules();
    setters();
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
#if defined(__x86_64__)
    full_store();
#endif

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

int main(int argc, char **argv)
{
    static char args[1024];
    size_t size = sizeof(args) - 1;
    const char *plan, *clock;
    char stage = 0;

    if (argc > 0 && strcmp(argv[0], ENTITLED) == 0)
        return connect_options() ? entitled() : 0x7f;
    if (!open_console() || sysctlbyname("kern.bootargs", args, &size, NULL, 0) != 0)
        return 1;
    printf("nvram: begin\n");
    uptime("at the first program");
    plan = strstr(args, "nvram=");
    plan = plan ? plan + strlen("nvram=") : "";
    clock = strstr(args, "clock=");

    CHECK(connect_options());
    if (failures == 0) {
        resources();
        if (get(STAGE, &stage, 1) != 1)
            stage = 0;
        if (strncmp(plan, "volatile-after", 14) == 0)
            volatile_after();
        else if (strncmp(plan, "volatile", 8) == 0)
            volatile_start();
        else if (strncmp(plan, "store", 5) == 0 && stage == 0)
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
