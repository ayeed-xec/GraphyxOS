// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Power, as far as it goes without powerd, notifyd and configd, which this volume does not have
// (Docs/spec/IOKit.md, step 3): the root domain of the kernel answers, and a question to a service
// that is not there gets Apple's answer for that case, never a wait.

#include "test.h"

#include <IOKit/IOMessage.h>
#include <IOKit/ps/IOPowerSources.h>
#include <IOKit/ps/IOPowerSourcesPrivate.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <IOKit/pwr_mgt/IOPMLibPrivate.h>
#include <stdio.h>

static io_registry_entry_t root_domain(void)
{
    return IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOPMrootDomain"));
}

static void aggressiveness(void)
{
    const io_connect_t power = IOPMFindPowerManagement(kIOMainPortDefault);
    __block unsigned long now = 0;

    CHECK(power != IO_OBJECT_NULL);
    CHECK_IS(IOPMSetAggressiveness(power, kPMMinutesToSpinDown, 7), kIOReturnSuccess);
    // The root domain takes the new value on a thread of its own.
    CHECK(eventually(^bool {
      return IOPMGetAggressiveness(power, kPMMinutesToSpinDown, &now) == kIOReturnSuccess &&
             now == 7;
    }));
    CHECK_IS(IOPMSetAggressiveness(power, kPMMinutesToSpinDown, 0), kIOReturnSuccess);
    CHECK_IS(IOServiceClose(power), KERN_SUCCESS);
    CHECK_IS(IOPMGetAggressiveness(IO_OBJECT_NULL, kPMMinutesToSpinDown, &now), kIOReturnError);
}

static void sources(void)
{
    CFTypeRef info = IOPSCopyPowerSourcesInfo();
    CFArrayRef list = info != NULL ? IOPSCopyPowerSourcesList(info) : NULL;
    CFArrayRef batteries = (CFArrayRef)&checks;
    bool battery = true, ups = true;

    CHECK(info != NULL);
    CHECK(list != NULL && CFArrayGetCount(list) == 0);
    CHECK(CFEqual(IOPSGetProvidingPowerSourceType(info), CFSTR(kIOPMACPowerKey)));
    CHECK(IOPSGetActiveBattery(info) == NULL);
    CHECK(IOPSGetActiveUPS(info) == NULL);
    CHECK(IOPSPowerSourceSupported(info, CFSTR(kIOPMACPowerKey)) == kCFBooleanTrue);
    CHECK(IOPSPowerSourceSupported(info, CFSTR(kIOPMUPSPowerKey)) == kCFBooleanFalse);
    CHECK(IOPSCopyPowerSourcesList(CFSTR("no list")) == NULL);
    CHECK(IOPSGetTimeRemainingEstimate() == kIOPSTimeRemainingUnlimited);
    CHECK(IOPSDrawingUnlimitedPower());
    CHECK_IS(IOPSGetSupportedPowerSources(NULL, &battery, &ups), kIOReturnError);
    CHECK_IS(IOPSGetBatteryWarningLevel(), kIOPSLowBatteryWarningNone);
    CHECK(IOPSCopyExternalPowerAdapterDetails() == NULL);
    CHECK_IS(IOPMCopyBatteryInfo(kIOMainPortDefault, &batteries), kIOReturnUnsupported);
    CHECK(batteries == NULL);
    if (list != NULL)
        CFRelease(list);
    if (info != NULL)
        CFRelease(info);
}

static void assertions(void)
{
    IOPMAssertionID assertion = kIOPMNullAssertionID;
    CFDictionaryRef by_process = NULL;
    IOPSPowerSourceID source = NULL;

    CHECK_IS(IOPMAssertionCreateWithName(kIOPMAssertPreventUserIdleSystemSleep,
                                         kIOPMAssertionLevelOn, CFSTR("test"), &assertion),
             kIOReturnInternalError);
    CHECK_IS(assertion, kIOPMNullAssertionID);
    CHECK_IS(IOPMAssertionCreateWithName(NULL, kIOPMAssertionLevelOn, CFSTR("test"), &assertion),
             kIOReturnBadArgument);
    CHECK(IOPMCopyAssertionsByProcess(&by_process) != kIOReturnSuccess);
    CHECK(by_process == NULL);
    CHECK_IS(IOPSCreatePowerSource(&source), kIOReturnNotOpen);
    CHECK(source == NULL);
}

static void settings(void)
{
    CFMutableDictionaryRef preferences = IOPMCopyPMPreferences();
    CFDictionaryRef outside = NULL;
    uint32_t level = 0;

    CHECK(preferences != NULL);
    if (preferences != NULL)
        outside = CFDictionaryGetValue(preferences, CFSTR(kIOPMACPowerKey));
    CHECK(outside != NULL && CFDictionaryContainsKey(outside, CFSTR(kIOPMSystemSleepKey)));
    // A machine with neither keeps no settings for them.
    CHECK(preferences != NULL &&
          !CFDictionaryContainsKey(preferences, CFSTR(kIOPMBatteryPowerKey)) &&
          !CFDictionaryContainsKey(preferences, CFSTR(kIOPMUPSPowerKey)));
    CHECK(IOPMCopyScheduledPowerEvents() == NULL);
    CHECK_IS(IOPMGetThermalWarningLevel(&level), kIOReturnError);
    CHECK_IS(IOGetSystemLoadAdvisory(), kIOSystemLoadAdvisoryLevelOK);
    if (preferences != NULL)
        CFRelease(preferences);
}

void power(void)
{
    const io_registry_entry_t root = root_domain();

    CHECK(root != IO_OBJECT_NULL);
    CHECK(IOPMSleepEnabled());
    IOObjectRelease(root);
    aggressiveness();
    printf("iokit: power, aggressiveness, %d checks so far\n", checks);
    sources();
    printf("iokit: power, sources, %d checks so far\n", checks);
    assertions();
    printf("iokit: power, assertions, %d checks so far\n", checks);
    settings();
}

static unsigned asked; // how often the kernel said that it will sleep
static intptr_t reply;

static void told(void *context, io_service_t service, uint32_t type, void *argument)
{
    (void)service;
    CHECK(context == &asked);
    if (type == kIOMessageSystemWillSleep) {
        asked++;
        reply = (intptr_t)argument;
    }
}

// The last check of all: the kernel tells this program that the machine will sleep and waits for
// its answer, which never comes, because no platform driver can wake the machine again.
void sleep_notice(void)
{
    IONotificationPortRef port = NULL;
    io_object_t notifier = IO_OBJECT_NULL;
    const io_registry_entry_t root = root_domain();
    const io_connect_t power = IORegisterForSystemPower(&asked, &port, told, &notifier);

    CHECK(power != IO_OBJECT_NULL && port != NULL && notifier != IO_OBJECT_NULL);
    if (power == IO_OBJECT_NULL || port == NULL)
        return;
    CFRunLoopAddSource(CFRunLoopGetCurrent(), IONotificationPortGetRunLoopSource(port),
                       kCFRunLoopDefaultMode);
    // While the system starts there is no sleep. loginwindow ends that on macOS.
    CHECK_IS(IOPMSleepSystem(power), kIOReturnNotPermitted);
    CHECK_IS(IORegistryEntrySetCFProperty(root, CFSTR("System Boot Complete"), kCFBooleanTrue),
             KERN_SUCCESS);
    CHECK(eventually(^bool {
      return IOPMSleepSystem(power) == kIOReturnSuccess;
    }));
    CHECK(eventually(^bool {
      return asked > 0;
    }));
    CHECK_IS(asked, 1);
    CHECK(reply != 0);
    IOObjectRelease(root);
}
