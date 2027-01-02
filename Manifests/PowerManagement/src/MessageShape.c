/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "MessageShape.h"

#include <IOKit/IOKitLib.h>
#include <IOKit/ps/IOPSKeys.h>
#include <IOKit/ps/IOPSKeysPrivate.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <IOKit/pwr_mgt/IOPMKeys.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <IOKit/pwr_mgt/IOPMLibPrivate.h>
#include <stddef.h>

#include "CommonLib.h"

typedef CFTypeID (*type_of)(void);

static bool has_type(CFTypeRef value, type_of type)
{
    return value != NULL && CFGetTypeID(value) == type();
}

/* True if each of the keys is absent or has a value of that type. */
static bool all_have(CFDictionaryRef dictionary, type_of type, const CFStringRef *keys,
                     size_t count)
{
    for (size_t i = 0; i < count; i++) {
        CFTypeRef value = CFDictionaryGetValue(dictionary, keys[i]);

        if (value != NULL && !has_type(value, type))
            return false;
    }
    return true;
}
#define ALL_HAVE(dictionary, type, ...)                                                            \
    all_have(dictionary, type, (const CFStringRef[]){__VA_ARGS__},                                 \
             sizeof((const CFStringRef[]){__VA_ARGS__}) / sizeof(CFStringRef))

bool is_assertion(CFTypeRef properties)
{
    CFDictionaryRef all = properties;

    return has_type(properties, CFDictionaryGetTypeID) &&
           ALL_HAVE(all, CFStringGetTypeID, kIOPMAssertionTypeKey, kIOPMAssertionNameKey,
                    kIOPMAssertionDetailsKey, kIOPMAssertionHumanReadableReasonKey,
                    kIOPMAssertionLocalizationBundlePathKey, kIOPMAssertionFrameworkIDKey,
                    kIOPMAssertionPlugInIDKey, kIOPMAssertionTimeoutActionKey,
                    kIOPMAssertionProcessNameKey, kIOPMAssertionOnBehalfOfPIDReason,
                    kIOPMAssertionOnBehalfOfBundleID, kIOPMAssertionActivityAction) &&
           ALL_HAVE(all, CFNumberGetTypeID, kIOPMAssertionLevelKey, kIOPMAssertionTimeoutKey,
                    kIOPMAssertionRetainCountKey, kIOPMAssertionOnBehalfOfPID,
                    kIOPMAssertionGlobalUniqueIDKey, kIOPMAsyncClientAssertionIdKey,
                    kIOPMAssertionCategoryKey) &&
           ALL_HAVE(all, CFBooleanGetTypeID, kIOPMAssertionAppliesToLimitedPowerKey,
                    kIOPMAssertionAppliesOnLidClose, kIOPMAssertionExitSilentRunning,
                    kIOPMAssertionAllowsDeviceRestart, kIOPMAssertionIsCoalescedKey) &&
           ALL_HAVE(all, CFDateGetTypeID, kIOPMAssertionCreateDateKey, kIOPMAssertionActivityTime,
                    kIOPMAssertionTimedOutDateKey, kIOPMAssertionReleaseDateKey) &&
           ALL_HAVE(all, CFArrayGetTypeID, kIOPMAssertionResourcesUsed,
                    kIOPMAssertionCreatorBacktrace);
}

bool is_list_of_assertions(CFTypeRef list)
{
    if (!has_type(list, CFArrayGetTypeID))
        return false;
    for (CFIndex i = 0; i < CFArrayGetCount(list); i++) {
        if (!is_assertion(CFArrayGetValueAtIndex(list, i)))
            return false;
    }
    return true;
}

bool is_power_source(CFTypeRef details)
{
    CFDictionaryRef all = details;

    return has_type(details, CFDictionaryGetTypeID) &&
           ALL_HAVE(all, CFStringGetTypeID, CFSTR(kIOPSNameKey), CFSTR(kIOPSTypeKey),
                    CFSTR(kIOPSTransportTypeKey), CFSTR(kIOPSPowerSourceStateKey)) &&
           ALL_HAVE(all, CFNumberGetTypeID, CFSTR(kIOPSCurrentCapacityKey),
                    CFSTR(kIOPSMaxCapacityKey), CFSTR(kIOPSTimeToEmptyKey),
                    CFSTR(kIOPSTimeToFullChargeKey), CFSTR(kIOPSPowerSourceIDKey)) &&
           ALL_HAVE(all, CFBooleanGetTypeID, CFSTR(kIOPSIsPresentKey), CFSTR(kIOPSIsChargingKey)) &&
           ALL_HAVE(all, CFDictionaryGetTypeID, CFSTR(kIOPSDebugInformationKey));
}

bool is_accessory(CFDictionaryRef details)
{
    CFTypeRef type = CFDictionaryGetValue(details, CFSTR(kIOPSTypeKey));
    CFTypeRef transport = CFDictionaryGetValue(details, CFSTR(kIOPSTransportTypeKey));

    return type != NULL && CFEqual(type, CFSTR(kIOPSAccessoryType)) &&
           (transport == NULL || !CFEqual(transport, CFSTR(kIOPSInternalType)));
}

bool is_power_event(CFTypeRef event)
{
    CFDictionaryRef all = event;

    return has_type(event, CFDictionaryGetTypeID) &&
           ALL_HAVE(all, CFStringGetTypeID, CFSTR(kIOPMPowerEventTypeKey),
                    CFSTR(kIOPMPowerEventAppNameKey)) &&
           ALL_HAVE(all, CFDateGetTypeID, CFSTR(kIOPMPowerEventTimeKey)) &&
           ALL_HAVE(all, CFNumberGetTypeID, CFSTR(kIOPMPowerEventLeewayKey)) &&
           ALL_HAVE(all, CFBooleanGetTypeID, CFSTR(kIOPMPowerEventUserVisible));
}

uint64_t whole_seconds(CFTimeInterval seconds)
{
    if (!(seconds > 0))
        return 0;
    return seconds < INT32_MAX ? (uint64_t)seconds : INT32_MAX;
}
