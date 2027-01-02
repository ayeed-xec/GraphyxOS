// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The job of Tests/boot/smoke-power.sh: powerd by the calls of IOKit.framework, and by pmset and
// caffeinate as a person runs them. Without an argument it is root and starts itself again as an
// ordinary user ("user"), as a program that dies with things in powerd ("leaves") and as one that
// ends with a status of its own ("ends"), and as one that releases a connection that is not its own
// ("releases").

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/ps/IOPSKeys.h>
#include <IOKit/ps/IOPSKeysPrivate.h>
#include <IOKit/ps/IOPowerSources.h>
#include <IOKit/ps/IOPowerSourcesPrivate.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <IOKit/pwr_mgt/IOPMLibPrivate.h>
#include <libproc.h>
#include <mach/mach.h>
#include <servers/bootstrap.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xpc/xpc.h>

#include "check.h"
#include "powermanagement.h"
#include "run.h"

#define PMSET "/usr/bin/pmset"
#define CAFFEINATE "/usr/bin/caffeinate"
#define SELF "/bin/power"
#define ORDINARY_USER 1001
#define OWN_STATUS 7

// The level of a type of assertion in the whole system, -1 if powerd does not say.
static int level(CFStringRef type)
{
    CFDictionaryRef status = NULL;
    CFNumberRef number;
    int value = -1;

    if (IOPMCopyAssertionsStatus(&status) != kIOReturnSuccess || status == NULL)
        return -1;
    number = CFDictionaryGetValue(status, type);
    if (number != NULL)
        CFNumberGetValue(number, kCFNumberIntType, &value);
    CFRelease(status);
    return value;
}

// How many assertions a process has with that name (any, without one).
static int held(pid_t pid, CFStringRef name)
{
    CFDictionaryRef all = NULL;
    CFNumberRef key = CFNumberCreate(NULL, kCFNumberIntType, &pid);
    CFArrayRef list;
    int count = 0;

    if (IOPMCopyAssertionsByProcess(&all) == kIOReturnSuccess && all != NULL) {
        list = CFDictionaryGetValue(all, key);
        for (CFIndex i = 0; list != NULL && i < CFArrayGetCount(list); i++) {
            CFDictionaryRef one = CFArrayGetValueAtIndex(list, i);
            CFStringRef its = CFDictionaryGetValue(one, kIOPMAssertionNameKey);
            count += name == NULL || (its != NULL && CFEqual(its, name));
        }
        CFRelease(all);
    }
    CFRelease(key);
    return count;
}

// Whether a tool printed something; if not, what it did print.
static bool says(struct ran ran, const char *text)
{
    if (strstr(ran.out, text) != NULL)
        return true;
    printf("it did not say '%s', but:\n%s\n", text, ran.out);
    return false;
}

static void assertions(void)
{
    const CFStringRef type = kIOPMAssertPreventUserIdleSystemSleep, name = CFSTR("power test");
    IOPMAssertionID first = kIOPMNullAssertionID, second = kIOPMNullAssertionID;
    CFDictionaryRef properties;

    CHECK_IS(level(type), 0);
    CHECK_IS(held(getpid(), NULL), 0);
    CHECK_IS(IOPMAssertionCreateWithName(type, kIOPMAssertionLevelOn, name, &first),
             kIOReturnSuccess);
    CHECK(first != kIOPMNullAssertionID);
    CHECK(eventually(^bool {
      return level(type) == 1;
    }));
    CHECK_IS(held(getpid(), name), 1);
    properties = IOPMAssertionCopyProperties(first);
    CHECK(properties != NULL && CFEqual(CFDictionaryGetValue(properties, kIOPMAssertionTypeKey),
                                        kIOPMAssertPreventUserIdleSystemSleep));
    if (properties != NULL)
        CFRelease(properties);

    // Two of them: the system stays awake until both are gone.
    CHECK_IS(IOPMAssertionCreateWithName(type, kIOPMAssertionLevelOn, name, &second),
             kIOReturnSuccess);
    CHECK(second != first);
    CHECK_IS(IOPMAssertionRelease(first), kIOReturnSuccess);
    CHECK(eventually(^bool {
      return held(getpid(), name) == 1;
    }));
    CHECK_IS(level(type), 1);

    // One that is retained needs two releases.
    IOPMAssertionRetain(second);
    CHECK_IS(IOPMAssertionRelease(second), kIOReturnSuccess);
    CHECK_IS(held(getpid(), name), 1);
    CHECK_IS(IOPMAssertionRelease(second), kIOReturnSuccess);
    CHECK(eventually(^bool {
      return level(type) == 0 && held(getpid(), NULL) == 0;
    }));
    CHECK(IOPMAssertionRelease(second) != kIOReturnSuccess);
}

// An assertion that gives up by itself after a second.
static void timeout(void)
{
    const CFStringRef type = kIOPMAssertPreventUserIdleSystemSleep;
    IOPMAssertionID assertion = kIOPMNullAssertionID;

    CHECK_IS(IOPMAssertionCreateWithDescription(type, CFSTR("for a second"), NULL, NULL, NULL, 1,
                                                kIOPMAssertionTimeoutActionRelease, &assertion),
             kIOReturnSuccess);
    CHECK(eventually(^bool {
      return level(type) == 1;
    }));
    CHECK(eventually(^bool {
      return level(type) == 0;
    }));
}

// Types and properties that need an entitlement this program does not have.
static void refusals(void)
{
    IOPMAssertionID assertion = kIOPMNullAssertionID;
    CFMutableDictionaryRef wants = CFDictionaryCreateMutable(
        NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

    CFDictionarySetValue(wants, kIOPMAssertionTypeKey, kIOPMAssertInteractivePushServiceTask);
    CFDictionarySetValue(wants, kIOPMAssertionNameKey, CFSTR("no entitlement"));
    CHECK_IS(IOPMAssertionCreateWithProperties(wants, &assertion), kIOReturnNotPrivileged);
    CFDictionarySetValue(wants, kIOPMAssertionTypeKey, kIOPMAssertPreventUserIdleSystemSleep);
    CFDictionarySetValue(wants, kIOPMAssertionAppliesOnLidClose, kCFBooleanTrue);
    CHECK_IS(IOPMAssertionCreateWithProperties(wants, &assertion), kIOReturnNotPrivileged);
    CFDictionaryRemoveValue(wants, kIOPMAssertionAppliesOnLidClose);
    CFDictionarySetValue(wants, kIOPMAssertionTypeKey, CFSTR("no such type"));
    CHECK(IOPMAssertionCreateWithProperties(wants, &assertion) != kIOReturnSuccess);
    CHECK_IS(held(getpid(), NULL), 0);
    CFRelease(wants);
}

static CFIndex sources(void)
{
    CFTypeRef info = IOPSCopyPowerSourcesInfo();
    CFArrayRef list = info != NULL ? IOPSCopyPowerSourcesList(info) : NULL;
    const CFIndex count = list != NULL ? CFArrayGetCount(list) : -1;

    if (list != NULL)
        CFRelease(list);
    if (info != NULL)
        CFRelease(info);
    return count;
}

static CFDictionaryRef source_of(CFStringRef type, CFStringRef transport, int percent)
{
    const int full = 100;
    CFNumberRef now = CFNumberCreate(NULL, kCFNumberIntType, &percent);
    CFNumberRef most = CFNumberCreate(NULL, kCFNumberIntType, &full);
    const void *keys[] = {CFSTR(kIOPSNameKey),
                          CFSTR(kIOPSTypeKey),
                          CFSTR(kIOPSTransportTypeKey),
                          CFSTR(kIOPSPowerSourceStateKey),
                          CFSTR(kIOPSIsPresentKey),
                          CFSTR(kIOPSIsChargingKey),
                          CFSTR(kIOPSCurrentCapacityKey),
                          CFSTR(kIOPSMaxCapacityKey)};
    const void *values[] = {
        CFSTR("Test supply"), type,           transport, CFSTR(kIOPSACPowerValue),
        kCFBooleanTrue,       kCFBooleanTrue, now,       most};
    CFDictionaryRef details =
        CFDictionaryCreate(NULL, keys, values, sizeof(keys) / sizeof(keys[0]),
                           &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

    CFRelease(now);
    CFRelease(most);
    return details;
}

static CFDictionaryRef supply(int percent)
{
    return source_of(CFSTR(kIOPSUPSType), CFSTR(kIOPSUSBTransportType), percent);
}

// A program says that there is a supply for when the power fails.
static void power_source(void)
{
    IOPSPowerSourceID source = NULL;
    CFDictionaryRef details = supply(80);
    struct ran ran;

    CHECK_IS(sources(), 0);
    ran = RUN(PMSET, "-g", "batt");
    CHECK_IS(ran.status, 0);
    CHECK(says(ran, "AC Power"));
    free(ran.out);

    CHECK_IS(IOPSCreatePowerSource(&source), kIOReturnSuccess);
    CHECK(source != NULL);
    if (source == NULL)
        return;
    CHECK_IS(IOPSSetPowerSourceDetails(source, details), kIOReturnSuccess);
    CHECK(eventually(^bool {
      return sources() == 1;
    }));
    ran = RUN(PMSET, "-g", "batt");
    CHECK_IS(ran.status, 0);
    CHECK(says(ran, "Test supply") && says(ran, "80%"));
    free(ran.out);
    CFRelease(details);
    details = supply(55);
    CHECK_IS(IOPSSetPowerSourceDetails(source, details), kIOReturnSuccess);
    CHECK(eventually(^bool {
      struct ran now = RUN(PMSET, "-g", "batt");
      const bool there = strstr(now.out, "55%") != NULL;
      free(now.out);
      return there;
    }));
    CFRelease(details);
    CHECK_IS(IOPSReleasePowerSource(source), kIOReturnSuccess);
    CHECK(eventually(^bool {
      return sources() == 0;
    }));
}

static void caffeinate(void)
{
    const CFStringRef type = kIOPMAssertPreventUserIdleSystemSleep;
    struct ran ran;
    int from = -1;
    pid_t child;

    child = start((const char *const[]){CAFFEINATE, "-i", NULL}, &from);
    CHECK(child > 0);
    CHECK(eventually(^bool {
      return held(child, NULL) == 1 && level(type) == 1;
    }));
    ran = RUN(PMSET, "-g", "assertions");
    CHECK_IS(ran.status, 0);
    CHECK(says(ran, "(caffeinate)"));
    CHECK(says(ran, "PreventUserIdleSystemSleep"));
    free(ran.out);
    kill(child, SIGKILL); // it cannot release anything: powerd has to see its end
    free(finish(child, from).out);
    CHECK(eventually(^bool {
      return held(child, NULL) == 0 && level(type) == 0;
    }));

    // It keeps the system awake for a program, and ends as the program does.
    ran = RUN(CAFFEINATE, "-i", SELF, "ends");
    CHECK_IS(ran.status, OWN_STATUS);
    CHECK(says(ran, "awake"));
    free(ran.out);
    ran = RUN(CAFFEINATE, "-t", "1");
    CHECK_IS(ran.status, 0);
    free(ran.out);
    CHECK(eventually(^bool {
      return level(type) == 0;
    }));
}

static void pmset(void)
{
    struct ran ran = RUN(PMSET, "-g");

    // It answers, but has nothing to print: the settings in use are in the store of configd, which
    // this volume does not have.
    CHECK_IS(ran.status, 0);
    free(ran.out);
    ran = RUN(PMSET, "-g", "custom");
    CHECK_IS(ran.status, 0);
    CHECK(says(ran, "AC Power:"));
    free(ran.out);
    ran = RUN(PMSET, "-g", "cap");
    CHECK_IS(ran.status, 0);
    CHECK(says(ran, "Capabilities for AC Power:"));
    free(ran.out);
    ran = RUN(PMSET, "no-such-setting", "1");
    CHECK(ran.status != 0);
    free(ran.out);

    // A new value is kept in a file. That powerd hears of it needs notifyd.
    ran = RUN("/sbin/mount_tmpfs", "/Library/Preferences");
    CHECK_IS(ran.status, 0);
    free(ran.out);
    ran = RUN(PMSET, "-a", "sleep", "42");
    CHECK_IS(ran.status, 0);
    free(ran.out);
    ran = RUN(PMSET, "-g", "custom");
    CHECK(says(ran, " 42\n"));
    free(ran.out);
}

// A process that is gone leaves nothing in powerd.
static void leaves(void)
{
    struct ran ran = RUN(SELF, "leaves");

    CHECK_IS(ran.status, 0);
    if (ran.status != 0)
        printf("%s", ran.out);
    free(ran.out);
    CHECK(eventually(^bool {
      return sources() == 0 && level(kIOPMAssertPreventUserIdleSystemSleep) == 0;
    }));
}

static pid_t powerd(void)
{
    pid_t all[1024];
    const int bytes = proc_listallpids(all, sizeof(all));
    char name[64];

    for (int i = 0; i < bytes; i++) {
        if (proc_name(all[i], name, sizeof(name)) > 0 && strcmp(name, "powerd") == 0)
            return all[i];
    }
    return -1;
}

// launchd starts powerd again, and everything works as before.
static void restart(void)
{
    const pid_t before = powerd();

    CHECK(before > 0);
    if (before <= 0)
        return;
    CHECK_IS(kill(before, SIGKILL), 0);
    for (int tries = 0; tries < 60 && (powerd() == before || powerd() < 0); tries++)
        sleep(1);
    CHECK(powerd() > 0 && powerd() != before);
    CHECK(eventually(^bool {
      return level(kIOPMAssertPreventUserIdleSystemSleep) == 0;
    }));
    assertions();
}

static CFMutableDictionaryRef dictionary(void)
{
    return CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                     &kCFTypeDictionaryValueCallBacks);
}

// What the library sends to note what became of assertions, with these things in the list.
static void send_activity(xpc_connection_t connection, const char *kind, xpc_object_t activity)
{
    xpc_object_t message = xpc_dictionary_create(NULL, NULL, 0);

    xpc_dictionary_set_uint64(message, kind, 1);
    xpc_dictionary_set_value(message, "assertionActivityLog", activity);
    xpc_connection_send_message(connection, message);
    xpc_release(message);
    xpc_release(activity);
}

// Values of another type than powerd takes them for: refused or ignored, and powerd goes on.
static void other_types(void)
{
    const pid_t before = powerd();
    const int seven = 7;
    CFNumberRef number = CFNumberCreate(NULL, kCFNumberIntType, &seven);
    CFMutableDictionaryRef wants = dictionary();
    CFMutableDictionaryRef details = dictionary();
    IOPMAssertionID assertion = kIOPMNullAssertionID;
    IOPSPowerSourceID source = NULL;
    xpc_connection_t connection =
        xpc_connection_create_mach_service("com.apple.iokit.powerdxpc", NULL, 0);
    xpc_object_t list;
    xpc_object_t one;

    CHECK(before > 0);
    CFDictionarySetValue(wants, kIOPMAssertionTypeKey, kIOPMAssertPreventUserIdleSystemSleep);
    CFDictionarySetValue(wants, kIOPMAssertionNameKey, CFSTR("other types"));
    CFDictionarySetValue(wants, kIOPMAssertionHumanReadableReasonKey, number);
    CHECK_IS(IOPMAssertionCreateWithProperties(wants, &assertion), kIOReturnBadArgument);
    CFDictionaryRemoveValue(wants, kIOPMAssertionHumanReadableReasonKey);
    CFDictionarySetValue(wants, kIOPMAssertionTimeoutKey, CFSTR("soon"));
    CHECK_IS(IOPMAssertionCreateWithProperties(wants, &assertion), kIOReturnBadArgument);
    CFDictionaryRemoveValue(wants, kIOPMAssertionTimeoutKey);
    CHECK_IS(IOPMAssertionCreateWithProperties(wants, &assertion), kIOReturnSuccess);
    CHECK_IS(IOPMAssertionSetProperty(assertion, kIOPMAssertionNameKey, number),
             kIOReturnBadArgument);
    CHECK_IS(IOPMAssertionRelease(assertion), kIOReturnSuccess);

    CHECK_IS(IOPSCreatePowerSource(&source), kIOReturnSuccess);
    CFDictionarySetValue(details, CFSTR(kIOPSNameKey), CFSTR("Test supply"));
    CFDictionarySetValue(details, CFSTR(kIOPSTypeKey), CFSTR(kIOPSUPSType));
    CFDictionarySetValue(details, CFSTR(kIOPSPowerSourceStateKey), number);
    CHECK_IS(IOPSSetPowerSourceDetails(source, details), kIOReturnBadArgument);
    CHECK_IS(IOPSReleasePowerSource(source), kIOReturnSuccess);

    xpc_connection_set_event_handler(connection, ^(xpc_object_t event) {
      (void)event;
    });
    xpc_connection_resume(connection);
    send_activity(connection, "unused", xpc_string_create("no list"));
    list = xpc_array_create(NULL, 0);
    one = xpc_uint64_create(7);
    xpc_array_append_value(list, one);
    xpc_release(one);
    send_activity(connection, "unused", list);
    list = xpc_array_create(NULL, 0);
    one = xpc_dictionary_create(NULL, NULL, 0);
    xpc_dictionary_set_uint64(one, "Action", 7);
    xpc_array_append_value(list, one);
    xpc_release(one);
    send_activity(connection, "assertionRelease", list);

    // powerd takes messages in turn: an answer to a later question says that it read these.
    sleep(2);
    CHECK(level(kIOPMAssertPreventUserIdleSystemSleep) >= 0);
    CHECK_IS(powerd(), before);
    xpc_connection_cancel(connection);
    xpc_release(connection);
    CFRelease(wants);
    CFRelease(details);
    CFRelease(number);
}

// What powers the machine comes from root, and any program may tell of an accessory (ADR-1289).
static void sources_of_a_user(void)
{
    IOPSPowerSourceID source = NULL;
    CFDictionaryRef accessory =
        source_of(CFSTR(kIOPSAccessoryType), CFSTR(kIOPSUSBTransportType), 40);
    CFDictionaryRef inside = source_of(CFSTR(kIOPSAccessoryType), CFSTR(kIOPSInternalType), 40);
    CFDictionaryRef battery =
        source_of(CFSTR(kIOPSInternalBatteryType), CFSTR(kIOPSInternalType), 40);
    CFDictionaryRef ups = supply(40);

    CHECK_IS(IOPSCreatePowerSource(&source), kIOReturnSuccess);
    if (source != NULL) {
        CHECK_IS(IOPSSetPowerSourceDetails(source, ups), kIOReturnNotPrivileged);
        CHECK_IS(IOPSSetPowerSourceDetails(source, battery), kIOReturnNotPrivileged);
        CHECK_IS(IOPSSetPowerSourceDetails(source, inside), kIOReturnNotPrivileged);
        CHECK_IS(IOPSSetPowerSourceDetails(source, accessory), kIOReturnSuccess);
        // An accessory does not become something else.
        CHECK_IS(IOPSSetPowerSourceDetails(source, ups), kIOReturnNotPrivileged);
        CHECK_IS(sources(), 0);
        CHECK_IS(IOPSReleasePowerSource(source), kIOReturnSuccess);
    }
    CFRelease(accessory);
    CFRelease(inside);
    CFRelease(battery);
    CFRelease(ups);
}

static mach_port_t server(void)
{
    mach_port_t port = MACH_PORT_NULL;

    CHECK_IS(bootstrap_look_up(bootstrap_port, kIOPMServerBootstrapName, &port), KERN_SUCCESS);
    return port;
}

// A connection for sleep notifications is released by the process that created it.
static void connection(void)
{
    char name[1024] = "test", number[16];
    const mach_port_t powerd = server();
    IOPMConnection of_library = NULL;
    uint32_t mine = 0;
    int answer = -1;
    struct ran ran;

    CHECK_IS(
        io_pm_connection_create(powerd, name, kIOPMSystemPowerStateCapabilityCPU, &mine, &answer),
        KERN_SUCCESS);
    CHECK_IS(answer, kIOReturnSuccess);
    snprintf(number, sizeof(number), "%u", mine);
    ran = RUN(SELF, "releases", number);
    CHECK_IS(ran.status, 0);
    if (ran.status != 0)
        printf("%s", ran.out);
    free(ran.out);
    // It is still there for its owner, and then it is gone.
    CHECK_IS(io_pm_connection_release(powerd, mine, &answer), KERN_SUCCESS);
    CHECK_IS(answer, kIOReturnSuccess);
    CHECK_IS(io_pm_connection_release(powerd, mine, &answer), KERN_SUCCESS);
    CHECK_IS(answer, kIOReturnNotFound);
    mach_port_deallocate(mach_task_self(), powerd);

    // The library's own calls.
    CHECK_IS(IOPMConnectionCreate(CFSTR("test"), kIOPMSystemPowerStateCapabilityCPU, &of_library),
             kIOReturnSuccess);
    if (of_library != NULL)
        CHECK_IS(IOPMConnectionRelease(of_library), kIOReturnSuccess);
}

static int releases(const char *number)
{
    int answer = -1;

    CHECK_IS(io_pm_connection_release(server(), (uint32_t)strtoul(number, NULL, 10), &answer),
             KERN_SUCCESS);
    CHECK_IS(answer, kIOReturnNotPermitted);
    return failures;
}

static int user(void)
{
    IOPMAssertionID assertion = kIOPMNullAssertionID;
    CFMutableDictionaryRef settings = IOPMCopyPMPreferences();
    CFDateRef soon = CFDateCreate(NULL, CFAbsoluteTimeGetCurrent() + 3600);
    struct ran ran;

    if (setgid(ORDINARY_USER) != 0 || setuid(ORDINARY_USER) != 0 || getuid() != ORDINARY_USER)
        return 99;
    // Everybody may keep the system awake.
    CHECK_IS(IOPMAssertionCreateWithName(kIOPMAssertPreventUserIdleSystemSleep,
                                         kIOPMAssertionLevelOn, CFSTR("a user's"), &assertion),
             kIOReturnSuccess);
    CHECK_IS(IOPMAssertionRelease(assertion), kIOReturnSuccess);
    sources_of_a_user();
    // Settings and times to wake are root's.
    CHECK(settings != NULL);
    CHECK_IS(IOPMSetPMPreferences(settings), kIOReturnNotPrivileged);
    CHECK_IS(IOPMSchedulePowerEvent(soon, CFSTR("test"), CFSTR(kIOPMAutoWake)),
             kIOReturnNotPrivileged);
    ran = RUN(PMSET, "-a", "sleep", "17");
    CHECK(says(ran, "must be run as root"));
    free(ran.out);
    printf("power: user: %d checks, %d failed\n", checks, failures);
    return failures;
}

int main(int argc, char **argv)
{
    struct ran ran;

    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc == 2 && strcmp(argv[1], "ends") == 0) {
        printf("%s\n", level(kIOPMAssertPreventUserIdleSystemSleep) == 1 ? "awake" : "asleep");
        return OWN_STATUS;
    }
    if (argc == 2 && strcmp(argv[1], "user") == 0)
        return user();
    if (argc == 3 && strcmp(argv[1], "releases") == 0)
        return releases(argv[2]);
    if (argc == 2 && strcmp(argv[1], "leaves") == 0) {
        IOPMAssertionID assertion;
        IOPSPowerSourceID source;

        CHECK_IS(IOPMAssertionCreateWithName(kIOPMAssertPreventUserIdleSystemSleep,
                                             kIOPMAssertionLevelOn, CFSTR("left"), &assertion),
                 kIOReturnSuccess);
        CHECK_IS(IOPSCreatePowerSource(&source), kIOReturnSuccess);
        CHECK_IS(IOPSSetPowerSourceDetails(source, supply(5)), kIOReturnSuccess);
        CHECK(eventually(^bool {
          return sources() == 1 && level(kIOPMAssertPreventUserIdleSystemSleep) == 1;
        }));
        _exit(failures);
    }

    // The first question starts powerd, if launchd has not.
    CHECK(eventually(^bool {
      return level(kIOPMAssertPreventUserIdleSystemSleep) >= 0;
    }));
#define PART(part)                                                                                 \
    do {                                                                                           \
        part();                                                                                    \
        printf("power: " #part ", %d checks so far\n", checks);                                    \
    } while (0)
    PART(assertions);
    PART(timeout);
    PART(refusals);
    PART(other_types);
    PART(power_source);
    PART(caffeinate);
    PART(pmset);
    PART(leaves);
    PART(connection);
    ran = RUN(SELF, "user");
    CHECK_IS(ran.status, 0);
    printf("%s", ran.out);
    free(ran.out);
    PART(restart);
    printf("power: %d checks, %d failed\n", checks, failures);
    printf("power: done\n");
    return 0;
}
