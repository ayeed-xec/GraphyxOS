// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// windowserver/structure: where WindowServer is, which user runs it, how launchd is
// told to run it, and which libraries it and the graphics frameworks link. Reads
// launchd's configuration files, the process table entry of WindowServer alone, and
// Mach-O load commands. Asks the server nothing.

#import <Foundation/Foundation.h>
#include <libkern/OSByteOrder.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/sysctl.h>

#include "../macho.h"

#include "../../probe.h"

#define SERVER_PATH                                                                                \
    "/System/Library/PrivateFrameworks/SkyLight.framework/Versions/A/Resources/WindowServer"

static void server_file(void)
{
    struct stat st;
    if (lstat(SERVER_PATH, &st) != 0) {
        probe_note("server-file", "path=%s found=no", SERVER_PATH);
        return;
    }
    probe_note("server-file", "path=%s found=yes mode=%04o uid=%u gid=%u setuid=%d", SERVER_PATH,
               st.st_mode & 07777, st.st_uid, st.st_gid, (st.st_mode & S_ISUID) != 0);
}

// Looks through the process table for one name and prints nothing about any other.
static void server_process(void)
{
    int mib[] = {CTL_KERN, KERN_PROC, KERN_PROC_ALL};
    size_t size = 0;
    must(sysctl(mib, 3, NULL, &size, NULL, 0) == 0, "sysctl size");
    size += 64 * sizeof(struct kinfo_proc);
    struct kinfo_proc *list = malloc(size);
    must(list != NULL && sysctl(mib, 3, list, &size, NULL, 0) == 0, "sysctl list");
    int found = 0;
    for (size_t i = 0; i < size / sizeof(*list); i++) {
        const struct kinfo_proc *k = &list[i];
        if (strcmp(k->kp_proc.p_comm, "WindowServer") != 0)
            continue;
        found++;
        uid_t uid = k->kp_eproc.e_ucred.cr_uid;
        // Accounts below 500 belong to the system; a person's name is never printed.
        struct passwd *pw = uid < 500 ? getpwuid(uid) : NULL;
        probe_note("server-process", "uid=%u user=%s real-uid=%u parent-is-launchd=%d nice=%d", uid,
                   pw != NULL ? pw->pw_name : "-", k->kp_eproc.e_pcred.p_ruid,
                   k->kp_eproc.e_ppid == 1, k->kp_proc.p_nice);
    }
    free(list);
    probe_note("server-process-count", "count=%d", found);
}

static NSString *one_line(id value)
{
    if ([value isKindOfClass:[NSDictionary class]]) {
        NSMutableArray *parts = [NSMutableArray array];
        for (NSString *key in [[value allKeys] sortedArrayUsingSelector:@selector(compare:)])
            [parts addObject:[NSString stringWithFormat:@"%@:%@", key, one_line(value[key])]];
        return [NSString stringWithFormat:@"{%@}", [parts componentsJoinedByString:@","]];
    }
    if ([value isKindOfClass:[NSArray class]]) {
        NSMutableArray *parts = [NSMutableArray array];
        for (id item in value)
            [parts addObject:one_line(item)];
        return [NSString stringWithFormat:@"[%@]", [parts componentsJoinedByString:@","]];
    }
    return [value description];
}

static void launchd_plist(NSString *path)
{
    NSDictionary *plist = [NSDictionary dictionaryWithContentsOfFile:path];
    probe_note("launchd-plist", "path=%s found=%s", path.UTF8String, plist ? "yes" : "no");
    for (NSString *key in [plist.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        if ([key isEqualToString:@"MachServices"])
            continue;
        probe_note("launchd-key", "key=%s value=%s", key.UTF8String,
                   one_line(plist[key]).UTF8String);
    }
    NSDictionary *services = plist[@"MachServices"];
    for (NSString *name in [services.allKeys sortedArrayUsingSelector:@selector(compare:)])
        probe_note("launchd-mach-service", "name=%s value=%s", name.UTF8String,
                   one_line(services[name]).UTF8String);
}

// Every system launchd job that owns a Mach service named after the graphics stack.
static void related_services(void)
{
    NSArray *words = @[
        @"windowserver", @"skylight", @"coregraphics", @"carenderserver", @"quartzcore",
        @"iosurface", @"windowmanager", @"dock.server"
    ];
    for (NSString *folder in
         @[ @"/System/Library/LaunchDaemons", @"/System/Library/LaunchAgents" ]) {
        NSArray *files = [[NSFileManager defaultManager] contentsOfDirectoryAtPath:folder
                                                                             error:NULL];
        for (NSString *file in [files sortedArrayUsingSelector:@selector(compare:)]) {
            NSDictionary *plist = [NSDictionary
                dictionaryWithContentsOfFile:[folder stringByAppendingPathComponent:file]];
            id services = plist[@"MachServices"];
            if (![services isKindOfClass:[NSDictionary class]])
                continue;
            for (NSString *name in
                 [[services allKeys] sortedArrayUsingSelector:@selector(compare:)]) {
                for (NSString *word in words) {
                    if ([name.lowercaseString containsString:word]) {
                        probe_note("related-service", "name=%s job=%s folder=%s", name.UTF8String,
                                   [plist[@"Label"] UTF8String],
                                   folder.lastPathComponent.UTF8String);
                        break;
                    }
                }
            }
        }
    }
}

static void print_links(const char *image, const struct mach_header_64 *mh)
{
    __block int count = 0;
    macho_dylibs(mh, ^(const char *kind, const char *name, uint32_t current, uint32_t compat) {
      if (strcmp(kind, "id") != 0)
          count++;
      probe_note("link", "image=%s kind=%s name=%s current=%u.%u.%u compatibility=%u.%u.%u", image,
                 kind, name, current >> 16, (current >> 8) & 255, current & 255, compat >> 16,
                 (compat >> 8) & 255, compat & 255);
    });
    probe_note("link-count", "image=%s count=%d", image, count);
}

static void server_links(void)
{
    NSData *file = [NSData dataWithContentsOfFile:@SERVER_PATH
                                          options:NSDataReadingMappedIfSafe
                                            error:NULL];
    if (file.length < sizeof(struct mach_header_64)) {
        probe_note("server-slice", "readable=no");
        return;
    }
    const uint8_t *bytes = file.bytes;
    const struct fat_header *fat = (const struct fat_header *)bytes;
    if (OSSwapBigToHostInt32(fat->magic) != FAT_MAGIC) {
        print_links("WindowServer", (const struct mach_header_64 *)bytes);
        return;
    }
    const struct fat_arch *arch = (const struct fat_arch *)(fat + 1);
    for (uint32_t i = 0; i < OSSwapBigToHostInt32(fat->nfat_arch); i++) {
        uint32_t offset = OSSwapBigToHostInt32(arch[i].offset);
        uint32_t cpu = OSSwapBigToHostInt32(arch[i].cputype);
        uint32_t sub = OSSwapBigToHostInt32(arch[i].cpusubtype);
        probe_note("server-slice", "cpu=%s subtype=%#x size=%u",
                   cpu == CPU_TYPE_ARM64    ? "arm64"
                   : cpu == CPU_TYPE_X86_64 ? "x86_64"
                                            : "other",
                   sub, OSSwapBigToHostInt32(arch[i].size));
        if (cpu == CPU_TYPE_ARM64)
            print_links("WindowServer", (const struct mach_header_64 *)(bytes + offset));
    }
}

static void framework_links(const char *image, const char *path)
{
    intptr_t slide = 0;
    const struct mach_header_64 *mh = macho_image(path, &slide);
    if (mh == NULL) {
        probe_note("image", "name=%s path=%s found=no", image, path);
        return;
    }
    probe_note("image", "name=%s path=%s found=yes file-on-disk=%d", image, path,
               access(path, F_OK) == 0);
    print_links(image, mh);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    @autoreleasepool {
        server_file();
        server_process();
        launchd_plist(@"/System/Library/LaunchDaemons/com.apple.WindowServer.plist");
        related_services();
        server_links();
        framework_links("SkyLight",
                        "/System/Library/PrivateFrameworks/SkyLight.framework/Versions/A/SkyLight");
        framework_links("QuartzCore",
                        "/System/Library/Frameworks/QuartzCore.framework/Versions/A/QuartzCore");
        framework_links(
            "CoreGraphics",
            "/System/Library/Frameworks/CoreGraphics.framework/Versions/A/CoreGraphics");
        framework_links("AppKit", "/System/Library/Frameworks/AppKit.framework/Versions/C/AppKit");
        framework_links("IOSurface",
                        "/System/Library/Frameworks/IOSurface.framework/Versions/A/IOSurface");
    }
    return 0;
}
