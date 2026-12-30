// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#import <Foundation/Foundation.h>
#include <ctype.h>
#import <objc/runtime.h>

#include "../../windowserver/macho.h"

#include "../../probe.h"

static const char *const security_path =
    "/System/Library/Frameworks/Security.framework/Versions/A/Security";

static const char *text(NSString *string)
{
    return string != nil ? string.UTF8String : "(null)";
}

static NSString *version_text(uint32_t version)
{
    return [NSString
        stringWithFormat:@"%u.%u.%u", version >> 16, (version >> 8) & 0xff, version & 0xff];
}

static NSString *use_text(const struct dylib_command *command, const char *kind)
{
    const struct dylib_use_command *use = (const struct dylib_use_command *)command;
    if (command->cmd == LC_ID_DYLIB || use->marker != DYLIB_USE_MARKER)
        return @(kind);
    NSMutableArray *parts = [NSMutableArray array];
    if ((use->flags & DYLIB_USE_WEAK_LINK) != 0)
        [parts addObject:@"weak"];
    if ((use->flags & DYLIB_USE_REEXPORT) != 0)
        [parts addObject:@"reexport"];
    if ((use->flags & DYLIB_USE_UPWARD) != 0)
        [parts addObject:@"upward"];
    if ((use->flags & DYLIB_USE_DELAYED_INIT) != 0)
        [parts addObject:@"delayed-init"];
    return parts.count > 0 ? [parts componentsJoinedByString:@"+"] : @"load";
}

typedef void (^link_block)(NSString *kind, NSString *path, uint32_t current, uint32_t compatible);

static void each_link(const struct mach_header_64 *header, link_block block)
{
    const uint8_t *p = (const uint8_t *)(header + 1);
    for (uint32_t i = 0; i < header->ncmds; i++) {
        const struct load_command *command = (const struct load_command *)p;
        const char *kind = command->cmd == LC_ID_DYLIB            ? "id"
                           : command->cmd == LC_LOAD_DYLIB        ? "load"
                           : command->cmd == LC_LOAD_WEAK_DYLIB   ? "weak"
                           : command->cmd == LC_REEXPORT_DYLIB    ? "reexport"
                           : command->cmd == LC_LOAD_UPWARD_DYLIB ? "upward"
                                                                  : NULL;
        if (kind != NULL) {
            const struct dylib_command *library = (const struct dylib_command *)p;
            block(use_text(library, kind), @((const char *)p + library->dylib.name.offset),
                  library->dylib.current_version, library->dylib.compatibility_version);
        }
        p += command->cmdsize;
    }
}

static const struct mach_header_64 *loaded(NSString *path)
{
    for (uint32_t i = 0; i < _dyld_image_count(); i++) {
        if (strcmp(_dyld_get_image_name(i), path.UTF8String) == 0)
            return (const struct mach_header_64 *)_dyld_get_image_header(i);
    }
    return NULL;
}

static void report_links(const struct mach_header_64 *security)
{
    NSMutableArray *const libraries = [NSMutableArray array];
    each_link(security, ^(NSString *kind, NSString *path, uint32_t current, uint32_t compatible) {
      if ([kind isEqual:@"id"]) {
          probe_note("library", "name=%s current=%s compatibility=%s", text(path),
                     text(version_text(current)), text(version_text(compatible)));
          return;
      }
      probe_note("link", "from=Security kind=%s built-against=%s name=%s", text(kind),
                 text(version_text(current)), text(path));
      [libraries addObject:path];
    });
    for (NSString *path in libraries) {
        const struct mach_header_64 *const header = loaded(path);
        if (header == NULL) {
            probe_note("dependency", "loaded=0 name=%s", text(path));
            continue;
        }
        NSMutableArray *const reexports = [NSMutableArray array];
        __block NSString *version = @"none";
        __block unsigned count = 0;
        __block BOOL back = NO;
        each_link(header, ^(NSString *kind, NSString *name, uint32_t current, uint32_t compatible) {
          if ([kind isEqual:@"id"]) {
              version = [NSString stringWithFormat:@"%@ compatibility=%@", version_text(current),
                                                   version_text(compatible)];
              return;
          }
          count++;
          back |= [name isEqual:@(security_path)];
          if ([kind containsString:@"reexport"])
              [reexports addObject:name.lastPathComponent];
        });
        probe_note("dependency",
                   "loaded=1 name=%s current=%s links=%u links-security=%d reexports=%s",
                   text(path), text(version), count, back,
                   reexports.count > 0 ? text([reexports componentsJoinedByString:@","]) : "-");
    }
}

static NSString *sdk_path(void)
{
    char path[1024] = "";
    FILE *pipe = popen("/usr/bin/xcrun --show-sdk-path 2>/dev/null", "r");
    must(pipe != NULL, "xcrun");
    char *got = fgets(path, sizeof(path), pipe);
    pclose(pipe);
    must(got != NULL, "sdk path");
    path[strcspn(path, "\n")] = '\0';
    return [@(path)
        stringByAppendingPathComponent:@"System/Library/Frameworks/Security.framework/Versions/A"];
}

static NSString *without_comments(NSString *source)
{
    NSRegularExpression *const comment = [NSRegularExpression
        regularExpressionWithPattern:@"/\\*.*?\\*/|//[^\\n]*"
                             options:NSRegularExpressionDotMatchesLineSeparators
                               error:nil];
    return [comment stringByReplacingMatchesInString:source
                                             options:0
                                               range:NSMakeRange(0, source.length)
                                        withTemplate:@" "];
}

static NSSet *matches(NSString *source, NSString *pattern)
{
    NSMutableSet *const found = [NSMutableSet set];
    NSRegularExpression *const expression =
        [NSRegularExpression regularExpressionWithPattern:pattern options:0 error:nil];
    [expression
        enumerateMatchesInString:source
                         options:0
                           range:NSMakeRange(0, source.length)
                      usingBlock:^(NSTextCheckingResult *match, NSMatchingFlags flags, BOOL *stop) {
                        (void)flags;
                        (void)stop;
                        [found addObject:[source substringWithRange:[match rangeAtIndex:1]]];
                      }];
    return found;
}

static BOOL is_c_name(NSString *name)
{
    return [name hasPrefix:@"_"] && ![name hasPrefix:@"__Z"] && ![name hasPrefix:@"___Z"] &&
           ![name hasPrefix:@"_OBJC_"] && ![name hasPrefix:@"_$s"];
}

static NSString *family(NSString *name)
{
    static NSArray *prefixes;
    if (prefixes == nil)
        prefixes = @[
            @"kSecPolicy",
            @"kSecTrust",
            @"kSecAttr",
            @"kSecKey",
            @"kSecOID",
            @"kSecCode",
            @"kSec",
            @"kSOS",
            @"kAuthorization",
            @"SecCertificate",
            @"SecTrust",
            @"SecPolicy",
            @"SecKeychain",
            @"SecKey",
            @"SecItem",
            @"SecCode",
            @"SecStaticCode",
            @"SecRequirement",
            @"SecTask",
            @"SecTransform",
            @"SecCMS",
            @"SecCms",
            @"SecAsn1",
            @"SecOTR",
            @"SecDb",
            @"SecTranslocate",
            @"SecIdentity",
            @"SecAccess",
            @"SecPassword",
            @"SecRecovery",
            @"Sec",
            @"SSL",
            @"SOSCC",
            @"SOS",
            @"CSSMOID",
            @"CSSM",
            @"CMS",
            @"Authorization",
            @"MDS",
            @"Session",
            @"sec_",
            @"tls_",
            @"der_",
            @"cssm",
            @"OID",
            @"k"
        ];
    NSString *const bare = [name substringFromIndex:1];
    for (NSString *prefix in prefixes) {
        if ([bare hasPrefix:prefix])
            return prefix;
    }
    return @"other";
}

static void report_exports(const struct mach_header_64 *security, intptr_t slide)
{
    NSString *const root = sdk_path();
    NSMutableString *const headers = [NSMutableString string];
    NSString *const header_path = [root stringByAppendingPathComponent:@"Headers"];
    unsigned files = 0;
    for (NSString *item in [[NSFileManager defaultManager] contentsOfDirectoryAtPath:header_path
                                                                               error:nil]) {
        if (![item hasSuffix:@".h"])
            continue;
        NSData *const data =
            [NSData dataWithContentsOfFile:[header_path stringByAppendingPathComponent:item]];
        NSString *const source = [[NSString alloc] initWithData:data
                                                       encoding:NSISOLatin1StringEncoding];
        [headers appendString:without_comments(source)];
        [headers appendString:@"\n"];
        files++;
    }
    NSString *const stub =
        [NSString stringWithContentsOfFile:[root stringByAppendingPathComponent:@"Security.tbd"]
                                  encoding:NSUTF8StringEncoding
                                     error:nil];
    must(files > 0 && stub != nil, "sdk files");
    NSSet *const words = matches(headers, @"\\b([A-Za-z_][A-Za-z0-9_]*)\\b");
    NSSet *const stub_names = matches(stub, @"[\\s\\[]'?(_[A-Za-z0-9_$.]+)'?[,\\s]");
    probe_note("sdk", "headers=%u stub-version=%s stub-names=%lu", files,
               text([matches(stub, @"current-version: ([0-9.]+)") anyObject]),
               (unsigned long)stub_names.count);
    for (NSString *name in [[matches(headers, @"@(?:interface|protocol)\\s+([A-Za-z0-9_]+)")
             allObjects] sortedArrayUsingSelector:@selector(compare:)])
        probe_note("header-class", "name=%s", text(name));

    NSMutableDictionary *const exports = [NSMutableDictionary dictionary];
    NSCountedSet *const languages = [NSCountedSet set];
    must(macho_exports(security, slide,
                       ^(const char *name, uint64_t flags, uint64_t ordinal, const char *imported) {
                         (void)ordinal;
                         NSString *target = @"-";
                         if ((flags & EXPORT_SYMBOL_FLAGS_REEXPORT) != 0)
                             target = imported[0] != '\0' ? @(imported) : @"same-name";
                         exports[@(name)] = target;
                       }),
         "export trie");
    NSCountedSet *const private_families = [NSCountedSet set];
    unsigned public_count = 0;
    unsigned missing_from_stub = 0;
    unsigned reexported = 0;
    for (NSString *name in [exports.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        [languages addObject:is_c_name(name)                                       ? @"C"
                             : [name hasPrefix:@"_OBJC_"]                          ? @"Objective-C"
                             : [name hasPrefix:@"__Z"] || [name hasPrefix:@"___Z"] ? @"C++"
                             : [name hasPrefix:@"_$s"]                             ? @"Swift"
                                                                                   : @"other"];
        reexported += ![exports[name] isEqual:@"-"];
        if (!is_c_name(name))
            continue;
        BOOL const in_stub = [stub_names containsObject:name];
        missing_from_stub += !in_stub;
        if ([words containsObject:[name substringFromIndex:1]]) {
            public_count++;
            probe_note("export", "name=%s in-stub=%d reexport=%s", text(name), in_stub,
                       text(exports[name]));
        }
        else {
            [private_families addObject:family(name)];
        }
    }
    for (NSString *language in [languages.allObjects sortedArrayUsingSelector:@selector(compare:)])
        probe_note("export-count", "language=%s count=%lu", text(language),
                   (unsigned long)[languages countForObject:language]);
    probe_note("export-total", "all=%lu public=%u reexported=%u c-not-in-stub=%u",
               (unsigned long)exports.count, public_count, reexported, missing_from_stub);
    for (NSString *prefix in
         [private_families.allObjects sortedArrayUsingSelector:@selector(compare:)])
        probe_note("private-family", "prefix=%s count=%lu", text(prefix),
                   (unsigned long)[private_families countForObject:prefix]);
    for (NSString *name in [exports.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        if (is_c_name(name) && ![stub_names containsObject:name])
            probe_note("not-in-stub", "name=%s", text(name));
    }
    for (NSString *name in [stub_names.allObjects sortedArrayUsingSelector:@selector(compare:)]) {
        if (is_c_name(name) && exports[name] == nil)
            probe_note("stub-only", "public=%d name=%s",
                       [words containsObject:[name substringFromIndex:1]], text(name));
    }
}

static void report_classes(void)
{
    unsigned count = 0;
    const char **const names = objc_copyClassNamesForImage(security_path, &count);
    unsigned swift = 0;
    NSCountedSet *const families = [NSCountedSet set];
    for (unsigned i = 0; i < count; i++) {
        BOOL const is_swift = strncmp(names[i], "_Tt", 3) == 0 || strchr(names[i], '.') != NULL;
        swift += is_swift;
        if (is_swift)
            continue;
        const char *p = names[i];
        while (*p == '_')
            p++;
        size_t n = 0;
        while (isupper((unsigned char)p[n]) || isdigit((unsigned char)p[n]))
            n++;
        if (n > 1 && islower((unsigned char)p[n]))
            n--;
        [families addObject:[[NSString alloc] initWithBytes:p
                                                     length:n > 0 ? n : 1
                                                   encoding:NSASCIIStringEncoding]];
    }
    free(names);
    probe_note("class-count", "all=%u swift=%u", count, swift);
    for (NSString *prefix in [families.allObjects sortedArrayUsingSelector:@selector(compare:)])
        probe_note("class-family", "prefix=%s count=%lu", text(prefix),
                   (unsigned long)[families countForObject:prefix]);
}

static void report_services(void)
{
    NSArray *const jobs = @[
        @"LaunchDaemons/com.apple.securityd", @"LaunchDaemons/com.apple.securityd.system",
        @"LaunchDaemons/com.apple.trustd", @"LaunchDaemons/com.apple.trustdFileHelper",
        @"LaunchDaemons/com.apple.security.authhost",
        @"LaunchDaemons/com.apple.security.authtrampoline",
        @"LaunchDaemons/com.apple.systemkeychain", @"LaunchAgents/com.apple.secd",
        @"LaunchAgents/com.apple.trustd.agent", @"LaunchAgents/com.apple.security.agent",
        @"LaunchAgents/com.apple.security.KeychainStasher",
        @"LaunchAgents/com.apple.security.cloudkeychainproxy3",
        @"LaunchAgents/com.apple.security.keychain-circle-notification"
    ];
    for (NSString *job in jobs) {
        NSString *const path = [NSString stringWithFormat:@"/System/Library/%@.plist", job];
        NSDictionary *const plist = [NSDictionary dictionaryWithContentsOfFile:path];
        if (plist == nil) {
            probe_note("service", "job=%s present=0", text(job));
            continue;
        }
        NSArray *const services =
            [[plist[@"MachServices"] allKeys] sortedArrayUsingSelector:@selector(compare:)];
        NSArray *const keys = [plist.allKeys sortedArrayUsingSelector:@selector(compare:)];
        id const session = plist[@"LimitLoadToSessionType"];
        probe_note("service", "job=%s program=%s user=%s session=%s mach-services=%s keys=%s",
                   text(job), text(plist[@"Program"] ?: [plist[@"ProgramArguments"] firstObject]),
                   text(plist[@"UserName"] ?: @"-"),
                   text([session isKindOfClass:[NSArray class]]
                            ? [session componentsJoinedByString:@","]
                            : (session ?: @"-")),
                   services.count > 0 ? text([services componentsJoinedByString:@","]) : "-",
                   text([keys componentsJoinedByString:@","]));
    }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    @autoreleasepool {
        intptr_t slide = 0;
        const struct mach_header_64 *const security = macho_image(security_path, &slide);
        must(security != NULL, "Security");
        report_links(security);
        report_exports(security, slide);
        report_classes();
        report_services();
    }
    return 0;
}
