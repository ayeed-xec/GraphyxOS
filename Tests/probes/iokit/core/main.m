// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R560 to R565: the core of IOKit.framework at its edges: what it is called, what it answers to
// a wrong dictionary, plane or key, and how notifications begin and end. It reads the registry,
// opens one service that every program may open, and prints no property of this Mac.

#import <Foundation/Foundation.h>
#include <IOKit/IOKitLib.h>
#include <dlfcn.h>
#include <mach-o/loader.h>

#include "../../probe.h"

#define FUNCTIONS(USE)                                                                             \
    USE(IOServiceMatching)                                                                         \
    USE(IOServiceNameMatching)                                                                     \
    USE(IOServiceGetMatchingService)                                                               \
    USE(IOServiceGetMatchingServices)                                                              \
    USE(IOServiceAddMatchingNotification)                                                          \
    USE(IOServiceAddInterestNotification)                                                          \
    USE(IOServiceOpen)                                                                             \
    USE(IOServiceClose)                                                                            \
    USE(IOConnectCallScalarMethod)                                                                 \
    USE(IOConnectMapMemory64)                                                                      \
    USE(IOIteratorNext)                                                                            \
    USE(IOIteratorIsValid)                                                                         \
    USE(IOObjectRelease)                                                                           \
    USE(IOObjectConformsTo)                                                                        \
    USE(IOObjectCopySuperclassForClass)                                                            \
    USE(IONotificationPortCreate)                                                                  \
    USE(IONotificationPortDestroy)                                                                 \
    USE(IONotificationPortGetRunLoopSource)                                                        \
    USE(IONotificationPortSetDispatchQueue)                                                        \
    USE(IORegistryGetRootEntry)                                                                    \
    USE(IORegistryEntryFromPath)                                                                   \
    USE(IORegistryEntryGetPath)                                                                    \
    USE(IORegistryEntryInPlane)                                                                    \
    USE(IORegistryEntryGetProperty)                                                                \
    USE(IORegistryEntryGetParentEntry)                                                             \
    USE(IORegistryEntryCreateCFProperty)                                                           \
    USE(IORegistryEntrySetCFProperty)

#define DECLARE(name) static __typeof__(name) *p_##name;
FUNCTIONS(DECLARE)

static int load(void)
{
    if (!dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW | RTLD_GLOBAL))
        return 0;
#define LOAD(name)                                                                                 \
    if (!(p_##name = (__typeof__(name) *)dlsym(RTLD_DEFAULT, #name)))                              \
        return 0;
    FUNCTIONS(LOAD)
    return 1;
}

static void result(char const *check, kern_return_t code, unsigned object)
{
    probe_note(check, "result=0x%x object=%s", code, object ? "yes" : "no");
}

// R560
static void library(void)
{
    Dl_info where;
    must(dladdr((void *)p_IOServiceMatching, &where) != 0, "dladdr");
    struct mach_header_64 const *header = where.dli_fbase;
    struct load_command const *command = (void const *)(header + 1);
    for (uint32_t i = 0; i < header->ncmds; i++) {
        struct dylib_command const *dylib = (void const *)command;
        char const *kind = command->cmd == LC_ID_DYLIB            ? "id"
                           : command->cmd == LC_LOAD_DYLIB        ? "link"
                           : command->cmd == LC_LOAD_WEAK_DYLIB   ? "weak"
                           : command->cmd == LC_REEXPORT_DYLIB    ? "reexport"
                           : command->cmd == LC_LOAD_UPWARD_DYLIB ? "upward"
                                                                  : NULL;
        if (kind)
            probe_note("library", "%s=%s current=0x%x compatible=0x%x", kind,
                       (char const *)command + dylib->dylib.name.offset,
                       dylib->dylib.current_version, dylib->dylib.compatibility_version);
        command = (void const *)((char const *)command + command->cmdsize);
    }
    char const *names[] = {"IOServiceOpenAsFileDescriptor",
                           "IOCircularDataQueueCreateWithConnection",
                           "IOCFURLWriteDataAndPropertiesToResource",
                           "IOURLWriteDataAndPropertiesToResource",
                           "iokit_user_client_trap",
                           "IOServiceStateNotificationItemCreate",
                           "IORegistryDisposeEnumerator"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        probe_note("symbol", "name=%s found=%d", names[i], dlsym(RTLD_DEFAULT, names[i]) != NULL);
}

// R561
static void matching(void)
{
    io_iterator_t found = 0;
    result("match-null", p_IOServiceGetMatchingServices(0, NULL, &found), found);
    probe_note("match-null-one", "object=%d", p_IOServiceGetMatchingService(0, NULL) != 0);
    probe_note("matching-null-name", "dictionary=%d", p_IOServiceMatching(NULL) != NULL);
    NSDictionary *cases = @{
        @"empty" : @{},
        @"number-for-class" : @{@"IOProviderClass" : @5},
        @"unknown-class" : @{@"IOProviderClass" : @"NoSuchClass"},
        @"unknown-key" : @{@"IOProviderClass" : @"IOResources", @"NoSuchKey" : @1},
        @"text-for-properties" : @{@"IOProviderClass" : @"IOResources", @"IOPropertyMatch" : @"x"},
        @"id-zero" : @{@"IORegistryEntryID" : @0},
        @"id-text" : @{@"IORegistryEntryID" : @"1"},
    };
    for (NSString *name in [cases.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        found = 0;
        kern_return_t const code =
            p_IOServiceGetMatchingServices(0, CFBridgingRetain(cases[name]), &found);
        io_object_t const first = found ? p_IOIteratorNext(found) : 0;
        probe_note("match", "case=%s result=0x%x iterator=%d any=%d", name.UTF8String, code,
                   found != 0, first != 0);
    }
    CFStringRef const above = p_IOObjectCopySuperclassForClass(CFSTR("NoSuchClass"));
    probe_note("superclass-unknown", "string=%d", above != NULL);
}

static io_service_t resources(void)
{
    return p_IOServiceGetMatchingService(0, p_IOServiceMatching("IOResources"));
}

static int calls;
static void counted(void *context, io_iterator_t iterator)
{
    (void)context;
    calls++;
    while (p_IOIteratorNext(iterator))
        ;
}

static void told(void *context, io_service_t service, natural_t type, void *argument)
{
    (void)context;
    (void)service;
    (void)type;
    (void)argument;
}

// R562 and R565
static void notifications(void)
{
    static char const *const kinds[] = {kIOPublishNotification,    kIOFirstPublishNotification,
                                        kIOMatchedNotification,    kIOFirstMatchNotification,
                                        kIOTerminatedNotification, "IOServiceNoSuchKind"};
    IONotificationPortRef port = p_IONotificationPortCreate(0);
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        io_iterator_t found = 0;
        kern_return_t const code = p_IOServiceAddMatchingNotification(
            port, kinds[i], p_IOServiceMatching("IOResources"), counted, NULL, &found);
        int const callback = calls; // it is for the program to read the first ones
        int there = 0;
        while (found && p_IOIteratorNext(found))
            there++;
        probe_note("first", "kind=%s result=0x%x there=%d callbacks=%d valid=%d", kinds[i], code,
                   there, callback, found ? p_IOIteratorIsValid(found) : -1);
    }
    io_object_t interest = 0;
    result("interest-unknown",
           p_IOServiceAddInterestNotification(port, resources(), "NoSuchInterest", told, NULL,
                                              &interest),
           interest);
    interest = 0;
    result("interest-general",
           p_IOServiceAddInterestNotification(port, resources(), kIOGeneralInterest, told, NULL,
                                              &interest),
           interest);

    CFRunLoopSourceRef const source = p_IONotificationPortGetRunLoopSource(port);
    probe_note("source", "again-the-same=%d", source == p_IONotificationPortGetRunLoopSource(port));
    dispatch_queue_t queue = dispatch_queue_create("probe", NULL);
    p_IONotificationPortSetDispatchQueue(port, queue);
    probe_note("source-and-queue", "source-valid=%d", CFRunLoopSourceIsValid(source));
    p_IONotificationPortSetDispatchQueue(port, NULL);
    p_IONotificationPortDestroy(port);
    fflush(stdout);
    pid_t const child = fork();
    if (child == 0) {
        quiet_signals();
        IONotificationPortRef const mine = p_IONotificationPortCreate(0);
        dispatch_queue_t const serial = dispatch_queue_create("probe", NULL);
        p_IONotificationPortSetDispatchQueue(mine, serial);
        dispatch_sync(serial, ^{
          p_IONotificationPortDestroy(mine);
        });
        _exit(0);
    }
    int status = 0;
    must(waitpid(child, &status, 0) == child, "waitpid");
    probe_note("destroy-on-its-queue", "signal=%d", signal_of(status));
}

// R563
static void opening(void)
{
    io_connect_t connection = 0;
    result("open-root",
           p_IOServiceOpen(p_IORegistryGetRootEntry(0), mach_task_self(), 0, &connection),
           connection);
    connection = 0;
    result("open-none", p_IOServiceOpen(0, mach_task_self(), 0, &connection), connection);
    connection = 0;
    result("open-without-client", p_IOServiceOpen(resources(), mach_task_self(), 0, &connection),
           connection);
    connection = 0;
    io_service_t const surfaces =
        p_IOServiceGetMatchingService(0, p_IOServiceMatching("IOSurfaceRoot"));
    result("open-wrong-type", p_IOServiceOpen(surfaces, mach_task_self(), 0x7777, &connection),
           connection);
    connection = 0;
    result("open", p_IOServiceOpen(surfaces, mach_task_self(), 0, &connection), connection);
    if (!connection)
        return;
    uint64_t numbers[17] = {0};
    uint32_t none = 0;
    result("call-selector", p_IOConnectCallScalarMethod(connection, 0xffff, NULL, 0, NULL, &none),
           0);
    result("call-17-numbers",
           p_IOConnectCallScalarMethod(connection, 0xffff, numbers, 17, NULL, &none), 0);
    mach_vm_address_t address = 0;
    mach_vm_size_t size = 0;
    result("map-type",
           p_IOConnectMapMemory64(connection, 0xffffffff, mach_task_self(), &address, &size,
                                  kIOMapAnywhere),
           address != 0);
    result("close", p_IOServiceClose(connection), 0);
    result("call-after-close",
           p_IOConnectCallScalarMethod(connection, 0xffff, NULL, 0, NULL, &none), 0);
    result("close-again", p_IOServiceClose(connection), 0);
}

// R564
static void properties(void)
{
    io_registry_entry_t const entry = resources();
    io_struct_inband_t bytes;
    uint32_t size = sizeof(bytes);
    result("bytes-missing", p_IORegistryEntryGetProperty(entry, "NoSuchKey", bytes, &size), 0);
    size = 1;
    kern_return_t code = p_IORegistryEntryGetProperty(entry, "IOClass", bytes, &size);
    probe_note("bytes-small", "result=0x%x size=%u", code, size);
    size = sizeof(bytes);
    code = p_IORegistryEntryGetProperty(entry, "IOClass", bytes, &size);
    probe_note("bytes-text", "result=0x%x size=%u last-is-zero=%d", code, size,
               code == 0 && size != 0 && size <= sizeof(bytes) && bytes[size - 1] == 0);
    probe_note("property-missing", "object=%d",
               p_IORegistryEntryCreateCFProperty(entry, CFSTR("NoSuchKey"), NULL, 0) != NULL);
    result("set-not-allowed", p_IORegistryEntrySetCFProperty(entry, CFSTR("NoSuchKey"), CFSTR("x")),
           0);
    probe_note("plane-unknown", "in-plane=%d", p_IORegistryEntryInPlane(entry, "NoSuchPlane"));
    io_string_t path;
    result("path-plane-unknown", p_IORegistryEntryGetPath(entry, "NoSuchPlane", path), 0);
    io_registry_entry_t parent = 0;
    result("parent-plane-unknown", p_IORegistryEntryGetParentEntry(entry, "NoSuchPlane", &parent),
           parent);
    parent = 0;
    result("parent-of-root",
           p_IORegistryEntryGetParentEntry(p_IORegistryGetRootEntry(0), kIOServicePlane, &parent),
           parent);
    probe_note("from-path-unknown", "object=%d",
               p_IORegistryEntryFromPath(0, "IOService:/no-such-entry") != 0);
    probe_note("from-path-no-plane", "object=%d", p_IORegistryEntryFromPath(0, "/") != 0);
    probe_note("from-path-empty", "object=%d", p_IORegistryEntryFromPath(0, "") != 0);
    probe_note("conforms-empty", "answer=%d", p_IOObjectConformsTo(entry, ""));
    result("release-none", p_IOObjectRelease(0), 0);
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        probe_enter(argc, argv);
        must(load(), "IOKit.framework");
        library();
        matching();
        notifications();
        opening();
        properties();
    }
    return 0;
}
