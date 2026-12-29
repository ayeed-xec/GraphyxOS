/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * en0-denied: a program signed with no entitlements. Both the user client's
 * initWithTask and IONetworkStack::setProperties require the IONetworkStack
 * user-client entitlement (IONetworkStack.cpp:1106 and :963); a program without
 * it must be refused with kIOReturnNotPrivileged, and this test accepts the
 * refusal at either point. Together with en0 (which carries the entitlement)
 * this shows the check reads the caller's own signature.
 *
 * The IOConnect calls are the mig client the manifest generates from xnu's
 * Kernel/xnu/osfmk/device/device.defs; this file carries no message layout of its own.
 */

#include <IOKit/IOReturn.h>
#include <device/device_types.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <mach/ndr.h>
#include <stdint.h>

#include "check.h"
#include "device.h"

static char kMatching[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                          "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                          "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                          "<plist version=\"1.0\">\n"
                          "<dict><key>IOProviderClass</key><string>IONetworkStack</string></dict>\n"
                          "</plist>\n";

/* kIONetworkStackRegisterInterfaceAll = 2 (IONetworkStack.cpp). */
static char kCommand[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                         "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                         "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                         "<plist version=\"1.0\">\n"
                         "<dict><key>IONetworkStackUserCommand</key><integer>2</integer></dict>\n"
                         "</plist>\n";

int main(void)
{
    mach_port_t io_main = MACH_PORT_NULL;
    mach_port_t service = MACH_PORT_NULL;
    mach_port_t connection = MACH_PORT_NULL;
    kern_return_t result = KERN_FAILURE;
    kern_return_t kr;

    kr = host_get_io_main(mach_host_self(), &io_main);
    CHECK(kr == KERN_SUCCESS);
    CHECK(io_main != MACH_PORT_NULL);
    if (kr != KERN_SUCCESS) {
        return finish("en0-denied");
    }

    kr = io_service_get_matching_service_ool(
        io_main, kMatching, (mach_msg_type_number_t)sizeof(kMatching), &result, &service);
    CHECK(kr == KERN_SUCCESS);
    CHECK(result == KERN_SUCCESS);
    CHECK(service != MACH_PORT_NULL);
    if (kr != KERN_SUCCESS || result != KERN_SUCCESS) {
        return finish("en0-denied");
    }

    kr = io_service_open_extended(service, mach_task_self(), 0, NDR_record, NULL, 0, &result,
                                  &connection);
    CHECK(kr == KERN_SUCCESS);
    if (result != KERN_SUCCESS) {
        /* initWithTask refused the connection for lack of the entitlement. */
        CHECK(result == kIOReturnNotPrivileged);
    }
    else {
        /* The open passed; the register-all command must still be refused. */
        CHECK(connection != MACH_PORT_NULL);
        kr = io_connect_set_properties(connection, kCommand,
                                       (mach_msg_type_number_t)sizeof(kCommand), &result);
        CHECK(kr == KERN_SUCCESS);
        CHECK(result == kIOReturnNotPrivileged);
    }

    return finish("en0-denied");
}
