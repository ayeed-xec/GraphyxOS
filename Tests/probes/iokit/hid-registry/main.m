// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R131: the input side of the I/O registry: which classes there are, how they
// stand on each other, and the names and types of their properties. A value is
// printed only if it is a boolean, or a class or bundle name, or a setting of
// IOHIDSystem. No serial number, address, location or product name is printed,
// no device is opened, and nothing asks for a permission.

#import <Foundation/Foundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/hidsystem/IOHIDLib.h>
#include <dlfcn.h>

#include "../../probe.h"

enum { max_depth = 3, max_levels = 24 };

#define FROM_IOKIT(name) static __typeof__(name) *p_##name
FROM_IOKIT(IOServiceGetMatchingServices);
FROM_IOKIT(IOServiceMatching);
FROM_IOKIT(IOIteratorNext);
FROM_IOKIT(IOObjectRelease);
FROM_IOKIT(IOObjectGetClass);
FROM_IOKIT(IORegistryEntryCreateCFProperties);
FROM_IOKIT(IORegistryEntryGetParentEntry);
FROM_IOKIT(IOObjectCopySuperclassForClass);
FROM_IOKIT(IOObjectCopyBundleIdentifierForClass);
FROM_IOKIT(IOHIDCheckAccess);

static int load(void)
{
    if (!dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW | RTLD_GLOBAL))
        return 0;
#define LOAD(name)                                                                                 \
    if (!(p_##name = (__typeof__(name) *)dlsym(RTLD_DEFAULT, #name)))                              \
    return 0
    LOAD(IOServiceGetMatchingServices);
    LOAD(IOServiceMatching);
    LOAD(IOIteratorNext);
    LOAD(IOObjectRelease);
    LOAD(IOObjectGetClass);
    LOAD(IORegistryEntryCreateCFProperties);
    LOAD(IORegistryEntryGetParentEntry);
    LOAD(IOObjectCopySuperclassForClass);
    LOAD(IOObjectCopyBundleIdentifierForClass);
    LOAD(IOHIDCheckAccess);
    return 1;
}

static char const *type_of(id value)
{
    CFTypeID const type = CFGetTypeID((__bridge CFTypeRef)value);
    if (type == CFBooleanGetTypeID())
        return [value boolValue] ? "true" : "false";
    if (type == CFNumberGetTypeID())
        return "number";
    if (type == CFStringGetTypeID())
        return "string";
    if (type == CFDataGetTypeID())
        return "data";
    if (type == CFArrayGetTypeID())
        return "array";
    if (type == CFDictionaryGetTypeID())
        return "dictionary";
    return "other";
}

// These name a class, a bundle or a match rule of macOS, not this Mac.
static BOOL names_software(NSString *key)
{
    return [@[
        @"CFBundleIdentifier", @"CFBundleIdentifierKernel", @"IOClass", @"IOProviderClass",
        @"IOUserClientClass", @"IOMatchCategory", @"IOUserClass", @"IOResourceMatch"
    ] containsObject:key];
}

// A key can carry data of the user as well: only plain names are printed.
static BOOL plain_name(NSString *key)
{
    NSCharacterSet *const other = [[NSCharacterSet
        characterSetWithCharactersInString:
            @"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_. "] invertedSet];
    return key.length < 64 && [key rangeOfCharacterFromSet:other].location == NSNotFound;
}

static void add_keys(NSMutableSet<NSString *> *lines, NSString *path, NSDictionary *values,
                     int depth, BOOL settings)
{
    for (id key in values) {
        id const value = values[key];
        if (![key isKindOfClass:NSString.class] || !plain_name(key)) {
            [lines addObject:[path stringByAppendingString:@"<not-a-plain-name> type=other"]];
            continue;
        }
        NSString *const name = [path stringByAppendingString:key];
        NSString *line = [NSString stringWithFormat:@"\"%@\" type=%s", name, type_of(value)];
        if (names_software(key) && [value isKindOfClass:NSString.class] &&
            (![key hasPrefix:@"CFBundle"] || [value hasPrefix:@"com.apple."]))
            line = [line stringByAppendingFormat:@" value=\"%@\"", value];
        else if (settings && [key hasPrefix:@"HID"] && strcmp(type_of(value), "number") == 0)
            line = [line stringByAppendingFormat:@" value=%@", value];
        [lines addObject:line];
        if ([value isKindOfClass:NSDictionary.class] && depth < max_depth)
            add_keys(lines, [name stringByAppendingString:@"/"], value, depth + 1, settings);
        if ([value isKindOfClass:NSArray.class] && depth < max_depth)
            for (id member in value)
                if ([member isKindOfClass:NSDictionary.class])
                    add_keys(lines, [name stringByAppendingString:@"[]/"], member, depth + 1,
                             settings);
    }
}

static void print_class(char const *check, NSString *name)
{
    NSMutableArray<NSString *> *const chain = [NSMutableArray array];
    NSString *const bundle =
        CFBridgingRelease(p_IOObjectCopyBundleIdentifierForClass((__bridge CFStringRef)name));
    for (NSString *c = name; c && chain.count < max_levels;
         c = CFBridgingRelease(p_IOObjectCopySuperclassForClass((__bridge CFStringRef)c)))
        [chain addObject:c];
    printf("%s name=%s exists=%s bundle=%s chain=%s\n", check, name.UTF8String,
           chain.count > 1 ? "yes" : "no", bundle ? bundle.UTF8String : "none",
           [chain componentsJoinedByString:@":"].UTF8String);
}

static void print_classes(void)
{
    for (NSString *name in @[
             @"IOHIDDevice",
             @"IOHIDInterface",
             @"IOHIDEventService",
             @"IOHIDEventDriver",
             @"IOHIDSystem",
             @"IOHIDResource",
             @"IOHIDResourceDeviceUserClient",
             @"IOHIDUserDevice",
             @"IOHIDLibUserClient",
             @"IOHIDUserClient",
             @"IOHIDParamUserClient",
             @"IOHIDEventSystemUserClient",
             @"IOHIDEventServiceUserClient",
             @"IOHIDEventServiceFastPathUserClient",
             @"IOHIDEventOverrideDriver",
             @"IOHIDKeyboardDevice",
             @"IOHIDPointingDevice",
             @"IOHIDKeyboard",
             @"IOHIDPointing",
             @"IOHIDConsumer",
             @"AppleUserHIDDevice",
             @"AppleUserHIDEventService",
             @"IOHIDPowerSource",
             @"AppleHIDKeyboardEventDriverV2",
             @"IOUSBHostHIDDevice",
             @"AppleUserUSBHostHIDDevice",
             @"IOUSBHostDevice",
             @"IOUSBHostInterface",
             @"IOUSBHostPipe",
             @"AppleUSBHostController",
             @"AppleUSBXHCI",
             @"AppleUSBHostPort",
             @"AppleUSBHub",
             @"AppleUSBHostCompositeDevice"
         ])
        print_class("class", name);
}

// All entries of a class share one list of keys, so that the order and the
// number of the devices of this Mac do not matter.
static void print_entries(char const *match)
{
    io_iterator_t entries = IO_OBJECT_NULL;
    kern_return_t const result =
        p_IOServiceGetMatchingServices(MACH_PORT_NULL, p_IOServiceMatching(match), &entries);
    if (result != KERN_SUCCESS) {
        printf("match class=%s result=0x%x\n", match, result);
        return;
    }
    NSMutableDictionary<NSString *, NSMutableSet<NSString *> *> *const keys =
        [NSMutableDictionary dictionary];
    NSMutableSet<NSString *> *const parents = [NSMutableSet set];
    unsigned others = 0;
    for (io_registry_entry_t entry; (entry = p_IOIteratorNext(entries)); p_IOObjectRelease(entry)) {
        io_name_t class_name = "";
        p_IOObjectGetClass(entry, class_name);
        NSString *const name = @(class_name);
        // What another company's driver is called is this Mac's own affair.
        NSString *const bundle =
            CFBridgingRelease(p_IOObjectCopyBundleIdentifierForClass((__bridge CFStringRef)name));
        if (![bundle hasPrefix:@"com.apple."] && ![bundle isEqual:@"__kernel__"]) {
            others++;
            continue;
        }
        if (!keys[name])
            keys[name] = [NSMutableSet set];
        CFMutableDictionaryRef properties = NULL;
        if (p_IORegistryEntryCreateCFProperties(entry, &properties, kCFAllocatorDefault, 0) ==
                KERN_SUCCESS &&
            properties)
            add_keys(keys[name], @"", CFBridgingRelease(properties), 0,
                     strcmp(match, "IOHIDSystem") == 0);

        // The classes below which the entry stands.
        NSMutableArray<NSString *> *const path = [NSMutableArray arrayWithObject:name];
        io_registry_entry_t child = entry;
        for (int level = 0; level < max_levels; level++) {
            io_registry_entry_t parent = IO_OBJECT_NULL;
            kern_return_t const up = p_IORegistryEntryGetParentEntry(child, "IOService", &parent);
            if (child != entry)
                p_IOObjectRelease(child);
            child = parent;
            if (up != KERN_SUCCESS)
                break;
            io_name_t parent_name = "";
            p_IOObjectGetClass(parent, parent_name);
            [path addObject:@(parent_name)];
        }
        if (child != entry && child != IO_OBJECT_NULL)
            p_IOObjectRelease(child);
        [parents addObject:[path componentsJoinedByString:@"<"]];
    }
    p_IOObjectRelease(entries);
    printf("match class=%s result=0x0 classes=%lu other-drivers=%u\n", match,
           (unsigned long)keys.count, others);
    for (NSString *path in [parents.allObjects sortedArrayUsingSelector:@selector(compare:)])
        printf("stack match=%s path=%s\n", match, path.UTF8String);
    for (NSString *name in [keys.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        print_class("found", name);
        for (NSString *line in [keys[name].allObjects sortedArrayUsingSelector:@selector(compare:)])
            printf("property class=%s key=%s\n", name.UTF8String, line.UTF8String);
    }
}

int main(void)
{
    @autoreleasepool {
        if (!load()) {
            printf("setup-failed IOKit\n");
            return 1;
        }
        print_classes();
        // Asks what the program may do; it does not ask the user for it.
        printf("access request=listen value=%d\n",
               (int)p_IOHIDCheckAccess(kIOHIDRequestTypeListenEvent));
        printf("access request=post value=%d\n",
               (int)p_IOHIDCheckAccess(kIOHIDRequestTypePostEvent));
        print_entries("IOHIDSystem");
        print_entries("IOHIDResource");
        print_entries("IOHIDDevice");
        print_entries("IOHIDInterface");
        print_entries("IOHIDEventService");
        print_entries("IOHIDLibUserClient");
        print_entries("IOHIDEventServiceUserClient");
    }
    return 0;
}
