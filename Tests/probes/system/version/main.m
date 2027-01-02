// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R282: what macOS says its version is: the keys of SystemVersion.plist and
// SystemVersionCompat.plist, the sysctls launchd sets from them, and what a program sees
// that asks for the compatible version (SYSTEM_VERSION_COMPAT=1, compat(5)), as one linked
// against an SDK older than macOS 11 does without asking. Files and sysctls are only read.
// Apple's copyright line is reported as present or absent and not copied.

#import <Foundation/Foundation.h>

#include <spawn.h>
#include <sys/sysctl.h>

#include "../../probe.h"

#define DIRECTORY "/System/Library/CoreServices/"

static void print_plist(const char *check, const char *name)
{
    NSString *path = [NSString stringWithFormat:@"%s%s", DIRECTORY, name];
    NSData *data = [NSData dataWithContentsOfFile:path];
    if (data == nil) {
        printf("%s file=%s present=no\n", check, name);
        return;
    }
    id plist = [NSPropertyListSerialization propertyListWithData:data
                                                         options:NSPropertyListImmutable
                                                          format:NULL
                                                           error:NULL];
    if (![plist isKindOfClass:[NSDictionary class]]) {
        printf("%s file=%s present=yes dictionary=no\n", check, name);
        return;
    }
    NSDictionary *keys = plist;
    for (NSString *key in [[keys allKeys] sortedArrayUsingSelector:@selector(compare:)]) {
        // The BuildID names one build of Apple's and the copyright is Apple's text.
        BOOL hidden = [key isEqualToString:@"ProductCopyright"] || [key isEqualToString:@"BuildID"];
        printf("%s file=%s key=%s value=%s\n", check, name, key.UTF8String,
               hidden ? "<present>" : [[keys[key] description] UTF8String]);
    }
}

static void print_sysctl(const char *check, const char *name)
{
    char value[256];
    size_t size = sizeof(value) - 1;

    memset(value, 0, sizeof(value));
    if (sysctlbyname(name, value, &size, NULL, 0) != 0)
        printf("%s name=%s errno=%s\n", check, name, probe_errno_name(errno));
    else
        printf("%s name=%s value=\"%s\"\n", check, name, value);
}

static void print_all(const char *file, const char *sysctl)
{
    static const char *const names[] = {
        "kern.osproductversion", "kern.osproductversioncompat", "kern.osversion",
        "kern.osreleasetype",    "kern.iossupportversion",      "kern.osrelease",
    };

    print_plist(file, "SystemVersion.plist");
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        print_sysctl(sysctl, names[i]);
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        if (argc > 1 && strcmp(argv[1], "--compat") == 0) {
            print_all("compat-file", "compat-sysctl");
            fflush(stdout);
            return 0;
        }
        print_all("file", "sysctl");
        print_plist("file", "SystemVersionCompat.plist");
        fflush(stdout);

        char *const arguments[] = {argv[0], "--compat", NULL};
        char *const environment[] = {"SYSTEM_VERSION_COMPAT=1", NULL};
        pid_t child;
        int status;
        int error = posix_spawn(&child, argv[0], NULL, NULL, arguments, environment);
        if (error != 0) {
            printf("compat spawn=%s\n", probe_errno_name(error));
            return 1;
        }
        if (waitpid(child, &status, 0) != child || status != 0) {
            printf("compat status=%d\n", status);
            return 1;
        }
    }
    return 0;
}
