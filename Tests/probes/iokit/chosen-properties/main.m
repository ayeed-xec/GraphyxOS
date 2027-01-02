// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R270: the names, types and sizes of the properties of /chosen and of
// /chosen/asmb in the device tree, as the I/O registry shows them. Only a name,
// a type and a length are printed; no value is printed, so no identifier, nonce
// or hash of this Mac leaves it. Nothing is opened and nothing asks for a
// permission.

#import <Foundation/Foundation.h>
#include <IOKit/IOKitLib.h>
#include <dlfcn.h>

#include "../../probe.h"

#define FROM_IOKIT(name) static __typeof__(name) *p_##name
FROM_IOKIT(IORegistryEntryFromPath);
FROM_IOKIT(IORegistryEntryCreateCFProperties);
FROM_IOKIT(IOObjectRelease);

static int load(void)
{
    if (!dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW | RTLD_GLOBAL))
        return 0;
#define LOAD(name)                                                                                 \
    if (!(p_##name = (__typeof__(name) *)dlsym(RTLD_DEFAULT, #name)))                              \
    return 0
    LOAD(IORegistryEntryFromPath);
    LOAD(IORegistryEntryCreateCFProperties);
    LOAD(IOObjectRelease);
    return 1;
}

static const char *type_of(id value, unsigned long *length)
{
    *length = 0;
    if ([value isKindOfClass:[NSData class]]) {
        *length = (unsigned long)[(NSData *)value length];
        return "data";
    }
    if ([value isKindOfClass:[NSString class]]) {
        *length =
            (unsigned long)[(NSString *)value lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
        return "string";
    }
    if ([value isKindOfClass:[NSNumber class]])
        return CFGetTypeID((__bridge CFTypeRef)value) == CFBooleanGetTypeID() ? "boolean"
                                                                              : "number";
    if ([value isKindOfClass:[NSDictionary class]]) {
        *length = (unsigned long)[(NSDictionary *)value count];
        return "dictionary";
    }
    if ([value isKindOfClass:[NSArray class]]) {
        *length = (unsigned long)[(NSArray *)value count];
        return "array";
    }
    return "other";
}

static void node(const char *check, const char *path)
{
    io_registry_entry_t entry = p_IORegistryEntryFromPath(0, path);
    if (entry == 0) {
        printf("%s path=%s present=0\n", check, path);
        return;
    }
    CFMutableDictionaryRef found = NULL;
    kern_return_t kr = p_IORegistryEntryCreateCFProperties(entry, &found, kCFAllocatorDefault, 0);
    p_IOObjectRelease(entry);
    if (kr != 0 || found == NULL) {
        printf("%s path=%s present=1 properties=unreadable kr=0x%x\n", check, path, (unsigned)kr);
        return;
    }
    NSDictionary *properties = CFBridgingRelease(found);
    NSArray *names = [[properties allKeys] sortedArrayUsingSelector:@selector(compare:)];
    printf("%s path=%s present=1 count=%lu\n", check, path, (unsigned long)[names count]);
    for (NSString *name in names) {
        unsigned long length = 0;
        const char *type = type_of(properties[name], &length);
        printf("%s-property name=%s type=%s length=%lu\n", check, [name UTF8String], type, length);
    }
}

int main(void)
{
    quiet_signals();
    @autoreleasepool {
        if (!load()) {
            printf("setup iokit=unavailable\n");
            return 1;
        }
        node("chosen", "IODeviceTree:/chosen");
        node("asmb", "IODeviceTree:/chosen/asmb");
        node("boot-policy", "IODeviceTree:/chosen/boot-policy");
        node("manifest-properties", "IODeviceTree:/chosen/manifest-properties");
    }
    return 0;
}
