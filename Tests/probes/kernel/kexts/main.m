// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R280: the identity of the kexts of macOS that GRAPHYX has its own code for
// (ADR-840): identifier, versions, whether the kext is a kernel external
// component or a security extension, which libraries it names, and the order in
// which the running kernel loaded it. Only kexts of Apple are printed
// (identifier under com.apple.), and of each only the keys named here; the
// files read are the Info.plist files under /System/Library/Extensions. Nothing
// is loaded, unloaded or changed, and no permission is asked for.

#import <Foundation/Foundation.h>
#include <dlfcn.h>

#include "../../probe.h"

// Kexts GRAPHYX has a stand-in for, or needs the version of.
static NSArray<NSString *> *wanted_ids(void)
{
    return @[
        @"com.apple.security.AppleImage4", @"com.apple.driver.AppleMobileFileIntegrity",
        @"com.apple.filesystems.apfs", @"com.apple.filesystems.tmpfs",
        @"com.apple.iokit.IONVMeFamily", @"com.apple.driver.AppleACPIPlatform",
        @"com.apple.iokit.IOACPIFamily", @"com.apple.iokit.IOStorageFamily",
        @"com.apple.iokit.IOPCIFamily", @"com.apple.iokit.IONetworkingFamily",
        @"com.apple.iokit.IOHIDFamily", @"com.apple.iokit.IOGraphicsFamily",
        @"com.apple.iokit.IOUSBHostFamily", @"com.apple.iokit.IOFireWireFamily"
    ];
}

// A kext whose identifier has one of these words is printed as well, so that a
// kext with a name we did not expect is still found.
static NSArray<NSString *> *wanted_words(void)
{
    return @[ @"tmpfs", @"ACPI", @"Image4", @"82574", @"8254", @"pthread", @"NVMe" ];
}

static BOOL wanted(NSString *identifier)
{
    if (![identifier hasPrefix:@"com.apple."])
        return NO;
    if ([identifier hasPrefix:@"com.apple.kec."] || [wanted_ids() containsObject:identifier])
        return YES;
    for (NSString *word in wanted_words())
        if ([identifier rangeOfString:word options:NSCaseInsensitiveSearch].location != NSNotFound)
            return YES;
    return NO;
}

static NSString *text(id value)
{
    if ([value isKindOfClass:NSString.class])
        return value;
    if ([value isKindOfClass:NSNumber.class])
        return [value boolValue] ? @"yes" : @"no";
    return value == nil ? @"none" : @"other";
}

// The Info.plist of one bundle, and those of the bundles in its PlugIns.
static void read_bundle(NSString *bundle, int depth, NSMutableDictionary *plists)
{
    NSFileManager *const files = NSFileManager.defaultManager;
    NSString *contents = [bundle stringByAppendingPathComponent:@"Contents"];
    if (![files fileExistsAtPath:[contents stringByAppendingPathComponent:@"Info.plist"]])
        contents = bundle;
    NSDictionary *const plist = [NSDictionary
        dictionaryWithContentsOfFile:[contents stringByAppendingPathComponent:@"Info.plist"]];
    NSString *const identifier = plist[@"CFBundleIdentifier"];
    if ([identifier isKindOfClass:NSString.class] && plists[identifier] == nil) {
        NSMutableDictionary *const entry = [plist mutableCopy];
        entry[@"probe-bundle"] = bundle.lastPathComponent;
        entry[@"probe-depth"] = @(depth);
        plists[identifier] = entry;
    }
    if (depth >= 2)
        return;
    NSString *const plugins = [contents stringByAppendingPathComponent:@"PlugIns"];
    for (NSString *name in [[files contentsOfDirectoryAtPath:plugins error:NULL]
             sortedArrayUsingSelector:@selector(compare:)])
        if ([name.pathExtension isEqualToString:@"kext"])
            read_bundle([plugins stringByAppendingPathComponent:name], depth + 1, plists);
}

static void print_disk(NSDictionary<NSString *, NSDictionary *> *plists)
{
    NSArray<NSString *> *const identifiers =
        [plists.allKeys sortedArrayUsingSelector:@selector(compare:)];
    printf("disk kexts=%lu apple=%lu\n", (unsigned long)identifiers.count,
           (unsigned long)[identifiers
               filteredArrayUsingPredicate:[NSPredicate
                                               predicateWithFormat:@"SELF BEGINSWITH 'com.apple.'"]]
               .count);
    for (NSString *identifier in wanted_ids())
        if (plists[identifier] == nil)
            printf("kext id=%s on-disk=no\n", identifier.UTF8String);
    for (NSString *identifier in identifiers) {
        NSDictionary *const plist = plists[identifier];
        if (!wanted(identifier))
            continue;
        printf("kext id=%s on-disk=yes bundle=%s plugin-depth=%d version=%s short=%s "
               "compatible=%s required=%s external-component=%s security-extension=%s "
               "executable=%s\n",
               identifier.UTF8String, [plist[@"probe-bundle"] UTF8String],
               [plist[@"probe-depth"] intValue], text(plist[@"CFBundleVersion"]).UTF8String,
               text(plist[@"CFBundleShortVersionString"]).UTF8String,
               text(plist[@"OSBundleCompatibleVersion"]).UTF8String,
               text(plist[@"OSBundleRequired"]).UTF8String,
               text(plist[@"AppleKernelExternalComponent"]).UTF8String,
               text(plist[@"AppleSecurityExtension"]).UTF8String,
               plist[@"CFBundleExecutable"] != nil ? "yes" : "no");
        NSDictionary *const libraries = plist[@"OSBundleLibraries"];
        if (![libraries isKindOfClass:NSDictionary.class])
            continue;
        for (NSString *library in [libraries.allKeys sortedArrayUsingSelector:@selector(compare:)])
            printf("needs id=%s library=%s version=%s\n", identifier.UTF8String, library.UTF8String,
                   text(libraries[library]).UTF8String);
    }
    // Who names Image4 or AMFI as a library: a kernel external component that
    // does would bring it in before the kernel asks for the trust caches.
    for (NSString *identifier in identifiers) {
        NSDictionary *const plist = plists[identifier];
        NSDictionary *const libraries = plist[@"OSBundleLibraries"];
        if (![identifier hasPrefix:@"com.apple."] || ![libraries isKindOfClass:NSDictionary.class])
            continue;
        for (NSString *library in
             @[ @"com.apple.security.AppleImage4", @"com.apple.driver.AppleMobileFileIntegrity" ])
            if (libraries[library] != nil)
                printf("user id=%s of=%s version=%s external-component=%s "
                       "security-extension=%s\n",
                       identifier.UTF8String, library.UTF8String,
                       text(libraries[library]).UTF8String,
                       text(plist[@"AppleKernelExternalComponent"]).UTF8String,
                       text(plist[@"AppleSecurityExtension"]).UTF8String);
    }
}

// What the running kernel has loaded, in its order (OSBundleLoadTag counts up).
static void print_loaded(void)
{
    CFDictionaryRef (*copy_loaded)(CFArrayRef, CFArrayRef) = NULL;
    if (dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW | RTLD_GLOBAL))
        copy_loaded = (CFDictionaryRef(*)(CFArrayRef, CFArrayRef))dlsym(
            RTLD_DEFAULT, "KextManagerCopyLoadedKextInfo");
    if (copy_loaded == NULL) {
        printf("loaded function=none\n");
        return;
    }
    NSArray *const keys = @[
        @"CFBundleIdentifier", @"CFBundleVersion", @"OSBundleCompatibleVersion", @"OSBundleLoadTag",
        @"OSBundleDependencies", @"OSBundleStarted"
    ];
    NSDictionary<NSString *, NSDictionary *> *const loaded =
        CFBridgingRelease(copy_loaded(NULL, (__bridge CFArrayRef)keys));
    if (loaded == nil) {
        printf("loaded answer=none\n");
        return;
    }
    NSMutableDictionary<NSNumber *, NSString *> *const by_tag = [NSMutableDictionary dictionary];
    unsigned long apple = 0;
    for (NSString *identifier in loaded) {
        if (![identifier hasPrefix:@"com.apple."])
            continue;
        apple++;
        NSNumber *const tag = loaded[identifier][@"OSBundleLoadTag"];
        if ([tag isKindOfClass:NSNumber.class])
            by_tag[tag] = identifier;
    }
    printf("loaded kexts=%lu apple=%lu\n", (unsigned long)loaded.count, apple);
    for (NSNumber *tag in [by_tag.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        NSString *const identifier = by_tag[tag];
        // The first sixty show the order of early boot; after them only ours.
        if (tag.intValue >= 60 && !wanted(identifier))
            continue;
        NSDictionary *const info = loaded[identifier];
        NSMutableArray<NSString *> *const needs = [NSMutableArray array];
        for (NSNumber *other in info[@"OSBundleDependencies"])
            [needs addObject:by_tag[other] != nil ? by_tag[other] : @"not-apple"];
        printf("loaded tag=%d id=%s version=%s compatible=%s started=%s needs=%s\n", tag.intValue,
               identifier.UTF8String, text(info[@"CFBundleVersion"]).UTF8String,
               text(info[@"OSBundleCompatibleVersion"]).UTF8String,
               text(info[@"OSBundleStarted"]).UTF8String,
               needs.count != 0 ? [needs componentsJoinedByString:@","].UTF8String : "none");
    }
}

int main(void)
{
    @autoreleasepool {
        NSMutableDictionary *const plists = [NSMutableDictionary dictionary];
        NSString *const root = @"/System/Library/Extensions";
        NSArray<NSString *> *const names =
            [NSFileManager.defaultManager contentsOfDirectoryAtPath:root error:NULL];
        if (names == nil) {
            printf("setup-failed cannot list %s\n", root.UTF8String);
            return 1;
        }
        for (NSString *name in [names sortedArrayUsingSelector:@selector(compare:)])
            if ([name.pathExtension isEqualToString:@"kext"])
                read_bundle([root stringByAppendingPathComponent:name], 0, plists);
        print_disk(plists);
        print_loaded();
    }
    return 0;
}
