/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * en0: name the Ethernet interface en0 through the IONetworkStack user client (ADR-381).
 * The user client's open and its set-properties command both require the entitlement
 * com.apple.networking.ionetworkstack.user-client, which forge signs into this program
 * from en0.plist; a program without it is refused with kIOReturnNotPrivileged.
 *
 * The IOConnect calls are the mig client the manifest generates from xnu's
 * Kernel/xnu/osfmk/device/device.defs; this file carries no message layout of its own.
 */

#include <device/device_types.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <mach/ndr.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/sockio.h>
#include <unistd.h>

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

static int interface_named(const char *name)
{
    struct ifreq list[16];
    struct ifconf ifc;
    struct ifreq *entry;
    int fd;
    int found = 0;

    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return -1;
    }
    memset(&ifc, 0, sizeof(ifc));
    ifc.ifc_len = (int)sizeof(list);
    ifc.ifc_req = list;
    memset(list, 0, sizeof(list));
    if (ioctl(fd, SIOCGIFCONF, &ifc) < 0) {
        close(fd);
        return -1;
    }
    for (entry = list; (char *)entry < (char *)list + ifc.ifc_len;
         entry = (struct ifreq *)((char *)entry + _SIZEOF_ADDR_IFREQ(*entry))) {
        if (strncmp(entry->ifr_name, name, sizeof(entry->ifr_name)) == 0) {
            found = 1;
            break;
        }
    }
    close(fd);
    return found;
}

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
        return finish("en0");
    }

    kr = io_service_get_matching_service_ool(
        io_main, kMatching, (mach_msg_type_number_t)sizeof(kMatching), &result, &service);
    CHECK(kr == KERN_SUCCESS);
    CHECK(result == KERN_SUCCESS);
    CHECK(service != MACH_PORT_NULL);
    if (kr != KERN_SUCCESS || result != KERN_SUCCESS) {
        return finish("en0");
    }

    kr = io_service_open_extended(service, mach_task_self(), 0, NDR_record, NULL, 0, &result,
                                  &connection);
    CHECK(kr == KERN_SUCCESS);
    CHECK(result == KERN_SUCCESS);
    CHECK(connection != MACH_PORT_NULL);
    if (kr != KERN_SUCCESS || result != KERN_SUCCESS) {
        return finish("en0");
    }

    kr = io_connect_set_properties(connection, kCommand, (mach_msg_type_number_t)sizeof(kCommand),
                                   &result);
    CHECK(kr == KERN_SUCCESS);
    CHECK(result == KERN_SUCCESS);

    CHECK(interface_named("en0") == 1);

    return finish("en0");
}
