// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A program that finds its way through the registry, as one that lists the network interfaces
// does. It is compiled against the staged headers and linked with the framework; the boot tests
// run programs like it.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOBSD.h>
#include <IOKit/IOCFSerialize.h>
#include <IOKit/IOCFUnserialize.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOKitLibPrivate.h>
#include <IOKit/IOMessage.h>
#include <IOKit/network/IOEthernetController.h>
#include <IOKit/network/IOEthernetInterface.h>
#include <IOKit/network/IONetworkController.h>
#include <IOKit/network/IONetworkInterface.h>
#include <IOKit/network/IONetworkMedium.h>
#include <IOKit/network/IONetworkStack.h>
#include <IOKit/serial/IOSerialKeys.h>
#include <IOKit/serial/ioss.h>
#include <IOKit/storage/IOBlockStorageDriver.h>
#include <IOKit/storage/IOMedia.h>
#include <IOKit/storage/IOStorageDeviceCharacteristics.h>
#include <IOKit/storage/IOStorageProtocolCharacteristics.h>
#include <IOKit/usb/IOUSBLib.h>
#include <IOKit/usb/USB.h>

static void changed(void *refcon, io_service_t service, uint32_t type, void *argument)
{
    (void)refcon;
    (void)service;
    (void)argument;
    if (type == kIOMessageServiceIsTerminated)
        CFRunLoopStop(CFRunLoopGetCurrent());
}

static void arrived(void *refcon, io_iterator_t iterator)
{
    IONotificationPortRef port = refcon;
    io_service_t service;
    while ((service = IOIteratorNext(iterator))) {
        io_name_t name, location;
        io_string_t path;
        uint32_t busy;
        uint64_t state, nanoseconds, id;
        io_object_t interest;
        io_iterator_t parents;
        IORegistryEntryGetName(service, name);
        IORegistryEntryGetLocationInPlane(service, kIOServicePlane, location);
        IORegistryEntryGetPath(service, kIOServicePlane, path);
        IOServiceGetBusyState(service, &busy);
        IOServiceGetBusyStateAndTime(service, &state, &busy, &nanoseconds);
        if (IORegistryEntryGetRegistryEntryID(service, &id) == KERN_SUCCESS)
            CFRelease(IORegistryEntryIDMatching(id));
        CFTypeRef address =
            IORegistryEntryCreateCFProperty(service, CFSTR(kIOMACAddress), kCFAllocatorDefault, 0);
        if (address)
            CFRelease(address);
        if (IORegistryEntryCreateIterator(service, kIOServicePlane, kIORegistryIterateParents,
                                          &parents) == KERN_SUCCESS) {
            IORegistryIteratorEnterEntry(parents);
            IORegistryIteratorExitEntry(parents);
            IOObjectRelease(parents);
        }
        if (IOServiceAddInterestNotification(port, service, kIOGeneralInterest, changed, NULL,
                                             &interest) == KERN_SUCCESS)
            IOObjectRelease(interest);
        IOObjectRelease(service);
    }
}

int main(void)
{
    IONotificationPortRef port = IONotificationPortCreate(kIOMainPortDefault);
    io_iterator_t iterator;
    CFRunLoopAddSource(CFRunLoopGetCurrent(), IONotificationPortGetRunLoopSource(port),
                       kCFRunLoopDefaultMode);
    if (IOServiceAddMatchingNotification(port, kIOFirstMatchNotification,
                                         IOServiceMatching(kIONetworkInterfaceClass), arrived, port,
                                         &iterator) != KERN_SUCCESS)
        return 1;
    arrived(port, iterator);

    io_registry_entry_t root = IORegistryGetRootEntry(kIOMainPortDefault);
    io_registry_entry_t options =
        IORegistryEntryFromPath(kIOMainPortDefault, kIODeviceTreePlane ":/options");
    io_connect_t connection;
    if (IOServiceOpen(options, mach_task_self(), 0, &connection) == KERN_SUCCESS) {
        IOConnectSetCFProperties(connection, kCFBooleanTrue);
        IOServiceClose(connection);
    }
    io_service_t disk = IOServiceGetMatchingService(
        kIOMainPortDefault, IOBSDNameMatching(kIOMainPortDefault, 0, "disk0"));
    IOObjectRelease(disk);
    IOObjectRelease(options);
    IOObjectRelease(root);
    IOObjectRelease(iterator);
    IONotificationPortDestroy(port);
    return 0;
}
